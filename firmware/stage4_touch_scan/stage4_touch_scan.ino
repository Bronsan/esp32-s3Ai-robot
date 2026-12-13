/*
 * LOKUMI / Stage 4 TFT touch IRQ probe (v5: PENIRQ truth test)
 *
 * v4 result: every MISO candidate (1/2/3) reads FFFF floating and pulled
 * up, 0000 pulled down, and shows no MOSI coupling - there is no driver on
 * the MISO net at all.  The v3 "data" on GPIO2 did not reproduce, so it
 * was an artifact of a floating wire.  Before chasing the MISO wiring any
 * further we need to know whether the touch chip is alive at all.
 *
 * The XPT2046 PENIRQ output answers that without SPI: it is open-drain and
 * pulls LOW whenever the panel is touched, in any state.  One wire from
 * TFT pin 1 (T_IRQ) to GPIO38 (which already has a board pull-up) is
 * enough.  GPIO38 is only ever an input here.
 *
 * Kept from the previous builds: display init and screen, the boot display
 * read-ID scan (a fresh look after any rewiring), and a light MISO readout
 * on pins 1/2 so a moved wire shows up immediately.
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

// T_IRQ (TFT pin 1) -> GPIO38.  Open-drain output of the XPT2046, active
// low while the panel is touched; the board's TF-slot circuit already
// pulls this pin up.  Only ever an input here.
static const int8_t IRQ_PIN  = 38;

static const uint8_t CS_CANDIDATES[] = {40, 39, 38};
static const uint8_t CS_COUNT = sizeof(CS_CANDIDATES) / sizeof(CS_CANDIDATES[0]);

// Boot-time display read-ID scan over every plausible MISO pin.
static const uint8_t MISO_CANDIDATES[] = {
  1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 15, 16, 17, 18, 0, 45, 46, 48
};
static const uint8_t MISO_COUNT =
    sizeof(MISO_CANDIDATES) / sizeof(MISO_CANDIDATES[0]);

// Pins under test in the periodic block: 1 (intended), 2 (live data),
// 3 (dead control).
static const uint8_t TEST_PINS[] = {1, 2, 3};
static const uint8_t TEST_COUNT = sizeof(TEST_PINS) / sizeof(TEST_PINS[0]);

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

// ---------------------------------------------------------------- bus

// Display read probe through the SPI library.  Kept only for comparison
// with the bit-bang read that follows: the same command returned
// 00 00 00 00 when the TFT was wired directly.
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

// Drop the SPI peripheral and own the pins as plain GPIOs.  From here on
// nothing depends on the library's MISO routing.
static void releaseSpiBus() {
  SPI.end();
  pinMode(TFT_CS, OUTPUT);   digitalWrite(TFT_CS, HIGH);
  pinMode(TFT_DC, OUTPUT);   digitalWrite(TFT_DC, HIGH);
  pinMode(TFT_RST, OUTPUT);  digitalWrite(TFT_RST, HIGH);
  pinMode(TFT_SCK, OUTPUT);  digitalWrite(TFT_SCK, LOW);
  pinMode(TFT_MOSI, OUTPUT); digitalWrite(TFT_MOSI, LOW);
  pinMode(TFT_MISO, INPUT);
}

static void bbIdle() {
  digitalWrite(TFT_SCK, LOW);
  digitalWrite(TFT_MOSI, LOW);
}

// One clocked byte, MSB first, SPI mode 0: MOSI changes while SCK is low,
// MISO is read right after SCK rises.  Returns the byte the slave drove and
// counts how many of its bits were high (the idle level during a command).
static uint8_t bbByteOut(uint8_t v, int8_t miso, uint8_t *ones) {
  uint8_t in = 0;
  for (int8_t i = 7; i >= 0; i--) {
    digitalWrite(TFT_MOSI, (v >> i) & 1 ? HIGH : LOW);
    digitalWrite(TFT_SCK, HIGH);
    delayMicroseconds(1);
    uint8_t bit = digitalRead(miso) ? 1 : 0;
    digitalWrite(TFT_SCK, LOW);
    delayMicroseconds(1);
    in = (uint8_t)((in << 1) | bit);
    if (ones && bit) (*ones)++;
  }
  return in;
}

// Display read ID by bit-bang on any pin.  Five reply bytes are printed so
// the dummy/first byte can be located by eye.
static void bbDisplayId(uint8_t miso, uint8_t out[5]) {
  pinMode(miso, INPUT);
  digitalWrite(TFT_CS, HIGH);
  digitalWrite(TFT_DC, HIGH);
  bbIdle();
  digitalWrite(TFT_CS, LOW);
  digitalWrite(TFT_DC, LOW);
  bbByteOut(0x04, miso, nullptr);
  digitalWrite(TFT_DC, HIGH);
  for (uint8_t i = 0; i < 5; i++) out[i] = bbByteOut(0x00, miso, nullptr);
  digitalWrite(TFT_CS, HIGH);
}

// Boot-time display read-ID scan: one line per candidate pin.
static void scanDisplayId() {
  for (uint8_t m = 0; m < MISO_COUNT; m++) {
    int8_t miso = (int8_t)MISO_CANDIDATES[m];
    uint8_t b[5] = {0, 0, 0, 0, 0};
    pinMode(miso, INPUT);
    digitalWrite(TFT_CS, HIGH);
    digitalWrite(TFT_DC, HIGH);
    bbIdle();
    digitalWrite(TFT_CS, LOW);
    digitalWrite(TFT_DC, LOW);
    uint8_t ones = 0;
    bbByteOut(0x04, miso, &ones);
    digitalWrite(TFT_DC, HIGH);
    for (uint8_t i = 0; i < 5; i++) b[i] = bbByteOut(0x00, miso, nullptr);
    digitalWrite(TFT_CS, HIGH);
    Serial.printf("DID miso=%d idle=%u %02X %02X %02X %02X %02X\n",
                  miso, (unsigned)ones, b[0], b[1], b[2], b[3], b[4]);
  }
}

// XPT2046 conversion with a selectable input mode:
//   0 = plain input (floating), 1 = INPUT_PULLDOWN, 2 = INPUT_PULLUP.
// A real push-pull DOUT ignores the 45k pull; a floating line follows it.
static uint16_t bbTouchMode(int8_t miso, int8_t cs, uint8_t cmd, uint8_t mode,
                            uint8_t *cmdOnes) {
  if (mode == 1)      pinMode(miso, INPUT_PULLDOWN);
  else if (mode == 2) pinMode(miso, INPUT_PULLUP);
  else                pinMode(miso, INPUT);
  pinMode(cs, OUTPUT);
  digitalWrite(cs, HIGH);
  bbIdle();
  digitalWrite(cs, LOW);
  uint8_t ones = 0;
  bbByteOut(cmd, miso, &ones);
  uint8_t hi = bbByteOut(0x00, miso, nullptr);
  uint8_t lo = bbByteOut(0x00, miso, nullptr);
  digitalWrite(cs, HIGH);
  if (cmdOnes) *cmdOnes = ones;
  return (uint16_t)((hi << 8) | lo);
}

// Echo test: every chip-select high, clock 16 bits while MOSI carries a
// fixed level/pattern.  A floating pin repeats what MOSI couples into it.
static uint16_t bbEcho(int8_t miso, uint8_t mosiByte) {
  pinMode(miso, INPUT);
  for (uint8_t i = 0; i < CS_COUNT; i++) {
    pinMode(CS_CANDIDATES[i], OUTPUT);
    digitalWrite(CS_CANDIDATES[i], HIGH);
  }
  bbIdle();
  uint16_t in = 0;
  for (uint8_t i = 0; i < 16; i++) {
    digitalWrite(TFT_MOSI, (mosiByte & 0x01) ? HIGH : LOW);
    digitalWrite(TFT_SCK, HIGH);
    delayMicroseconds(1);
    in = (uint16_t)((in << 1) | (digitalRead(miso) ? 1 : 0));
    digitalWrite(TFT_SCK, LOW);
    delayMicroseconds(1);
  }
  return in;
}

// Weak internal pulls cannot fight an external resistor: report what the
// line sits at with each pull enabled, then release it as an input.
static void probePin(uint8_t pin, int *pd, int *pu) {
  pinMode(pin, INPUT_PULLDOWN);
  delayMicroseconds(800);
  *pd = digitalRead(pin);
  pinMode(pin, INPUT_PULLUP);
  delayMicroseconds(800);
  *pu = digitalRead(pin);
  pinMode(pin, INPUT);
}

// ---------------------------------------------------------------- irq

// PENIRQ latch: the XPT2046 pulls T_IRQ low while the panel is touched,
// independent of SPI, chip-select and MISO.  A working latch proves the
// chip is powered and alive; no latch means the chip never sees power or
// the T_IRQ wire is not where we think it is.
static bool irqDown = false;
static uint32_t irqPresses = 0;
static uint32_t irqLastMs = 0;

static void pollIrq() {
  int level = digitalRead(IRQ_PIN);
  if (!irqDown && level == LOW) {
    irqDown = true;
    irqPresses++;
    irqLastMs = millis();
    Serial.printf("IRQ_DOWN t=%lu presses=%lu\n",
                  (unsigned long)irqLastMs, (unsigned long)irqPresses);
  } else if (irqDown && level == HIGH) {
    irqDown = false;
    Serial.printf("IRQ_UP t=%lu\n", (unsigned long)millis());
  }
}

// ---------------------------------------------------------------- screen

static void drawStaticScreen() {
  fillScreen(BLACK);
  fillRect(4, 4, 235, 5, BLUE);
  fillRect(4, 314, 235, 315, BLUE);
  fillRect(4, 4, 5, 315, BLUE);
  fillRect(234, 4, 235, 315, BLUE);

  drawTextCentered(30, "TOUCH IRQ", WHITE, BLACK, 2);
  drawTextCentered(70, "PRESS THE SCREEN", CYAN, BLACK, 1);

  drawText(16, 96, "IRQ WIRE ON GPIO38", GREEN, BLACK, 1);

  drawTextCentered(280, "PENIRQ TRUTH TEST", GRAY, BLACK, 1);
}

// ---------------------------------------------------------------- main

void setup() {
  Serial.begin(115200);
  delay(1500);
  Serial.println();
  Serial.println("====================================");
  Serial.println(" LOKUMI / STAGE 4 / TOUCH V5 IRQ");
  Serial.println("====================================");
  Serial.printf("Display: SCK=%d MISO=%d MOSI=%d CS=%d DC=%d RST=%d\n",
                TFT_SCK, TFT_MISO, TFT_MOSI, TFT_CS, TFT_DC, TFT_RST);

  pinMode(TFT_CS, OUTPUT);
  digitalWrite(TFT_CS, HIGH);
  pinMode(TFT_DC, OUTPUT);
  digitalWrite(TFT_DC, HIGH);
  pinMode(TFT_RST, OUTPUT);
  digitalWrite(TFT_RST, HIGH);
  for (uint8_t i = 0; i < CS_COUNT; i++) {
    pinMode(CS_CANDIDATES[i], OUTPUT);
    digitalWrite(CS_CANDIDATES[i], HIGH);
  }

  SPI.begin(TFT_SCK, TFT_MISO, TFT_MOSI, -1);
  // Apply the display clock, then release the bus lock. A transaction left
  // open here deadlocks the next beginTransaction().
  SPI.beginTransaction(SPISettings(8000000, MSBFIRST, SPI_MODE0));
  SPI.endTransaction();

  initPanel();
  drawStaticScreen();
  Serial.println("TFT_INIT_DONE");

  // Reference point: the library's own read, same command that returned
  // 00 00 00 00 when the TFT was wired directly.
  uint8_t id[4] = {0, 0, 0, 0};
  spiReadProbe(0x04, id, 4);
  Serial.printf("SPIID %02X %02X %02X %02X\n", id[0], id[1], id[2], id[3]);

  releaseSpiBus();
  uint8_t bb[5] = {0, 0, 0, 0, 0};
  bbDisplayId(TFT_MISO, bb);
  Serial.printf("BBID %02X %02X %02X %02X %02X\n",
                bb[0], bb[1], bb[2], bb[3], bb[4]);

  scanDisplayId();
  Serial.println("DID_SCAN_DONE");
  pinMode(IRQ_PIN, INPUT_PULLUP);   // the scan may have reset it
  Serial.printf("IRQ_READY pin=%d level=%d\n",
                IRQ_PIN, (int)digitalRead(IRQ_PIN));
}

void loop() {
  static uint32_t lastPoll = 0;
  static uint32_t lastFull = 0;
  uint32_t now = millis();

  if (now - lastPoll >= 50) {
    lastPoll = now;
    pollIrq();
  }

  if (now - lastFull < 2000) return;
  lastFull = now;

  uint8_t bb[5] = {0, 0, 0, 0, 0};
  bbDisplayId(TFT_MISO, bb);
  Serial.printf("BBID %02X %02X %02X %02X %02X\n",
                bb[0], bb[1], bb[2], bb[3], bb[4]);

  for (uint8_t i = 0; i < TEST_COUNT; i++) {
    int pd = 0;
    int pu = 0;
    probePin(TEST_PINS[i], &pd, &pu);
    Serial.printf("P pin=%u pd=%d pu=%d\n", (unsigned)TEST_PINS[i], pd, pu);
  }

  // Light MISO readout: if a wire gets moved, data appears here at once.
  uint16_t a1 = bbTouchMode(1, 39, 0x90, 0, nullptr);
  uint16_t z1 = bbTouchMode(1, 39, 0xB1, 0, nullptr);
  uint16_t a2 = bbTouchMode(2, 39, 0x90, 0, nullptr);
  uint16_t z2 = bbTouchMode(2, 39, 0xB1, 0, nullptr);

  Serial.printf("IRQ level=%d presses=%lu last=%lu | p1 a=%04X z1=%04X "
                "p2 a=%04X z1=%04X\n",
                (int)digitalRead(IRQ_PIN), (unsigned long)irqPresses,
                (unsigned long)irqLastMs, a1, z1, a2, z2);
}
