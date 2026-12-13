// Stage 8W: wake-word probe. INMP441 -> ESP-SR AFE/WakeNet9 "Hi ESP".
// Serial only: no display, Wi-Fi, speaker, or LED use.
// Requires partition table esp_sr_16 (model partition @ 0xC10000).
//
// Uses the low-level AFE API instead of the Arduino ESP_SR wrapper: the
// wrapper always initializes MultiNet and registers commands, which crashed
// in build_fsts() on this toolchain. Wake-word only needs the AFE/WakeNet.
//
// Mic wiring is unchanged: BCLK 48 / WS 0 / DIN 3. GPIO48 also feeds the
// onboard WS2812 data line, so the LED may flicker while I2S runs (accepted
// for the 8W bench spike). GPIO0 (BOOT) is the I2S WS pin while listening.

#include <Arduino.h>
#include "ESP_I2S.h"
#include "ESP_SR.h"  // pulls in the ESP_SR library so the model is copied/flashed
#include "esp_afe_config.h"
#include "esp_afe_sr_iface.h"
#include "esp_afe_sr_models.h"
#include "esp_heap_caps.h"
#include "model_path.h"

static const int MIC_BCLK = 48;
static const int MIC_WS = 0;
static const int MIC_DIN = 3;
static const uint32_t MIC_RATE = 16000;

static I2SClass micI2S;
static srmodel_list_t *models = nullptr;
static const esp_afe_sr_iface_t *afeHandle = nullptr;
static esp_afe_sr_data_t *afeData = nullptr;
static int16_t *afeBuf = nullptr;
static int feedChunk = 0;
static int feedChannels = 0;

static volatile uint32_t wakeCount = 0;
static volatile uint32_t lastWakeMs = 0;
static volatile uint32_t chunks = 0;
static volatile uint32_t bytesTotal = 0;
static volatile uint32_t shortReads = 0;
static volatile uint32_t fetchErrors = 0;
static volatile int peakNow = 0;
static volatile int peakHold = 0;

// INMP441 sends a 24-bit sample in a 32-bit slot; the RX transform keeps the
// top 16 bits (sample >> 8), which is the 16-bit mono stream ESP-SR expects.
static bool micBegin() {
  micI2S.setTimeout(200);
  micI2S.setPins(MIC_BCLK, MIC_WS, -1, MIC_DIN);
  bool ok = micI2S.begin(I2S_MODE_STD, MIC_RATE, I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_MONO, I2S_STD_SLOT_LEFT);
  Serial.printf(
    "MIC_I2S_BEGIN ok=%d err=%d pins=%d/%d/%d rate=%lu\n", ok, (int)micI2S.lastError(), MIC_BCLK, MIC_WS, MIC_DIN, (unsigned long)MIC_RATE
  );
  if (!ok) return false;
  ok = micI2S.configureRX(MIC_RATE, I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_MONO, I2S_RX_TRANSFORM_32_TO_16);
  Serial.printf("MIC_RX_CFG ok=%d err=%d transform=32to16\n", ok, (int)micI2S.lastError());
  return ok;
}

static size_t readFull(int16_t *dst, size_t samples) {
  size_t done = 0;
  uint32_t start = millis();
  while (done < samples) {
    const size_t got = micI2S.readBytes((char *)(dst + done), (samples - done) * sizeof(int16_t));
    if (got >= 2) {
      done += got / 2;
      continue;
    }
    if ((uint32_t)(millis() - start) > 1000u) break;
    delay(1);
  }
  return done;
}

void setup() {
  Serial.begin(115200);
  delay(400);
  Serial.printf(
    "\nSTAGE8W_BOOT ms=%lu chip=%s rev=%d cores=%d psram=%lu heap=%lu\n", (unsigned long)millis(), ESP.getChipModel(), ESP.getChipRevision(),
    ESP.getChipCores(), (unsigned long)ESP.getPsramSize(), (unsigned long)ESP.getFreeHeap()
  );

  if (!micBegin()) {
    Serial.println("MIC_FAIL");
    return;
  }

  models = esp_srmodel_init("model");
  if (models == nullptr || models->num <= 0) {
    Serial.printf("MODEL_FAIL models=%p\n", (void *)models);
    return;
  }
  Serial.printf("MODEL_LIST num=%d\n", models->num);
  for (int i = 0; i < models->num; i++) {
    Serial.printf("MODEL id=%d name=%s\n", i, models->model_name[i]);
  }

  afe_config_t *cfg = afe_config_init("M", models, AFE_TYPE_SR, AFE_MODE_LOW_COST);
  if (cfg == nullptr) {
    Serial.println("AFE_CFG_FAIL");
    return;
  }
  Serial.printf("AFE_CFG wakenet=%s\n", cfg->wakenet_model_name ? cfg->wakenet_model_name : "none");
  afeHandle = esp_afe_handle_from_config(cfg);
  if (afeHandle == nullptr) {
    Serial.println("AFE_HANDLE_FAIL");
    afe_config_free(cfg);
    return;
  }
  afeData = afeHandle->create_from_config(cfg);
  afe_config_free(cfg);
  if (afeData == nullptr) {
    Serial.println("AFE_CREATE_FAIL");
    return;
  }

  feedChunk = afeHandle->get_feed_chunksize(afeData);
  feedChannels = afeHandle->get_feed_channel_num(afeData);
  afeBuf = (int16_t *)heap_caps_malloc((size_t)feedChunk * feedChannels * sizeof(int16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  Serial.printf(
    "AFE_READY chunk=%d ch=%d buf=%p heap=%lu psram_free=%lu\n", feedChunk, feedChannels, (void *)afeBuf, (unsigned long)ESP.getFreeHeap(),
    (unsigned long)ESP.getFreePsram()
  );
  if (afeBuf == nullptr) {
    Serial.println("AFE_BUF_FAIL");
    afeHandle->destroy(afeData);
    afeData = nullptr;
  }
}

void loop() {
  static uint32_t nextAlive = 0;
  const uint32_t now = millis();

  if (afeData != nullptr && afeBuf != nullptr) {
    const size_t wantSamples = (size_t)feedChunk * feedChannels;
    const size_t got = readFull(afeBuf, wantSamples);
    if (got == wantSamples) {
      int peak = 0;
      for (size_t i = 0; i < wantSamples; i++) {
        int v = afeBuf[i];
        if (v < 0) v = -v;
        if (v > peak) peak = v;
      }
      peakNow = peak;
      if (peak > peakHold) peakHold = peak;
      chunks++;
      bytesTotal += wantSamples * sizeof(int16_t);

      afeHandle->feed(afeData, afeBuf);
      afe_fetch_result_t *res = afeHandle->fetch(afeData);
      if (res == nullptr || res->ret_value != ESP_OK) {
        fetchErrors++;
      } else if (res->wakeup_state == WAKENET_DETECTED) {
        wakeCount++;
        lastWakeMs = millis();
        Serial.printf(
          "WAKE n=%lu ms=%lu dbfs=%.1f word=%d wn=%d heap=%lu\n", (unsigned long)wakeCount, (unsigned long)lastWakeMs, res->data_volume,
          res->wake_word_index, res->wakenet_model_index, (unsigned long)ESP.getFreeHeap()
        );
      } else if (res->wakeup_state == WAKENET_CHANNEL_VERIFIED) {
        Serial.printf("WAKE_CH ch=%d ms=%lu\n", res->trigger_channel_id, (unsigned long)millis());
      }
    } else {
      shortReads++;
    }
  }

  if ((int32_t)(now - nextAlive) >= 0) {
    nextAlive = now + 10000;
    const int hold = peakHold;
    peakHold = 0;
    Serial.printf(
      "SR_ALIVE ms=%lu on=%d wake=%lu last=%lu chunks=%lu bytes=%lu peak=%d hold=%d short=%lu err=%lu heap=%lu\n", (unsigned long)now,
      afeData != nullptr, (unsigned long)wakeCount, (unsigned long)lastWakeMs, (unsigned long)chunks, (unsigned long)bytesTotal, peakNow, hold,
      (unsigned long)shortReads, (unsigned long)fetchErrors, (unsigned long)ESP.getFreeHeap()
    );
  }
}
