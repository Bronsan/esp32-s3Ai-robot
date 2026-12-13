/*
 * LOKUMI / Stage 4 TFT touch - dedicated touch bus + cursor (v8)
 *
 * What the diagnostics established (2026-11-24):
 *   - The shared-SPI breadboard junction did not conduct: after the
 *     breadboard swap the panel went white (SCK/MOSI never reached the
 *     module) and every MISO candidate behaved as a floating pin.  With
 *     the direct display wires restored the panel works again and the
 *     read-ID returns 00 00 00 00 (clone-panel behaviour).
 *   - The XPT2046 itself is alive: its PENIRQ output (T_IRQ, TFT pin 1,
 *     wired to GPIO38) latched nine presses in
 *     docs/stage4_touch_irq_direct_serial.log.  Nothing is wrong with the
 *     chip; the touch signal wires were simply not reaching it.
 *
 * So the touch no longer shares the display bus at all.  It gets its own
 * four pins, all on the right header, bit-banged at ~300 kHz (SPI mode 0,
 * XPT2046 limit 2.5 MHz):
 *
 *   T_CLK (TFT pin 5) -> GPIO39   right column, 8th from top
 *   T_DIN (TFT pin 3) -> GPIO2    right column, 4th from top
 *   T_DO  (TFT pin 2) -> GPIO46   left column, 13th from top
 *   T_CS  (TFT pin 4) -> GPIO40   right column, 7th from top
 *   T_IRQ (TFT pin 1) -> GPIO38   right column, 9th from top
 *
 * Press detection comes from the Z channels, not from PENIRQ: the 0xB1 /
 * 0xC1 conversions use PD=01, which disables PENIRQ open-drain pull-down
 * between cycles, so a 50 ms poll can never see it.  Each cycle therefore
 * ends with one extra PD=00 conversion that re-enables PENIRQ, and the
 * T_IRQ level (GPIO38, kept from the earlier proof-of-life test) is
 * printed as an independent cross-check.
 *
 * GPIO46 is a strapping pin (ROM log select) but is high-Z at boot with
 * the touch chip deselected, and this build only ever reads it - the
 * chip's push-pull DOUT drives it once the bus is clocked.
 *
 * The display keeps its direct wires untouched: SCK 42, SDI 41, SDO 1,
 * DC 21, RST 14, CS 47, LED 3V3, VCC 5V, GND.
 *
 * GPIO2 also drives the onboard LED.  DIN is left LOW between reads so
 * the LED stays off; during the short read bursts it may flicker faintly.
 * That is expected and does not affect the touch chip.
 *
 * Commands: 0x90 / 0xD0 = the two coordinate channels (which is X is
 * decided by measurement), 0xB1 / 0xC1 = Z1 / Z2 (touch pressure).
 * Raw 16 bits are printed unshifted; the 12-bit value is raw >> 3.
 *
 * Safety: rewire only with all USB-C cables unplugged.  See
 * docs/STAGE4_TOUCH.md.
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

// Dedicated touch bus (never shares a pin with the display).
static const int8_t TS_CLK = 39;
static const int8_t TS_DIN = 2;
static const int8_t TS_DO  = 46;
static const int8_t TS_CS  = 40;

// T_IRQ -> GPIO38: the XPT2046 PENIRQ output, open-drain, LOW while the
// panel is touched.  Only ever an input here.
static const int8_t IRQ_PIN = 38;

static const int16_t TFT_W = 240;
static const int16_t TFT_H = 320;

// Calibration from the five-press sweep (docs/stage4_touch_calib_serial.log,
// 2026-11-24): b is the screen X axis (left low, right high); a is the
// screen Y axis (top high, bottom low, so it is inverted).  Corner raw
// values are averaged per side.
static const uint16_t CAL_X_MIN_RAW = 735;    // left edge  (b)
static const uint16_t CAL_X_MAX_RAW = 3193;   // right edge (b)
static const uint16_t CAL_Y_TOP_RAW = 3582;   // top edge   (a)
static const uint16_t CAL_Y_BOT_RAW = 882;    // bottom edge(a)

// Touch readout period: 100 ms gives a usable ~10 fps cursor.
static const uint32_t TOUCH_PERIOD_MS = 100;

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

// ---------------------------------------------------------------- display probe

// Library read probe on the display bus.  Direct wiring returns
// 00 00 00 00 for this clone panel; anything else means the display data
// path moved.
static void spiReadProbe(uint8_t cmd, uint8_t *buf, size_t n) {
  SPI.beginTransaction(SPISettings(1000000, MSBFIRST, SPI_MODE0));
  digitalWrite(TFT_CS, LOW);
  digitalWrite(TFT_DC, LOW);
  SPI.transfer(cmd);
  digitalWrite(TFT_DC, HIGH);
  for (size_t i = 0; i < n; i++) buf[i] = SPI.transfer(0x00);
  digitalWrite(TFT_CS, HIGH);
  SPI.endTransaction();
  SPI.beginTransaction(SPISettings(8000000, MSBFIRST, SPI_MODE0));
  SPI.endTransaction();
}

// ---------------------------------------------------------------- touch bus

// One XPT2046 conversion on the dedicated bus.  SPI mode 0: DIN changes
// while CLK is low, DO is sampled right after CLK rises.  Returns the raw
// 16 bits; `onesOut` counts how many of the eight command clocks sampled
// high (a healthy idle line is normally high here).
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

// ---------------------------------------------------------------- cursor

static int16_t cursorX = -1;
static int16_t cursorY = -1;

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

static void drawCross(int16_t x, int16_t y, uint16_t color) {
  fillRect(x - 6, y, x + 6, y, color);
  fillRect(x, y - 6, x, y + 6, color);
}

static void cursorTo(int16_t x, int16_t y) {
  if (cursorX >= 0) drawCross(cursorX, cursorY, BLACK);
  drawCross(x, y, CYAN);
  cursorX = x;
  cursorY = y;
}

static void cursorHide() {
  if (cursorX >= 0) drawCross(cursorX, cursorY, BLACK);
  cursorX = -1;
  cursorY = -1;
}

// ---------------------------------------------------------------- screen

static void drawStaticScreen() {
  fillScreen(BLACK);
  fillRect(4, 4, 235, 5, BLUE);
  fillRect(4, 314, 235, 315, BLUE);
  fillRect(4, 4, 5, 315, BLUE);
  fillRect(234, 4, 235, 315, BLUE);

  drawTextCentered(30, "TOUCH CURSOR", WHITE, BLACK, 2);
  drawTextCentered(70, "PRESS OR DRAG", CYAN, BLACK, 1);

  drawText(16, 96, "CURSOR FOLLOWS TOUCH", GREEN, BLACK, 1);
  drawText(16, 112, "CLK39 DIN2 DO46 CS40", GRAY, BLACK, 1);
  drawText(16, 128, "IRQ38 PENIRQ", GRAY, BLACK, 1);

  drawTextCentered(290, "CALIBRATION V8", GRAY, BLACK, 1);
}

// ---------------------------------------------------------------- main

void setup() {
  Serial.begin(115200);
  delay(1500);
  Serial.println();
  Serial.println("====================================");
  Serial.println(" LOKUMI / STAGE 4 / TOUCH V8 CURSOR");
  Serial.println("====================================");
  Serial.printf("Display: SCK=%d MISO=%d MOSI=%d CS=%d DC=%d RST=%d\n",
                TFT_SCK, TFT_MISO, TFT_MOSI, TFT_CS, TFT_DC, TFT_RST);
  Serial.printf("Touch:   CLK=%d DIN=%d DO=%d CS=%d IRQ=%d\n",
                TS_CLK, TS_DIN, TS_DO, TS_CS, IRQ_PIN);
  Serial.printf("CAL X=%u..%u Ytop=%u Ybot=%u period=%lums\n",
                CAL_X_MIN_RAW, CAL_X_MAX_RAW, CAL_Y_TOP_RAW, CAL_Y_BOT_RAW,
                (unsigned long)TOUCH_PERIOD_MS);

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
  Serial.printf("IRQ_READY pin=%d level=%d\n",
                IRQ_PIN, (int)digitalRead(IRQ_PIN));

  SPI.begin(TFT_SCK, TFT_MISO, TFT_MOSI, -1);
  // Apply the display clock, then release the bus lock.  A transaction
  // left open here deadlocks the next beginTransaction().
  SPI.beginTransaction(SPISettings(8000000, MSBFIRST, SPI_MODE0));
  SPI.endTransaction();

  initPanel();
  drawStaticScreen();
  Serial.println("TFT_INIT_DONE");

  uint8_t id[4] = {0, 0, 0, 0};
  spiReadProbe(0x04, id, 4);
  Serial.printf("SPIID %02X %02X %02X %02X\n", id[0], id[1], id[2], id[3]);

  Serial.println("TOUCH_BUS_READY");
}

void loop() {
  static uint32_t lastRead = 0;
  static bool touched = false;
  static uint32_t presses = 0;
  static uint16_t minA = 0, maxA = 0, minB = 0, maxB = 0;

  uint32_t now = millis();
  if (now - lastRead < TOUCH_PERIOD_MS) return;
  lastRead = now;

  uint8_t ones = 0;
  uint16_t a  = tsTransfer(0x90, &ones);
  uint16_t b  = tsTransfer(0xD0, nullptr);
  uint16_t z1 = tsTransfer(0xB1, nullptr);
  uint16_t z2 = tsTransfer(0xC1, nullptr);
  // 0xB1/0xC1 leave PENIRQ disabled (PD=01); one more PD=00 conversion
  // re-enables it so T_IRQ reflects touch between cycles.
  tsTransfer(0x90, nullptr);

  // Press gating from the Z channels (12-bit values): untouched reads
  // z1 = 0 and z2 ~= 4095; pressed z1 climbs into the hundreds while z2
  // drops.  Measured margins (docs/stage4_touch_calib_serial.log):
  // pressed z1 210..2161, z2 2204..3741.
  const uint16_t za = (uint16_t)(z1 >> 3);
  const uint16_t zb = (uint16_t)(z2 >> 3);
  const bool willPress   = (za > 150) && (zb < 3900);
  const bool willRelease = (za < 80)  || (zb > 3950);

  if (!touched && willPress) {
    touched = true;
    presses++;
    minA = maxA = a;
    minB = maxB = b;
    Serial.printf("PRESS_DETECTED t=%lu n=%lu z1=%04X z2=%04X\n",
                  (unsigned long)now, (unsigned long)presses, z1, z2);
  } else if (touched && willRelease) {
    touched = false;
    cursorHide();
    Serial.printf("RELEASE t=%lu a=[%04X..%04X] b=[%04X..%04X] irq=%d\n",
                  (unsigned long)now, minA, maxA, minB, maxB,
                  (int)digitalRead(IRQ_PIN));
  }

  int16_t x = 0;
  int16_t y = 0;
  if (touched) {
    x = calX((uint16_t)(b >> 3));
    y = calY((uint16_t)(a >> 3));
    cursorTo(x, y);
    if (a < minA) minA = a;
    if (a > maxA) maxA = a;
    if (b < minB) minB = b;
    if (b > maxB) maxB = b;
  }

  Serial.printf("TS a=%04X(%4u) b=%04X(%4u) z1=%04X(%4u) z2=%04X(%4u) "
                "ones=%u irq=%d %s",
                a, (unsigned)(a >> 3), b, (unsigned)(b >> 3),
                z1, (unsigned)(z1 >> 3), z2, (unsigned)(z2 >> 3),
                (unsigned)ones, (int)digitalRead(IRQ_PIN),
                touched ? "DOWN" : "up");
  if (touched) Serial.printf(" -> %d,%d\n", (int)x, (int)y);
  else Serial.println();
}
