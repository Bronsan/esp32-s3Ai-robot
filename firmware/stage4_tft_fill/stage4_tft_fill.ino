/*
 * LOKUMI / Stage 4 TFT fill test
 *
 * Module : 2.8" TFT SPI 240x320 (ILI9341-class), 14-pin header
 * Wiring : VCC -> 5V (J1 open), LED -> 3V3, GND -> GND,
 *          SCK=42 MISO=1 MOSI=41 CS=47 DC=21 RST=14
 *
 * No library: raw 4-wire SPI init table (same values as Adafruit_ILI9341)
 * followed by full-screen color fills and a 4-quadrant pattern.
 * The serial markers tell us exactly how far the panel got.
 *
 * SAFETY: rewire only with all USB-C cables unplugged.
 */

#include <SPI.h>

static const int8_t TFT_SCK  = 42;
static const int8_t TFT_MISO = 1;
static const int8_t TFT_MOSI = 41;
static const int8_t TFT_CS   = 47;
static const int8_t TFT_DC   = 21;
static const int8_t TFT_RST  = 14;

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
  cmdData(0xB6, dfun, sizeof(dfun));      // DFUNCTR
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

static void fillRect(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1, uint16_t color) {
  setWindow(x0, y0, x1, y1);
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

static void fillScreen(uint16_t color) { fillRect(0, 0, 239, 319, color); }

void setup() {
  Serial.begin(115200);
  delay(1500);
  Serial.println();
  Serial.println("====================================");
  Serial.println(" LOKUMI / STAGE 4 / TFT FILL TEST");
  Serial.println("====================================");
  Serial.printf("Pins: SCK=%d MISO=%d MOSI=%d CS=%d DC=%d RST=%d\n",
                TFT_SCK, TFT_MISO, TFT_MOSI, TFT_CS, TFT_DC, TFT_RST);

  pinMode(TFT_CS, OUTPUT);
  digitalWrite(TFT_CS, HIGH);
  pinMode(TFT_DC, OUTPUT);
  digitalWrite(TFT_DC, HIGH);
  pinMode(TFT_RST, OUTPUT);
  digitalWrite(TFT_RST, HIGH);

  SPI.begin(TFT_SCK, TFT_MISO, TFT_MOSI, -1);
  SPI.beginTransaction(SPISettings(8000000, MSBFIRST, SPI_MODE0));

  initPanel();
  Serial.println("TFT_INIT_DONE");

  fillScreen(0xF800); Serial.println("TFT_FILL_RED");      delay(1200);
  fillScreen(0x07E0); Serial.println("TFT_FILL_GREEN");    delay(1200);
  fillScreen(0x001F); Serial.println("TFT_FILL_BLUE");     delay(1200);
  fillScreen(0xFFFF); Serial.println("TFT_FILL_WHITE");    delay(1200);
  fillScreen(0x0000); Serial.println("TFT_FILL_BLACK");    delay(800);

  fillRect(0,   0,   119, 159, 0xF800);   // top-left red
  fillRect(120, 0,   239, 159, 0x07E0);   // top-right green
  fillRect(0,   160, 119, 319, 0x001F);   // bottom-left blue
  fillRect(120, 160, 239, 319, 0xFFFF);   // bottom-right white
  Serial.println("TFT_QUADRANTS_RED_GREEN_BLUE_WHITE");
}

void loop() {
  static uint32_t last = 0;
  if (millis() - last >= 5000) {
    last = millis();
    Serial.println("TFT_ALIVE");
  }
}
