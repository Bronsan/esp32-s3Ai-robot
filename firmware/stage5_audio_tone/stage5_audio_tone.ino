/*
 * LOKUMI / Stage 5 audio - MAX98357A tone test (step 1: amplifier only)
 *
 * Pin budget on this board is tight: camera occupies GPIO4-18, display
 * 1/14/21/41/42/47, touch 2/38/39/40/46, PSRAM 35-37, USB-UART 43/44.
 * The clean pins left are 19, 20, 3, 45 (0 is the BOOT button, 48 drives
 * the onboard WS2812 - both avoided).  GPIO19/20 are the native-USB pins;
 * USB-OTG is not used in this project (USB-UART carries console/flash).
 *
 * This step wires only the amplifier:
 *   MAX98357A BCLK -> GPIO19   (right header #19)
 *   MAX98357A LRC  -> GPIO20   (right header #18)
 *   MAX98357A DIN  -> GPIO45   (right header #14)
 *   MAX98357A VIN  -> 5V       (left header last pin)
 *   MAX98357A GND  -> GND
 *   GAIN / SD left unconnected; speaker on OUT+ / OUT-
 *
 * In step 2 the INMP441 joins the same bus: SCK -> GPIO19, WS -> GPIO20,
 * SD -> GPIO3, L/R -> GND, VDD -> 3V3 (full-duplex via ESP_I2S, whose
 * I2SClass::initSTD creates both TX and RX channels from one setPins).
 *
 * Output: 440 Hz sine, 1.5 s on / 1.5 s off, duplicated to both slots at
 * 16-bit/16 kHz stereo.  Amplitude starts at ~13% full scale so the USB
 * 5 V rail is not stressed; raise AMP_DAC if it is too quiet.
 *
 * Libraries/API evidence: ESP32 core 4.0.0 ESP_I2S (setPins/begin/write).
 * Safety: rewire only with all USB-C cables unplugged.
 */

#include <math.h>

#include "ESP_I2S.h"

static const int8_t PIN_BCLK = 19;
static const int8_t PIN_WS   = 20;
static const int8_t PIN_DIN  = 45;

static const uint32_t RATE = 16000;
static const uint32_t CHUNK_FRAMES = 1024;
static const int16_t AMP_DAC = 4200;   // ~13% of full scale

I2SClass I2S;

static void writeFrames(const int16_t *frames, uint32_t n) {
  size_t want = n * 4;   // stereo 16-bit
  size_t got = I2S.write((const uint8_t *)frames, want);
  if (got != want) {
    Serial.printf("I2S_WRITE_SHORT got=%u want=%u\n",
                  (unsigned)got, (unsigned)want);
  }
}

static void playTone(float freq_hz, uint32_t ms) {
  static int16_t buf[CHUNK_FRAMES * 2];
  const uint32_t total = (uint32_t)((uint64_t)RATE * ms / 1000);
  const float step = 2.0f * (float)M_PI * freq_hz / (float)RATE;
  float phase = 0.0f;
  uint32_t done = 0;
  while (done < total) {
    uint32_t n = total - done;
    if (n > CHUNK_FRAMES) n = CHUNK_FRAMES;
    for (uint32_t i = 0; i < n; i++) {
      int16_t s = (int16_t)(sinf(phase) * (float)AMP_DAC);
      buf[2 * i] = s;
      buf[2 * i + 1] = s;
      phase += step;
      if (phase > 2.0f * (float)M_PI) phase -= 2.0f * (float)M_PI;
    }
    writeFrames(buf, n);
    done += n;
  }
}

static void playSilence(uint32_t ms) {
  static int16_t zeros[CHUNK_FRAMES * 2];
  const uint32_t total = (uint32_t)((uint64_t)RATE * ms / 1000);
  uint32_t done = 0;
  while (done < total) {
    uint32_t n = total - done;
    if (n > CHUNK_FRAMES) n = CHUNK_FRAMES;
    writeFrames(zeros, n);
    done += n;
  }
}

void setup() {
  Serial.begin(115200);
  delay(1500);
  Serial.println();
  Serial.println("====================================");
  Serial.println(" LOKUMI / STAGE 5 / AUDIO TONE (AMP)");
  Serial.println("====================================");
  Serial.printf("I2S TX: BCLK=%d WS=%d DIN=%d rate=%lu\n",
                PIN_BCLK, PIN_WS, PIN_DIN, (unsigned long)RATE);

  I2S.setPins(PIN_BCLK, PIN_WS, PIN_DIN, -1);
  bool ok = I2S.begin(I2S_MODE_STD, RATE, I2S_DATA_BIT_WIDTH_16BIT,
                      I2S_SLOT_MODE_STEREO);
  Serial.printf("I2S_TX_BEGIN ok=%d\n", ok ? 1 : 0);
  if (!ok) {
    Serial.printf("I2S_LAST_ERROR %d\n", I2S.lastError());
    while (true) delay(1000);
  }
  Serial.println("TONE_READY 440Hz 1500ms on / 1500ms off");
}

void loop() {
  static uint32_t cycles = 0;
  cycles++;
  Serial.printf("TONE cycle=%lu\n", (unsigned long)cycles);
  playTone(440.0f, 1500);
  playSilence(1500);
}
