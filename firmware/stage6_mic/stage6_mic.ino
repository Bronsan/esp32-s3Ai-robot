/*
 * LOKUMI / Stage 6 - home UI + live microphone meter (MIC page)
 *
 * Second productisation step.  The home screen, touch driver and page
 * structure are unchanged from stage6_home; the MIC tile (previously a
 * placeholder) now opens a live level meter fed by the INMP441 on its
 * existing second I2S bus.  Nothing is rewired for this step.
 *
 * Mic wiring (unchanged from stage5_audio_mic, all rewiring USB unplugged):
 *   INMP441 SCK -> GPIO48 (right header #15)   I2S bit clock (master)
 *   INMP441 WS  -> GPIO0  (right header #13)   word select (BOOT pin, high-Z at reset)
 *   INMP441 SD  -> GPIO3  (left header #12)    mic data -> ESP32 RX
 *   INMP441 L/R -> GND rail                    left slot selected
 *   INMP441 VDD -> 3.3V rail                   *** NEVER 5 V ***
 * The amplifier stays on 19/20/45.
 *
 * Why the meter only runs while the MIC page is open:
 *   SCK sits on GPIO48, the onboard WS2812 data line.  A 512 kHz square
 *   never provides the >=50 us low of a WS2812 reset, and its 1 us high /
 *   1 us low edges decode as a stream of "1" bits, so the LED latches a
 *   bright colour while I2S runs (seen in stage 5).  The mic task starts
 *   the channel when the MIC page opens and stops it - followed by
 *   rgbLedWrite(48,0,0,0) - when the page is left, so the rest of the UI
 *   leaves the LED dark.  The LED glowing on the MIC page is expected.
 *
 * Threading:
 *   The I2S channel is owned by one FreeRTOS task pinned to core 0; the
 *   Arduino loop (core 1) only reads a 100 ms statistics window through a
 *   portMUX critical section.  Every I2S lifetime change (begin/end) also
 *   happens inside the task, never concurrently with a read.
 *
 * Meter semantics:
 *   AC RMS per 100 ms window (window mean removed - INMP441 modules carry
 *   a ~310 LSB DC offset that is not sound), shown as dBFS 20*log10(ac/32768),
 *   floor -90.  Bar maps -60..0 dB onto its width; fast attack, 60 dB/s
 *   release; peak marker holds 700 ms then decays 20 dB/s.  Serial prints
 *   a METER line every 500 ms while the page is open.
 *
 * Serial evidence: MIC_I2S_BEGIN / MIC_I2S_END, MIC_PAGE_ENTER,
 * METER ..., plus the stage6 TOUCH_DOWN / TOUCH_UP / TAP / PAGE / TS_HB lines.
 *
 * Pins (unchanged):
 *   Display: SCK 42, MISO 1, MOSI 41, CS 47, DC 21, RST 14
 *   Touch:   CLK 39, DIN 2, DO 46, CS 40, IRQ 38
 *   Mic:     BCLK 48, WS 0, SD 3 (second I2S controller)
 *
 * Safety: rewire only with all USB-C cables unplugged.
 */

#include <math.h>
#include <SPI.h>
#include <string.h>

#include "ESP_I2S.h"
#include "font5x7.h"

static const int8_t TFT_SCK  = 42;
static const int8_t TFT_MISO = 1;
static const int8_t TFT_MOSI = 41;
static const int8_t TFT_CS   = 47;
static const int8_t TFT_DC   = 21;
static const int8_t TFT_RST  = 14;

static const int8_t TS_CLK = 39;
static const int8_t TS_DIN = 2;
static const int8_t TS_DO  = 46;
static const int8_t TS_CS  = 40;
static const int8_t IRQ_PIN = 38;

static const int8_t MIC_BCLK = 48;   // WS2812 data pin reused as clock (LED glows)
static const int8_t MIC_WS   = 0;    // BOOT pin; high-Z at reset, driven at run time
static const int8_t MIC_SD   = 3;    // only clean input-capable free pin

static const uint32_t MIC_RATE         = 16000;
static const uint32_t MIC_CHUNK_FRAMES = 256;   // 16 ms per read
static const uint32_t MIC_WINDOW_MS    = 100;   // statistics window / UI refresh

static const int16_t TFT_W = 240;
static const int16_t TFT_H = 320;

// Five-point calibration from 2026-11-24 (docs/stage4_touch_calib_serial.log).
static const uint16_t CAL_X_MIN_RAW = 735;
static const uint16_t CAL_X_MAX_RAW = 3193;
static const uint16_t CAL_Y_TOP_RAW = 3582;
static const uint16_t CAL_Y_BOT_RAW = 882;

static const uint32_t TOUCH_PERIOD_MS = 60;
static const int16_t TAP_MAX_MOVE_PX = 24;
static const uint32_t TAP_MAX_MS = 1500;

static const uint16_t BLACK   = 0x0000;
static const uint16_t WHITE   = 0xFFFF;
static const uint16_t CYAN    = 0x07FF;
static const uint16_t GREEN   = 0x07E0;
static const uint16_t RED     = 0xF800;
static const uint16_t GRAY    = 0x8410;
static const uint16_t NAVY    = 0x000C;
static const uint16_t YELLOW  = 0xFFE0;
static const uint16_t TILE_BG = 0x0841;

// Declared early: the Arduino preprocessor inserts function prototypes
// near the top, before this file's mid-file declarations.
enum Page : uint8_t { P_HOME, P_CAMERA, P_MIC, P_SETTINGS, P_ABOUT };

// ---------------------------------------------------------------- display

static inline void csLow()  { digitalWrite(TFT_CS, LOW); }
static inline void csHigh() { digitalWrite(TFT_CS, HIGH); }
static inline void dcCmd()  { digitalWrite(TFT_DC, LOW); }
static inline void dcData() { digitalWrite(TFT_DC, HIGH); }

static void beginCmd(uint8_t c) { dcCmd(); csLow(); SPI.transfer(c); }
static void endCmd()            { csHigh(); }
static void cmd8(uint8_t c)     { beginCmd(c); endCmd(); }

static void cmdData(uint8_t c, const uint8_t *d, size_t n) {
  beginCmd(c);
  dcData();
  for (size_t i = 0; i < n; i++) SPI.transfer(d[i]);
  endCmd();
}

static void initPanel() {
  digitalWrite(TFT_RST, LOW);
  delay(20);
  digitalWrite(TFT_RST, HIGH);
  delay(150);

  cmd8(0x01);                 // SWRESET
  delay(150);

  static const uint8_t ef[]  = {0x03, 0x80, 0x02};
  static const uint8_t cf[]  = {0x00, 0xC1, 0x30};
  static const uint8_t ed[]  = {0x64, 0x03, 0x12, 0x81};
  static const uint8_t e8[]  = {0x85, 0x00, 0x78};
  static const uint8_t cb[]  = {0x39, 0x2C, 0x00, 0x34, 0x02};
  static const uint8_t f7[]  = {0x20};
  static const uint8_t ea[]  = {0x00, 0x00};
  static const uint8_t c0[]  = {0x23};
  static const uint8_t c1[]  = {0x10};
  static const uint8_t c5[]  = {0x3E, 0x28};
  static const uint8_t c7[]  = {0x86};
  static const uint8_t madctl[] = {0x48};           // MX | BGR
  static const uint8_t pixfmt[] = {0x55};           // 16 bit
  static const uint8_t frc[] = {0x00, 0x18};
  static const uint8_t dfun[] = {0x08, 0x82, 0x27};
  static const uint8_t f2[]  = {0x00};
  static const uint8_t gms[] = {0x01};
  static const uint8_t gp[]  = {0x0F, 0x31, 0x2B, 0x0C, 0x0E, 0x08, 0x4E, 0xF1,
                                0x37, 0x07, 0x10, 0x03, 0x0E, 0x09, 0x00};
  static const uint8_t gn[]  = {0x00, 0x0E, 0x14, 0x03, 0x11, 0x07, 0x31, 0xC1,
                                0x48, 0x08, 0x0F, 0x0C, 0x31, 0x36, 0x0F};

  cmdData(0xEF, ef, sizeof(ef));
  cmdData(0xCF, cf, sizeof(cf));
  cmdData(0xED, ed, sizeof(ed));
  cmdData(0xE8, e8, sizeof(e8));
  cmdData(0xCB, cb, sizeof(cb));
  cmdData(0xF7, f7, sizeof(f7));
  cmdData(0xEA, ea, sizeof(ea));
  cmdData(0xC0, c0, sizeof(c0));
  cmdData(0xC1, c1, sizeof(c1));
  cmdData(0xC5, c5, sizeof(c5));
  cmdData(0xC7, c7, sizeof(c7));
  cmdData(0x36, madctl, sizeof(madctl));
  cmdData(0x3A, pixfmt, sizeof(pixfmt));
  cmdData(0xB1, frc, sizeof(frc));
  cmdData(0xB6, dfun, sizeof(dfun));
  cmdData(0xF2, f2, sizeof(f2));
  cmdData(0x26, gms, sizeof(gms));
  cmdData(0xE0, gp, sizeof(gp));
  cmdData(0xE1, gn, sizeof(gn));

  cmd8(0x11);                 // SLPOUT
  delay(120);
  cmd8(0x29);                 // DISPON
  delay(120);
}

static void setWindow(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1) {
  beginCmd(0x2A);
  dcData();
  SPI.transfer((uint8_t)(x0 >> 8)); SPI.transfer((uint8_t)x0);
  SPI.transfer((uint8_t)(x1 >> 8)); SPI.transfer((uint8_t)x1);
  endCmd();

  beginCmd(0x2B);
  dcData();
  SPI.transfer((uint8_t)(y0 >> 8)); SPI.transfer((uint8_t)y0);
  SPI.transfer((uint8_t)(y1 >> 8)); SPI.transfer((uint8_t)y1);
  endCmd();

  beginCmd(0x2C);             // RAMWR, CS stays low until the pixels are out
}

static void fillRect(int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                     uint16_t color) {
  setWindow((uint16_t)x0, (uint16_t)y0, (uint16_t)x1, (uint16_t)y1);
  dcData();
  const uint8_t hi = (uint8_t)(color >> 8);
  const uint8_t lo = (uint8_t)color;
  const uint32_t n = (uint32_t)(x1 - x0 + 1) * (uint32_t)(y1 - y0 + 1);
  for (uint32_t i = 0; i < n; i++) {
    SPI.transfer(hi);
    SPI.transfer(lo);
  }
  endCmd();
}

static void fillScreen(uint16_t color) { fillRect(0, 0, TFT_W - 1, TFT_H - 1, color); }

static void drawBorder(int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                       uint16_t color, uint8_t t) {
  fillRect(x0, y0, x1, y0 + t - 1, color);
  fillRect(x0, y1 - t + 1, x1, y1, color);
  fillRect(x0, y0 + t, x0 + t - 1, y1 - t, color);
  fillRect(x1 - t + 1, y0 + t, x1, y1 - t, color);
}

static void fillCircle(int16_t cx, int16_t cy, int16_t r, uint16_t color) {
  for (int16_t dy = -r; dy <= r; dy++) {
    int16_t dx = (int16_t)sqrtf((float)((int32_t)r * r - (int32_t)dy * dy));
    fillRect(cx - dx, cy + dy, cx + dx, cy + dy, color);
  }
}

// ---------------------------------------------------------------- text

static int8_t fontIndex(char c) {
  if (c >= 'a' && c <= 'z') c = (char)(c - 32);
  const char *p = strchr(FONT_CHARS, c);
  if (!p || c == '\0') return -1;
  return (int8_t)(p - FONT_CHARS);
}

static void drawChar(int16_t x, int16_t y, char c, uint16_t color,
                     uint16_t bg, uint8_t scale) {
  int8_t idx = fontIndex(c);
  if (idx < 0) return;
  for (uint8_t ry = 0; ry < FONT_H; ry++) {
    uint8_t bits = FONT5X7[idx][ry];
    for (uint8_t cx = 0; cx < FONT_W; cx++) {
      bool on = (bits & (1u << cx)) != 0;
      fillRect(x + cx * scale, y + ry * scale,
               x + (cx + 1) * scale - 1, y + (ry + 1) * scale - 1,
               on ? color : bg);
    }
  }
}

static void drawText(int16_t x, int16_t y, const char *s, uint16_t color,
                     uint16_t bg, uint8_t scale) {
  while (*s) {
    drawChar(x, y, *s, color, bg, scale);
    x += 6 * scale;
    s++;
  }
}

static void drawTextCentered(int16_t y, const char *s, uint16_t color,
                             uint16_t bg, uint8_t scale) {
  int16_t w = (int16_t)strlen(s) * 6 * scale - scale;
  drawText((TFT_W - w) / 2, y, s, color, bg, scale);
}

static void drawTextCenteredRange(int16_t x0, int16_t x1, int16_t y,
                                  const char *s, uint16_t color,
                                  uint16_t bg, uint8_t scale) {
  int16_t w = (int16_t)strlen(s) * 6 * scale - scale;
  drawText(x0 + ((x1 - x0 + 1) - w) / 2, y, s, color, bg, scale);
}

// ---------------------------------------------------------------- microphone
//
// The statics below are shared across cores: the mic task (core 0) writes
// micWin, the UI (core 1) reads it - always inside a portMUX critical
// section.  micWant is a one-way request from UI to task; the task owns
// the I2S channel lifetime.

static I2SClass I2S;
static volatile bool micWant = false;    // true while the MIC page is open

struct MicWindow {
  bool valid;
  float db;          // dBFS of the AC RMS, -90..0
  int32_t ac;        // AC RMS in LSB
  int32_t dc;        // window mean in LSB
  int16_t mn, mx;    // sample extremes this window
  uint32_t frames;   // frames in this window (~1600 for 100 ms)
  uint32_t shorts;   // short reads this window
};

static MicWindow micWin = {};
static portMUX_TYPE micMux = portMUX_INITIALIZER_UNLOCKED;

static bool micStart() {
  I2S.setPins(MIC_BCLK, MIC_WS, -1, MIC_SD);
  bool ok = I2S.begin(I2S_MODE_STD, MIC_RATE, I2S_DATA_BIT_WIDTH_16BIT,
                      I2S_SLOT_MODE_STEREO);
  Serial.printf("MIC_I2S_BEGIN ok=%d\n", ok ? 1 : 0);
  if (!ok) {
    Serial.printf("MIC_I2S_LAST_ERROR %d\n", I2S.lastError());
  }
  return ok;
}

static void micTask(void *) {
  static int16_t buf[MIC_CHUNK_FRAMES * 2];

  bool running = false;
  bool failed = false;

  double sum = 0.0, sumsq = 0.0;
  int16_t mn = 32767, mx = -32768;
  uint32_t frames = 0, shorts = 0;
  uint32_t winStart = 0, ignoreUntil = 0;

  for (;;) {
    if (!micWant) {
      if (running) {
        I2S.end();
        // SCK pin is released again: clear the colour the WS2812 latched
        // while the clock ran (rgbLedWrite only works with the pin free).
        rgbLedWrite(48, 0, 0, 0);
        running = false;
        portENTER_CRITICAL(&micMux);
        micWin.valid = false;
        portEXIT_CRITICAL(&micMux);
        Serial.println("MIC_I2S_END");
      }
      failed = false;               // a fresh page entry retries a failed start
      vTaskDelay(pdMS_TO_TICKS(20));
      continue;
    }

    if (failed) {                   // begin failed: wait for the page to close
      vTaskDelay(pdMS_TO_TICKS(200));
      continue;
    }

    if (!running) {
      if (!micStart()) { failed = true; continue; }
      running = true;
      sum = 0.0; sumsq = 0.0;
      mn = 32767; mx = -32768;
      frames = 0; shorts = 0;
      winStart = millis();
      ignoreUntil = winStart + 150; // let the mic settle after channel start
      continue;
    }

    size_t got = I2S.readBytes((char *)buf, sizeof(buf));
    if (got == 0) {                 // channel stalled/absent: do not hot-spin
      shorts++;
      vTaskDelay(1);
      continue;
    }
    if (got != sizeof(buf)) shorts++;
    const uint32_t fr = (uint32_t)(got / 4);      // stereo 16-bit frames
    for (uint32_t i = 0; i < fr; i++) {
      int16_t l = buf[2 * i];                     // left slot = mic (L/R=GND)
      sum += (double)l;
      sumsq += (double)l * (double)l;
      if (l < mn) mn = l;
      if (l > mx) mx = l;
    }
    frames += fr;

    const uint32_t now = millis();
    if (now - winStart < MIC_WINDOW_MS || frames == 0) continue;

    const double mean = sum / (double)frames;
    double var = sumsq / (double)frames - mean * mean;
    if (var < 0.0) var = 0.0;
    const double ac = sqrt(var);                  // AC RMS = real loudness
    float db = ac < 1.0 ? -90.0f : (float)(20.0 * log10(ac / 32768.0));
    if (db < -90.0f) db = -90.0f;
    if (db > 0.0f) db = 0.0f;

    if ((int32_t)(now - ignoreUntil) >= 0) {
      portENTER_CRITICAL(&micMux);
      micWin.valid  = true;
      micWin.db     = db;
      micWin.ac     = (int32_t)(ac + 0.5);
      micWin.dc     = (int32_t)lround(mean);
      micWin.mn     = mn;
      micWin.mx     = mx;
      micWin.frames = frames;
      micWin.shorts = shorts;
      portEXIT_CRITICAL(&micMux);
    }

    sum = 0.0; sumsq = 0.0;
    mn = 32767; mx = -32768;
    frames = 0; shorts = 0;
    winStart = now;
  }
}

// ---------------------------------------------------------------- touch bus

static uint16_t tsTransfer(uint8_t cmd, uint8_t *onesOut) {
  uint8_t ones = 0;
  digitalWrite(TS_CLK, LOW);
  digitalWrite(TS_CS, LOW);
  for (int8_t i = 7; i >= 0; i--) {
    digitalWrite(TS_DIN, (cmd >> i) & 1 ? HIGH : LOW);
    delayMicroseconds(1);
    digitalWrite(TS_CLK, HIGH);
    delayMicroseconds(1);
    if (digitalRead(TS_DO)) ones++;
    digitalWrite(TS_CLK, LOW);
  }
  uint16_t raw = 0;
  for (uint8_t i = 0; i < 16; i++) {
    digitalWrite(TS_CLK, HIGH);
    delayMicroseconds(1);
    raw = (uint16_t)((raw << 1) | (digitalRead(TS_DO) ? 1 : 0));
    digitalWrite(TS_CLK, LOW);
    delayMicroseconds(1);
  }
  digitalWrite(TS_CS, HIGH);
  digitalWrite(TS_DIN, LOW);   // keeps the GPIO2 onboard LED off between reads
  if (onesOut) *onesOut = ones;
  return raw;
}

static int16_t calX(uint16_t b12) {
  int32_t x = ((int32_t)b12 - (int32_t)CAL_X_MIN_RAW) * (TFT_W - 1) /
              (int32_t)(CAL_X_MAX_RAW - CAL_X_MIN_RAW);
  if (x < 8) x = 8;
  if (x > TFT_W - 9) x = TFT_W - 9;
  return (int16_t)x;
}

static int16_t calY(uint16_t a12) {
  int32_t y = ((int32_t)CAL_Y_TOP_RAW - (int32_t)a12) * (TFT_H - 1) /
              (int32_t)(CAL_Y_TOP_RAW - CAL_Y_BOT_RAW);
  if (y < 8) y = 8;
  if (y > TFT_H - 9) y = TFT_H - 9;
  return (int16_t)y;
}

// ---------------------------------------------------------------- pages

struct Tile {
  int16_t x0, y0, x1, y1;
  const char *label;
  Page page;
  uint16_t accent;
};

static const Tile TILES[] = {
  { 12,  40, 116, 158, "CAMERA",   P_CAMERA,   CYAN},
  {124,  40, 228, 158, "MIC",      P_MIC,      GREEN},
  { 12, 170, 116, 288, "SETTINGS", P_SETTINGS, YELLOW},
  {124, 170, 228, 288, "ABOUT",    P_ABOUT,    WHITE},
};
static const uint8_t TILE_COUNT = (uint8_t)(sizeof(TILES) / sizeof(TILES[0]));

static Page page = P_HOME;
static int8_t hiTile = -1;      // tile highlighted while pressed

static const char *pageName(Page p) {
  switch (p) {
    case P_HOME:     return "HOME";
    case P_CAMERA:   return "CAMERA";
    case P_MIC:      return "MIC";
    case P_SETTINGS: return "SETTINGS";
    case P_ABOUT:    return "ABOUT";
  }
  return "?";
}

// ---------------------------------------------------------------- icons

static void iconCamera(int16_t cx, int16_t cy, uint16_t c) {
  drawBorder(cx - 18, cy - 9, cx + 18, cy + 13, c, 2);
  fillRect(cx + 6, cy - 14, cx + 14, cy - 10, c);
  fillCircle(cx, cy + 2, 8, c);
  fillCircle(cx, cy + 2, 5, TILE_BG);
  fillCircle(cx, cy + 2, 2, c);
}

static void iconMic(int16_t cx, int16_t cy, uint16_t c) {
  fillCircle(cx, cy - 10, 7, c);
  fillRect(cx - 7, cy - 10, cx + 7, cy + 3, c);
  fillCircle(cx, cy + 3, 7, c);
  fillRect(cx - 1, cy + 10, cx + 1, cy + 19, c);
  fillRect(cx - 9, cy + 19, cx + 9, cy + 21, c);
}

static void iconSettings(int16_t cx, int16_t cy, uint16_t c) {
  fillCircle(cx, cy, 12, c);
  fillCircle(cx, cy, 8, TILE_BG);
  fillCircle(cx, cy, 3, c);
  for (int i = 0; i < 8; i++) {
    float a = (float)i * 0.7853982f;     // pi/4 per tooth
    int16_t tx = (int16_t)((float)cx + cosf(a) * 14.0f);
    int16_t ty = (int16_t)((float)cy + sinf(a) * 14.0f);
    fillRect(tx - 2, ty - 2, tx + 2, ty + 2, c);
  }
}

static void iconAbout(int16_t cx, int16_t cy, uint16_t c) {
  fillCircle(cx, cy, 15, c);
  fillCircle(cx, cy, 12, TILE_BG);
  drawText(cx - 5, cy - 7, "I", c, TILE_BG, 2);
}

// ---------------------------------------------------------------- screens

static void drawTile(uint8_t i) {
  const Tile &t = TILES[i];
  fillRect(t.x0, t.y0, t.x1, t.y1, TILE_BG);
  drawBorder(t.x0, t.y0, t.x1, t.y1, t.accent, 2);
  const int16_t cx = (int16_t)((t.x0 + t.x1) / 2);
  switch (t.page) {
    case P_CAMERA:   iconCamera(cx, t.y0 + 45, t.accent); break;
    case P_MIC:      iconMic(cx, t.y0 + 47, t.accent); break;
    case P_SETTINGS: iconSettings(cx, t.y0 + 47, t.accent); break;
    case P_ABOUT:    iconAbout(cx, t.y0 + 47, t.accent); break;
    default: break;
  }
  drawTextCenteredRange(t.x0, t.x1, t.y1 - 22, t.label, WHITE, TILE_BG, 1);
}

static void drawHome() {
  fillScreen(BLACK);
  fillRect(0, 0, TFT_W - 1, 27, NAVY);
  drawText(8, 10, "LOKUMI", WHITE, NAVY, 1);
  drawText(208, 10, "HOME", CYAN, NAVY, 1);
  for (uint8_t i = 0; i < TILE_COUNT; i++) drawTile(i);
  drawTextCentered(300, "TAP AN ICON", GRAY, BLACK, 1);
  hiTile = -1;
}

static void drawAppFrame(const char *title) {
  fillScreen(BLACK);
  fillRect(0, 0, TFT_W - 1, 27, NAVY);
  drawText(8, 10, title, WHITE, NAVY, 1);
  drawText(208, 10, "BACK", CYAN, NAVY, 1);
  drawTextCentered(296, "TAP ANYWHERE TO GO BACK", GRAY, BLACK, 1);
  hiTile = -1;
}

// --- MIC meter -----------------------------------------------------------

// Bar frame (2 px border) and its interior; interior maps -60..0 dBFS.
static const int16_t BAR_X0 = 20,  BAR_Y0 = 142, BAR_X1 = 219, BAR_Y1 = 178;
static const int16_t BAR_IX0 = BAR_X0 + 2, BAR_IY0 = BAR_Y0 + 2,
                     BAR_IX1 = BAR_X1 - 2, BAR_IY1 = BAR_Y1 - 2;
static const int16_t BAR_IW  = BAR_IX1 - BAR_IX0 + 1;     // 196 px

static float meterDb   = -90.0f;   // smoothed display value
static float meterPeak = -90.0f;   // peak-hold marker
static uint32_t meterPeakAt = 0;
static int32_t meterAc = 0, meterDc = 0;

static void micMeterUpdate(uint32_t now) {
  MicWindow w;
  bool has = false;
  portENTER_CRITICAL(&micMux);
  if (micWin.valid) { w = micWin; has = true; }
  portEXIT_CRITICAL(&micMux);

  if (has) {
    if (w.db > meterDb) meterDb = w.db;                  // instant attack
    else meterDb = fmaxf(w.db, meterDb - 6.0f);          // 60 dB/s release
    if (w.db >= meterPeak) {                             // new peak
      meterPeak = w.db;
      meterPeakAt = now;
    } else if (now - meterPeakAt > 700) {                // hold, then decay
      meterPeak = fmaxf(w.db, meterPeak - 2.0f);
    }
    meterAc = w.ac;
    meterDc = w.dc;
  } else {
    meterDb = fmaxf(-90.0f, meterDb - 6.0f);
  }

  fillRect(BAR_IX0, BAR_IY0, BAR_IX1, BAR_IY1, BLACK);
  int16_t wpx = (int16_t)lroundf((meterDb + 60.0f) / 60.0f * (float)BAR_IW);
  if (wpx < 0) wpx = 0;
  if (wpx > BAR_IW) wpx = BAR_IW;
  const uint16_t barColor =
      meterDb > -6.0f ? RED : (meterDb > -20.0f ? YELLOW : GREEN);
  if (wpx > 0) {
    fillRect(BAR_IX0, BAR_IY0, BAR_IX0 + wpx - 1, BAR_IY1, barColor);
  }

  int16_t ppx = (int16_t)lroundf((meterPeak + 60.0f) / 60.0f * (float)BAR_IW);
  if (ppx < 0) ppx = 0;
  if (ppx > BAR_IW - 2) ppx = BAR_IW - 2;
  fillRect(BAR_IX0 + ppx, BAR_IY0, BAR_IX0 + ppx + 1, BAR_IY1, WHITE);

  char line[32];
  // Fixed-width formats keep the centred origin stable between updates.
  snprintf(line, sizeof(line), "%3d DBFS", (int)lroundf(meterDb));
  drawTextCentered(62, line, WHITE, BLACK, 3);
  snprintf(line, sizeof(line), "AC%6ld DC%6ld", (long)meterAc, (long)meterDc);
  drawTextCentered(96, line, GRAY, BLACK, 1);
  snprintf(line, sizeof(line), "PEAK%4d", (int)lroundf(meterPeak));
  drawTextCentered(198, line, GRAY, BLACK, 1);
}

static void drawMicPage() {
  drawAppFrame("MIC LEVEL");
  drawTextCentered(40, "INMP441 16KHZ", GRAY, BLACK, 1);
  drawTextCentered(62, "-90 DBFS", WHITE, BLACK, 3);
  drawTextCentered(96, "AC     0 DC     0", GRAY, BLACK, 1);
  drawTextCentered(122, "LEVEL DBFS", GRAY, BLACK, 1);
  drawBorder(BAR_X0, BAR_Y0, BAR_X1, BAR_Y1, WHITE, 2);
  drawText(BAR_X0, 182, "-60", GRAY, BLACK, 1);
  drawText(BAR_X0 + 65, 182, "-40", GRAY, BLACK, 1);
  drawText(BAR_X0 + 130, 182, "-20", GRAY, BLACK, 1);
  drawText(BAR_X1 - 6, 182, "0", GRAY, BLACK, 1);
  drawTextCentered(198, "PEAK -90", GRAY, BLACK, 1);
  drawTextCentered(226, "RGB LED GLOWS DURING METER", GRAY, BLACK, 1);

  meterDb = -90.0f;
  meterPeak = -90.0f;
  meterPeakAt = 0;
  meterAc = 0;
  meterDc = 0;
  portENTER_CRITICAL(&micMux);
  micWin.valid = false;           // ignore any window from a previous visit
  portEXIT_CRITICAL(&micMux);
  micMeterUpdate(millis());       // draw the empty bar immediately
}

static void drawPage(Page p) {
  switch (p) {
    case P_HOME:
      drawHome();
      return;
    case P_CAMERA:
      drawAppFrame("CAMERA");
      drawTextCentered(120, "STREAM APP", CYAN, BLACK, 2);
      drawTextCentered(152, "NOT BUILT YET", GRAY, BLACK, 1);
      drawTextCentered(170, "ESP32-S3 + OV5640", GRAY, BLACK, 1);
      break;
    case P_MIC:
      drawMicPage();
      break;
    case P_SETTINGS:
      drawAppFrame("SETTINGS");
      drawTextCentered(130, "NOT BUILT YET", GRAY, BLACK, 2);
      drawTextCentered(168, "PLACEHOLDER", GRAY, BLACK, 1);
      break;
    case P_ABOUT:
      drawAppFrame("ABOUT");
      drawText(16, 56,  "MODEL   ESP32-S3 N16R8", GRAY, BLACK, 1);
      drawText(16, 74,  "FLASH   16 MB", GRAY, BLACK, 1);
      drawText(16, 92,  "PSRAM   8 MB OPI", GRAY, BLACK, 1);
      drawText(16, 110, "CAMERA  OV5640", GRAY, BLACK, 1);
      drawText(16, 128, "DISPLAY 240X320 SPI", GRAY, BLACK, 1);
      drawText(16, 146, "TOUCH   XPT2046", GRAY, BLACK, 1);
      drawText(16, 164, "MIC     INMP441", GRAY, BLACK, 1);
      drawText(16, 182, "AUDIO   MAX98357A WIP", GRAY, BLACK, 1);
      drawText(16, 200, "FW      STAGE 6 HOME+MIC", GRAY, BLACK, 1);
      break;
  }
}

static int8_t tileAt(int16_t x, int16_t y) {
  for (uint8_t i = 0; i < TILE_COUNT; i++) {
    const Tile &t = TILES[i];
    if (x >= t.x0 && x <= t.x1 && y >= t.y0 && y <= t.y1) return (int8_t)i;
  }
  return -1;
}

static void openPage(Page p) {
  page = p;
  micWant = (p == P_MIC);         // the mic task starts/stops the I2S channel
  Serial.printf("PAGE=%s\n", pageName(p));
  drawPage(p);
  if (p == P_MIC) Serial.println("MIC_PAGE_ENTER");
}

static void handleTap(int16_t x, int16_t y) {
  if (page == P_HOME) {
    int8_t t = tileAt(x, y);
    if (t < 0) return;
    Serial.printf("TAP tile=%s x=%d y=%d\n", TILES[t].label, x, y);
    openPage(TILES[t].page);
  } else {
    Serial.printf("TAP back x=%d y=%d\n", x, y);
    openPage(P_HOME);
  }
}

// ---------------------------------------------------------------- boot

static void bootAnimation() {
  fillScreen(BLACK);
  drawTextCentered(90, "LOKUMI", WHITE, BLACK, 4);
  drawTextCentered(140, "DESKTOP AI ROBOT", CYAN, BLACK, 1);
  drawTextCentered(166, "STAGE 6 HOME", GRAY, BLACK, 1);

  drawBorder(40, 220, 199, 233, NAVY, 1);
  for (int i = 0; i <= 20; i++) {
    fillRect(42, 222, 42 + (int16_t)(i * 154 / 20), 231, CYAN);
    delay(45);
  }
  drawTextCentered(252, "READY", GREEN, BLACK, 1);
  delay(250);
  Serial.println("BOOT_ANIM_DONE");
}

// ---------------------------------------------------------------- main

void setup() {
  Serial.begin(115200);
  delay(1500);
  Serial.println();
  Serial.println("====================================");
  Serial.println(" LOKUMI / STAGE 6 / HOME UI + MIC METER");
  Serial.println("====================================");
  Serial.printf("Display: SCK=%d MISO=%d MOSI=%d CS=%d DC=%d RST=%d\n",
                TFT_SCK, TFT_MISO, TFT_MOSI, TFT_CS, TFT_DC, TFT_RST);
  Serial.printf("Touch:   CLK=%d DIN=%d DO=%d CS=%d IRQ=%d\n",
                TS_CLK, TS_DIN, TS_DO, TS_CS, IRQ_PIN);
  Serial.printf("Mic:     BCLK=%d WS=%d SD=%d rate=%lu stereo16 (I2S #2, MIC page only)\n",
                MIC_BCLK, MIC_WS, MIC_SD, (unsigned long)MIC_RATE);
  Serial.printf("CAL X=%u..%u Ytop=%u Ybot=%u period=%lums\n",
                CAL_X_MIN_RAW, CAL_X_MAX_RAW, CAL_Y_TOP_RAW, CAL_Y_BOT_RAW,
                (unsigned long)TOUCH_PERIOD_MS);

  // Clear the onboard WS2812: earlier I2S tests left it latched on a
  // random colour.  Done before I2S owns pin 48.
  rgbLedWrite(48, 0, 0, 0);

  pinMode(TFT_CS, OUTPUT);
  digitalWrite(TFT_CS, HIGH);
  pinMode(TFT_DC, OUTPUT);
  digitalWrite(TFT_DC, HIGH);
  pinMode(TFT_RST, OUTPUT);
  digitalWrite(TFT_RST, HIGH);

  pinMode(TS_CLK, OUTPUT);
  digitalWrite(TS_CLK, LOW);
  pinMode(TS_DIN, OUTPUT);
  digitalWrite(TS_DIN, LOW);
  pinMode(TS_CS, OUTPUT);
  digitalWrite(TS_CS, HIGH);
  pinMode(TS_DO, INPUT);
  pinMode(IRQ_PIN, INPUT_PULLUP);

  SPI.begin(TFT_SCK, TFT_MISO, TFT_MOSI, -1);
  SPI.beginTransaction(SPISettings(8000000, MSBFIRST, SPI_MODE0));
  SPI.endTransaction();

  initPanel();
  Serial.println("TFT_INIT_DONE");

  Serial.println("BOOT_ANIM_START");
  bootAnimation();

  BaseType_t taskOk =
      xTaskCreatePinnedToCore(micTask, "mic", 4096, nullptr, 2, nullptr, 0);
  Serial.printf("MIC_TASK ok=%d\n", taskOk == pdPASS ? 1 : 0);

  drawHome();
  Serial.println("HOME_READY");
}

void loop() {
  static uint32_t lastPoll = 0;
  static uint32_t lastHb = 0;
  static uint32_t lastMeter = 0;
  static uint32_t lastMicLog = 0;
  static bool down = false;
  static bool moved = false;
  static int16_t downX = 0, downY = 0, curX = 0, curY = 0;
  static uint32_t downMs = 0;

  uint32_t now = millis();
  if (now - lastPoll < TOUCH_PERIOD_MS) return;
  lastPoll = now;

  uint16_t a  = tsTransfer(0x90, nullptr);
  uint16_t b  = tsTransfer(0xD0, nullptr);
  uint16_t z1 = tsTransfer(0xB1, nullptr);
  uint16_t z2 = tsTransfer(0xC1, nullptr);
  tsTransfer(0x90, nullptr);   // re-enable PENIRQ (PD=00) between cycles

  const uint16_t za = (uint16_t)(z1 >> 3);
  const uint16_t zb = (uint16_t)(z2 >> 3);
  const bool pressed    = (za > 150) && (zb < 3900);
  const bool releasedSig = (za < 80) || (zb > 3950);

  if (!down && pressed) {
    down = true;
    moved = false;
    downMs = now;
    downX = curX = calX((uint16_t)(b >> 3));
    downY = curY = calY((uint16_t)(a >> 3));
    Serial.printf("TOUCH_DOWN x=%d y=%d page=%s\n",
                  (int)downX, (int)downY, pageName(page));
    if (page == P_HOME) {
      int8_t t = tileAt(downX, downY);
      if (t >= 0) {
        hiTile = t;
        const Tile &tt = TILES[t];
        drawBorder(tt.x0, tt.y0, tt.x1, tt.y1, WHITE, 2);
      }
    }
  } else if (down && releasedSig) {
    down = false;
    const uint32_t dur = now - downMs;
    const int16_t dx = (int16_t)abs((int)curX - (int)downX);
    const int16_t dy = (int16_t)abs((int)curY - (int)downY);
    const bool tap = !moved && dur <= TAP_MAX_MS;
    Serial.printf("TOUCH_UP dur=%lums dx=%d dy=%d tap=%d\n",
                  (unsigned long)dur, (int)dx, (int)dy, tap ? 1 : 0);
    if (page == P_HOME && hiTile >= 0) {
      const Tile &tt = TILES[hiTile];
      drawBorder(tt.x0, tt.y0, tt.x1, tt.y1, tt.accent, 2);
      hiTile = -1;
    }
    if (tap) handleTap(downX, downY);     // tap = where the finger went down
    hiTile = -1;
  }

  if (down) {
    curX = calX((uint16_t)(b >> 3));
    curY = calY((uint16_t)(a >> 3));
    if (abs((int)curX - (int)downX) + abs((int)curY - (int)downY) >
        TAP_MAX_MOVE_PX * 2) {
      moved = true;
    }
    if (page == P_HOME && hiTile >= 0 && moved) {
      const Tile &tt = TILES[hiTile];
      drawBorder(tt.x0, tt.y0, tt.x1, tt.y1, tt.accent, 2);
      hiTile = -1;
    }
  }

  // Live mic meter: redraw at 10 Hz while the MIC page is open.
  if (page == P_MIC) {
    if (now - lastMeter >= 100) {
      lastMeter = now;
      micMeterUpdate(now);
    }
    if (now - lastMicLog >= 500) {
      lastMicLog = now;
      MicWindow w = {};
      bool has = false;
      portENTER_CRITICAL(&micMux);
      if (micWin.valid) { w = micWin; has = true; }
      portEXIT_CRITICAL(&micMux);
      Serial.printf("METER db=%d ac=%ld dc=%ld peak=%d min=%d max=%d "
                    "frames=%lu short=%lu\n",
                    has ? (int)lroundf(w.db) : -90,
                    (long)w.ac, (long)w.dc,
                    (int)lroundf(meterPeak), (int)w.mn, (int)w.mx,
                    (unsigned long)w.frames, (unsigned long)w.shorts);
    }
  }

  if (now - lastHb >= 1000) {
    lastHb = now;
    Serial.printf("TS_HB a=%4u b=%4u z1=%4u z2=%4u down=%d page=%s\n",
                  (unsigned)(a >> 3), (unsigned)(b >> 3), za, zb,
                  down ? 1 : 0, pageName(page));
  }
}
