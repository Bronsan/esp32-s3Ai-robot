/*
 * LOKUMI / Stage 5 audio - I2S duplex loopback self-test
 *
 * The speaker has not arrived, so the electrical output cannot be verified
 * yet.  This test proves the ESP32-side I2S chain end to end with ONE
 * jumper wire between two header pins:
 *
 *     GPIO48 (TX data, right header #15)  ->  GPIO3 (RX data, left #12)
 *
 * GPIO45 is left alone because the amplifier's DIN wire already occupies
 * it.  GPIO48 drives the onboard WS2812 data line, so the RGB LED may
 * flicker random colors while the test streams - harmless side effect.
 *
 * BCLK=19 and WS=20 are shared by both directions: the ESP_I2S wrapper
 * creates a TX and an RX channel from one setPins() call when both dout
 * and din are given (ESP_I2S.cpp initSTD: i2s_new_channel(&cfg, &tx, &rx)).
 * The firmware streams a 440 Hz sine on TX and reads it back on RX, then
 * reports RMS and frequency once per cycle.
 *
 * Pass: RMS within ~20% of the sine's 4243 LSB (6000/sqrt(2)) and
 * frequency in 400..480 Hz.  A floating RX pin (missing jumper) reads
 * near-zero RMS and fails the frequency check, so the failure is obvious.
 * A 0.3 s silent segment follows each tone and must read back near zero.
 *
 * GPIO3 is also the planned INMP441 SD pin for step 2; this jumper is
 * temporary.  The amplifier wiring on GPIO19/20/45 stays untouched.
 *
 * Safety: rewire only with all USB-C cables unplugged.
 */

#include <math.h>

#include "ESP_I2S.h"

static const int8_t PIN_BCLK = 19;
static const int8_t PIN_WS   = 20;
static const int8_t PIN_TX   = 48;
static const int8_t PIN_RX   = 3;

static const uint32_t RATE = 16000;
static const uint32_t CHUNK_FRAMES = 512;
static const int16_t AMP_DAC = 6000;   // ~18% full scale, gentle

I2SClass I2S;

static int16_t txBuf[CHUNK_FRAMES * 2];
static int16_t rxBuf[CHUNK_FRAMES * 2];

struct LoopStats {
  double rms;
  double freq;
  uint32_t frames;
  uint32_t shortReads;
};

// Stream `ms` milliseconds of a `freq`-Hz sine (or silence when freq == 0)
// on TX while reading RX in lockstep; measure the received left channel.
static LoopStats runSegment(float freq, uint32_t ms) {
  LoopStats st = {0.0, 0.0, 0, 0};
  const uint32_t total = (uint32_t)((uint64_t)RATE * ms / 1000);
  const uint32_t skip = RATE / 10;            // ignore the first 100 ms
  const float step = 2.0f * (float)M_PI * freq / (float)RATE;
  float phase = 0.0f;
  uint32_t done = 0;
  uint32_t skipped = 0;
  uint32_t crossings = 0;
  double sumsq = 0.0;
  int32_t last = 0;

  while (done < total) {
    uint32_t n = total - done;
    if (n > CHUNK_FRAMES) n = CHUNK_FRAMES;
    for (uint32_t i = 0; i < n; i++) {
      int16_t s = 0;
      if (freq > 0.0f) {
        s = (int16_t)(sinf(phase) * (float)AMP_DAC);
        phase += step;
        if (phase > 2.0f * (float)M_PI) phase -= 2.0f * (float)M_PI;
      }
      txBuf[2 * i] = s;
      txBuf[2 * i + 1] = s;
    }
    size_t want = (size_t)n * 4;
    size_t wrote = I2S.write((const uint8_t *)txBuf, want);
    if (wrote != want) {
      Serial.printf("I2S_WRITE_SHORT got=%u want=%u\n",
                    (unsigned)wrote, (unsigned)want);
    }
    size_t got = I2S.readBytes((char *)rxBuf, want);
    if (got != want) {
      st.shortReads++;
      if (st.shortReads <= 3) {
        Serial.printf("I2S_READ_SHORT got=%u want=%u\n",
                      (unsigned)got, (unsigned)want);
      }
      got = (got / 4) * 4;   // keep whole frames
    }
    uint32_t frames = (uint32_t)(got / 4);
    for (uint32_t i = 0; i < frames; i++) {
      int16_t l = rxBuf[2 * i];
      if (skipped < skip) {
        skipped++;
        continue;
      }
      sumsq += (double)l * (double)l;
      st.frames++;
      if ((last < 0 && l >= 0) || (last > 0 && l <= 0)) crossings++;
      last = l;
    }
    done += n;
  }
  if (st.frames > 0) {
    st.rms = sqrt(sumsq / (double)st.frames);
    // crossings counts both directions: one full cycle gives two.
    st.freq = (double)crossings / 2.0 * (double)RATE / (double)st.frames;
  }
  return st;
}

void setup() {
  Serial.begin(115200);
  delay(1500);
  Serial.println();
  Serial.println("====================================");
  Serial.println(" LOKUMI / STAGE 5 / I2S LOOPBACK");
  Serial.println("====================================");
  Serial.printf("I2S duplex: BCLK=%d WS=%d TX=%d RX=%d rate=%lu\n",
                PIN_BCLK, PIN_WS, PIN_TX, PIN_RX, (unsigned long)RATE);
  Serial.printf("Jumper required: GPIO%d -> GPIO%d\n", PIN_TX, PIN_RX);

  I2S.setPins(PIN_BCLK, PIN_WS, PIN_TX, PIN_RX);
  bool ok = I2S.begin(I2S_MODE_STD, RATE, I2S_DATA_BIT_WIDTH_16BIT,
                      I2S_SLOT_MODE_STEREO);
  Serial.printf("I2S_DUPLEX_BEGIN ok=%d\n", ok ? 1 : 0);
  if (!ok) {
    Serial.printf("I2S_LAST_ERROR %d\n", I2S.lastError());
    while (true) delay(1000);
  }
  Serial.println("LOOPBACK_READY");
}

void loop() {
  static uint32_t cycles = 0;
  cycles++;

  LoopStats tone = runSegment(440.0f, 1200);
  LoopStats quiet = runSegment(0.0f, 300);

  const double expectedRms = (double)AMP_DAC / sqrt(2.0);
  bool toneOk = (tone.rms > expectedRms * 0.80) &&
                (tone.rms < expectedRms * 1.20) &&
                (tone.freq > 400.0) && (tone.freq < 480.0);
  bool quietOk = quiet.rms < expectedRms * 0.10;

  Serial.printf("LOOPBACK cycle=%lu tone rms=%.0f (exp %.0f) freq=%.1fHz "
                "frames=%lu short=%lu | quiet rms=%.0f | %s\n",
                (unsigned long)cycles, tone.rms, expectedRms, tone.freq,
                (unsigned long)tone.frames, (unsigned long)tone.shortReads,
                quiet.rms, (toneOk && quietOk) ? "PASS" : "FAIL");
  delay(500);
}
