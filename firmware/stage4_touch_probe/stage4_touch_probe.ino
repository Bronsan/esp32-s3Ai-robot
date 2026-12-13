/*
 * LOKUMI / Stage 4 TFT touch probe (XPT2046, unconfirmed)
 *
 * Module : 2.8" TFT SPI 240x320 with resistive touch on the same header
 * Display wiring: unchanged from stage4_tft_text
 *          VCC -> 5V (J1 open), LED -> 3V3, GND -> GND,
 *          SCK=42 MISO=1 MOSI=41 CS=47 DC=21 RST=14
 * Touch wiring (new), through the breadboard 3-way junction:
 *          T_CLK(5)->SCK(8) blue, T_DIN(3)->SDI(9) green,
 *          T_DO(2)->SDO(6) yellow
 *          T_CS(4)->GPIO40 direct, T_IRQ(1) unconnected
 *          See docs/STAGE4_TOUCH.md.
 *
 * The probe reads four XPT2046 channels at 1 MHz and shows them on the
 * panel; the serial log prints one line every 250 ms. Touch is detected
 * empirically: values must change while a finger presses the screen.
 *
 * SAFETY: rewire only with all USB-C cables unplugged.
 */

#include <SPI.h>
#include <string.h>

#include "font5x7.h"

static const int8_t TFT_SCK  = 42;
static const int8_t TFT_MISO = 1;
static const int8_t TFT_MOSI = 41;
static const int8_t TFT_CS   = 47;
static const int8_t TFT_DC   = 21;
static const int8_t TFT_RST  = 14;
static const int8_t TOUCH_CS = 40;

static const int16_t TFT_W = 240;
static const int16_t TFT_H = 320;

static const uint16_t BLACK = 0x0000;
static const uint16_t WHITE = 0xFFFF;
static const uint16_t CYAN  = 0x07FF;
static const uint16_t GREEN = 0x07E0;
static const uint16_t GRAY  = 0x8410;
static const uint16_t BLUE  = 0x001F;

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
  static const uint8_t c0[]  = {0x23};              // PWCTR1
  static const uint8_t c1[]  = {0x10};              // PWCTR2
  static const uint8_t c5[]  = {0x3E, 0x28};        // VMCTR1
  static const uint8_t c7[]  = {0x86};              // VMCTR2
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

static void fillRect(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint16_t color) {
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

// ---------------------------------------------------------------- text

static int8_t fontIndex(char c) {
  if (c >= 'a' && c <= 'z') c = (char)(c - 32);
  const char *p = strchr(FONT_CHARS, c);
  if (!p || c == '\0') return -1;
  return (int8_t)(p - FONT_CHARS);
}

static void drawChar(int16_t x, int16_t y, char c, uint16_t color, uint16_t bg,
                     uint8_t scale) {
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

// ---------------------------------------------------------------- touch

// XPT2046 4-wire protocol: send the control byte, read two bytes, keep the
// top 12 bits (the result is MSB-aligned with a trailing null bit).
static uint16_t xptReadRaw(uint8_t cmd, uint16_t *raw16) {
  SPI.beginTransaction(SPISettings(1000000, MSBFIRST, SPI_MODE0));
  digitalWrite(TOUCH_CS, LOW);
  SPI.transfer(cmd);
  uint8_t hi = SPI.transfer(0x00);
  uint8_t lo = SPI.transfer(0x00);
  digitalWrite(TOUCH_CS, HIGH);
  SPI.endTransaction();
  // Restore the display clock: the raw display helpers do not open their
  // own transactions.
  SPI.beginTransaction(SPISettings(8000000, MSBFIRST, SPI_MODE0));
  SPI.endTransaction();
  uint16_t raw = ((uint16_t)hi << 8) | lo;
  if (raw16) *raw16 = raw;
  return (uint16_t)(raw >> 3);
}

static uint16_t xptRead(uint8_t cmd) { return xptReadRaw(cmd, nullptr); }

// ---------------------------------------------------------------- screen

static void drawValue(int16_t y, uint16_t v) {
  char buf[8];
  snprintf(buf, sizeof(buf), "%4u", v);
  drawText(64, y, buf, WHITE, BLACK, 2);
}

static void drawStaticScreen() {
  fillScreen(BLACK);
  fillRect(4, 4, 235, 5, BLUE);
  fillRect(4, 314, 235, 315, BLUE);
  fillRect(4, 4, 5, 315, BLUE);
  fillRect(234, 4, 235, 315, BLUE);

  drawTextCentered(30, "TOUCH PROBE", WHITE, BLACK, 2);
  drawTextCentered(66, "PRESS THE SCREEN", CYAN, BLACK, 1);

  drawText(34, 110, "A", GREEN, BLACK, 2);
  drawText(34, 150, "B", GREEN, BLACK, 2);
  drawText(34, 190, "Z", GREEN, BLACK, 2);

  drawTextCentered(240, "RAW 12-BIT VALUES", GRAY, BLACK, 1);
  drawTextCentered(290, "A=0X90 B=0XD0 Z=0XB1", GRAY, BLACK, 1);
}

// ---------------------------------------------------------------- main

void setup() {
  Serial.begin(115200);
  delay(1500);
  Serial.println();
  Serial.println("====================================");
  Serial.println(" LOKUMI / STAGE 4 / TOUCH PROBE");
  Serial.println("====================================");
  Serial.printf("Display: SCK=%d MISO=%d MOSI=%d CS=%d DC=%d RST=%d\n",
                TFT_SCK, TFT_MISO, TFT_MOSI, TFT_CS, TFT_DC, TFT_RST);
  Serial.printf("Touch  : CS=%d (shares SCK/MISO/MOSI)\n", TOUCH_CS);

  pinMode(TFT_CS, OUTPUT);
  digitalWrite(TFT_CS, HIGH);
  pinMode(TFT_DC, OUTPUT);
  digitalWrite(TFT_DC, HIGH);
  pinMode(TFT_RST, OUTPUT);
  digitalWrite(TFT_RST, HIGH);
  pinMode(TOUCH_CS, OUTPUT);
  digitalWrite(TOUCH_CS, HIGH);

  SPI.begin(TFT_SCK, TFT_MISO, TFT_MOSI, -1);
  // Apply the display clock, then release the bus lock. A transaction left
  // open here deadlocks the touch read's own beginTransaction().
  SPI.beginTransaction(SPISettings(8000000, MSBFIRST, SPI_MODE0));
  SPI.endTransaction();

  initPanel();
  Serial.println("TFT_INIT_DONE");
  drawStaticScreen();
  Serial.println("TOUCH_PROBE_READY");

  uint16_t raw = 0;
  uint16_t v = xptReadRaw(0x90, &raw);
  Serial.printf("TOUCH_DEBUG cmd90 raw=0x%04X value=%u\n", raw, v);
}

void loop() {
  static uint32_t last = 0;
  uint32_t now = millis();
  if (now - last < 250) return;
  last = now;

  uint16_t a  = xptRead(0x90);
  uint16_t b  = xptRead(0xD0);
  uint16_t z1 = xptRead(0xB1);
  uint16_t z2 = xptRead(0xC1);

  Serial.printf("TOUCH a=%4u b=%4u z1=%4u z2=%4u\n", a, b, z1, z2);

  drawValue(110, a);
  drawValue(150, b);
  drawValue(190, z1);
}
