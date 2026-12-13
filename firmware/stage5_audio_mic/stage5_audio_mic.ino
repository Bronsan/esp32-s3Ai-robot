/*
 * LOKUMI / Stage 5 audio - INMP441 microphone level test (step 2)
 *
 * The ESP32-side I2S chain is already proven (stage5_audio_loopback PASS).
 * This firmware wires only the microphone and reports its level on serial.
 * The amplifier stays exactly where it is: 19/20/45 keep its wires and one
 * header pin takes one socket only, so the mic gets the three remaining
 * free pins instead - a fully independent second I2S bus (the ESP32-S3
 * has two I2S controllers, so nothing needs to be shared).
 *
 * Wiring (all rewiring with USB unplugged):
 *   INMP441 SCK  -> GPIO48   (right header #15)   I2S bit clock (master)
 *   INMP441 WS   -> GPIO0    (right header #13)   I2S word select
 *   INMP441 SD   -> GPIO3    (left header #12)    mic data -> ESP32 RX
 *   INMP441 L/R  -> GND      (breadboard GND rail) selects LEFT channel
 *   INMP441 VDD  -> 3.3V     (breadboard 3.3V rail) *** NEVER 5 V ***
 *
 * Pin notes:
 *   GPIO48 drives the onboard WS2812 data line, so the RGB LED flickers
 *   random colors while audio streams - harmless.  GPIO0 is the BOOT
 *   button pin: it is high-Z at reset (normal boot unaffected) and the
 *   firmware drives it as a steady square wave; do not press BOOT during
 *   the test.  GPIO3 is the only clean input-capable free pin, so the
 *   mic's data output lands there.  If the test fails and a filter cap on
 *   the BOOT line is suspected, swap WS and SD (0 <-> 3) and reflash.
 *
 * GND/3V3 header pins are occupied by the display, so both rails are fed
 * from the board pins through the breadboard (see docs/STAGE5_AUDIO.md).
 * INMP441 VDD range is 1.8-3.3 V; 5 V destroys the module.
 *
 * Data path evidence (ESP32 core 4.0.0, ESP_I2S):
 *   - setPins(48, 0, -1, 3): io_pin_remap.h:135 keeps -1 as -1 (this board
 *     has no pin remap), so _dout = -1, _din = 3.
 *   - initSTD() then creates an RX-only channel:
 *     i2s_new_channel(&chan_cfg, NULL, &rx_chan)   (ESP_I2S.cpp:508-510)
 *   - RX pins come from gpio_cfg {bclk=48, ws=0, din=3} (ESP_I2S.cpp:47-52).
 *   - STEREO slot mode forces slot_mask BOTH on RX (ESP_I2S.cpp:551-554).
 *
 * Sample format: 16-bit slots at 16 kHz.  INMP441 sends 24-bit data with a
 * 1-bit delay after WS; the receiver captures the top 16 bits (D23..D8) of
 * the selected slot, i.e. a conventional signed 16-bit sample.  L/R tied to
 * GND puts the data in the LEFT slot; the right slot is ignored (the mic
 * tri-states SD there).
 *
 * Output: every 500 ms one line -
 *   MIC c=n ac=.. dc=.. min=.. max=.. dbfs=.. frames=.. short=.. |bar| class
 * `ac` is the AC RMS of the window (mean removed) - the only meaningful
 * "loudness" figure; `dc` is the window mean (INMP441 modules can show a
 * constant offset, which is not sound).  Quiet baseline vs speaking/tapping
 * near the mic is the pass criterion: speech/taps must raise `ac` by
 * roughly >= 3x and raise `dbfs` by >= 10 dB.
 *
 * Safety: rewiring only with all USB-C cables unplugged.
 */

#include <math.h>

#include "ESP_I2S.h"

static const int8_t PIN_BCLK = 48;   // WS2812 data pin reused as clock (LED flickers)
static const int8_t PIN_WS   = 0;    // BOOT pin; high-Z at reset, driven only at run time
static const int8_t PIN_DIN  = 3;    // clean input-capable free pin

static const uint32_t RATE = 16000;
static const uint32_t CHUNK_FRAMES = 512;              // 32 ms per read
static const uint32_t WINDOW_FRAMES = RATE / 2;        // 500 ms per report

I2SClass I2S;

static int16_t rxBuf[CHUNK_FRAMES * 2];

static void printBar(float dbfs) {
  // Map -90..0 dBFS onto 0..24 cells.
  int cells = (int)((dbfs + 90.0f) / 3.75f);
  if (cells < 0) cells = 0;
  if (cells > 24) cells = 24;
  Serial.print('|');
  for (int i = 0; i < 24; i++) Serial.print(i < cells ? '#' : '.');
  Serial.print('|');
}

void setup() {
  Serial.begin(115200);
  delay(1500);
  Serial.println();
  Serial.println("====================================");
  Serial.println(" LOKUMI / STAGE 5 / MIC LEVEL (INMP441)");
  Serial.println("====================================");
  Serial.printf("I2S RX: BCLK=%d WS=%d DIN=%d rate=%lu stereo16\n",
                PIN_BCLK, PIN_WS, PIN_DIN, (unsigned long)RATE);
  Serial.println("INMP441 wiring: SCK=48 WS=0 SD=3 L/R=GND VDD=3.3V");

  I2S.setPins(PIN_BCLK, PIN_WS, -1, PIN_DIN);
  bool ok = I2S.begin(I2S_MODE_STD, RATE, I2S_DATA_BIT_WIDTH_16BIT,
                      I2S_SLOT_MODE_STEREO);
  Serial.printf("I2S_RX_BEGIN ok=%d\n", ok ? 1 : 0);
  if (!ok) {
    Serial.printf("I2S_LAST_ERROR %d\n", I2S.lastError());
    while (true) delay(1000);
  }

  // Drop the first 200 ms so the mic settles after power-up.
  uint32_t skip = RATE / 5;
  while (skip > 0) {
    uint32_t n = skip > CHUNK_FRAMES ? CHUNK_FRAMES : skip;
    I2S.readBytes((char *)rxBuf, (size_t)n * 4);
    skip -= n;
  }
  Serial.println("MIC_READY stay quiet, then speak/tap near the mic");
}

void loop() {
  static uint32_t cycles = 0;
  double sumsq = 0.0;
  double sum = 0.0;
  int16_t mn = 32767;
  int16_t mx = -32768;
  uint32_t frames = 0;
  uint32_t shorts = 0;

  while (frames < WINDOW_FRAMES) {
    uint32_t n = WINDOW_FRAMES - frames;
    if (n > CHUNK_FRAMES) n = CHUNK_FRAMES;
    size_t want = (size_t)n * 4;                 // stereo 16-bit
    size_t got = I2S.readBytes((char *)rxBuf, want);
    if (got != want) {
      shorts++;
      got = (got / 4) * 4;                       // keep whole frames
      if (got == 0) continue;
    }
    uint32_t fr = (uint32_t)(got / 4);
    for (uint32_t i = 0; i < fr; i++) {
      int16_t l = rxBuf[2 * i];                  // left slot = mic (L/R=GND)
      sum += (double)l;
      sumsq += (double)l * (double)l;
      if (l < mn) mn = l;
      if (l > mx) mx = l;
    }
    frames += fr;
  }

  cycles++;
  double mean = sum / (double)frames;
  double var = sumsq / (double)frames - mean * mean;
  if (var < 0.0) var = 0.0;
  double ac = sqrt(var);                         // AC RMS = real loudness
  double dbfs = ac < 1.0 ? -90.0 : 20.0 * log10(ac / 32768.0);
  const char *cls = dbfs > -50.0 ? "SIGNAL" : "quiet";

  Serial.printf("MIC c=%lu ac=%.0f dc=%.0f min=%d max=%d dbfs=%.0f "
                "frames=%lu short=%lu ",
                (unsigned long)cycles, ac, mean, (int)mn, (int)mx, dbfs,
                (unsigned long)frames, (unsigned long)shorts);
  printBar((float)dbfs);
  Serial.printf(" %s\n", cls);

  delay(200);
}
