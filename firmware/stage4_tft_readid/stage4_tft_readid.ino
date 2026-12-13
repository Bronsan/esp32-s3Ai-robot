/*
 * LOKUMI / Stage 4 TFT read-ID probe
 *
 * Module : 2.8" TFT SPI 240x320 V1.2, ILI9341-class
 * Wiring : see docs/STAGE4_TFT.md
 *
 * This sketch only resets the TFT and reads ID / power-mode / MADCTL over
 * 4-wire SPI. It does not initialize the panel or draw anything.
 * The read repeats every 2 s so the result is visible whenever the serial
 * monitor is attached, no matter when the board was powered up.
 *
 * SAFETY: wire and rewire only with all USB-C cables unplugged.
 */

#include <SPI.h>

static const int TFT_SCK  = 42;
static const int TFT_MISO = 1;
static const int TFT_MOSI = 41;
static const int TFT_CS   = 47;
static const int TFT_DC   = 21;
static const int TFT_RST  = 14;

static uint32_t pass = 0;
static uint32_t lastPassMs = 0;

static void tftCs(bool active) {
  digitalWrite(TFT_CS, active ? LOW : HIGH);
}

static uint8_t tftReadCommand8(uint8_t cmd) {
  digitalWrite(TFT_DC, LOW);
  tftCs(true);
  SPI.transfer(cmd);
  digitalWrite(TFT_DC, HIGH);
  // ILI9341 4-wire read: the first byte on SDO is a dummy cycle,
  // the parameter is the second byte (datasheet 8.2.5 / 8.2.6).
  SPI.transfer(0x00);               // dummy
  uint8_t value = SPI.transfer(0x00);
  tftCs(false);
  return value;
}

static void tftReadIdOnce() {
  pass++;
  Serial.printf("TFT_READ_ID_BEGIN pass=%lu\n", (unsigned long)pass);

  // 0x04 Read Display Identification Information: keep CS low across command+data.
  digitalWrite(TFT_DC, LOW);
  tftCs(true);
  SPI.transfer(0x04);
  digitalWrite(TFT_DC, HIGH);
  uint8_t id[4];
  for (int i = 0; i < 4; i++) {
    id[i] = SPI.transfer(0x00);
  }
  tftCs(false);
  Serial.printf("READ_ID_04: %02X %02X %02X %02X\n",
                id[0], id[1], id[2], id[3]);

  bool ili9341 = (id[0] == 0x93 && id[1] == 0x41) ||
                 (id[1] == 0x93 && id[2] == 0x41) ||
                 (id[2] == 0x93 && id[3] == 0x41);
  bool st7789 = (id[0] == 0x85 && id[1] == 0x85) ||
                (id[1] == 0x85 && id[2] == 0x85) ||
                (id[2] == 0x85 && id[3] == 0x85);
  bool st7735 = (id[0] == 0x7C && id[1] == 0x89 && id[2] == 0xF0) ||
                (id[1] == 0x7C && id[2] == 0x89 && id[3] == 0xF0);

  if (ili9341) {
    Serial.println("TFT_ID_ILI9341_OK");
  } else if (st7789) {
    Serial.println("TFT_ID_ST7789");
  } else if (st7735) {
    Serial.println("TFT_ID_ST7735");
  } else {
    Serial.println("TFT_ID_UNKNOWN");
  }

  uint8_t powerMode = tftReadCommand8(0x0A);
  Serial.printf("READ_POWER_MODE_0A: %02X\n", powerMode);

  uint8_t madctl = tftReadCommand8(0x0B);
  Serial.printf("READ_MADCTL_0B: %02X\n", madctl);

  Serial.println("TFT_READ_ID_DONE");
}

void setup() {
  Serial.begin(115200);
  delay(1500);
  Serial.println();
  Serial.println("==============================================");
  Serial.println(" LOKUMI ROBOT / STAGE 4 / TFT READ ID");
  Serial.println("==============================================");
  Serial.printf("Pins: SCK=%d MISO=%d MOSI=%d CS=%d DC=%d RST=%d\n",
                TFT_SCK, TFT_MISO, TFT_MOSI, TFT_CS, TFT_DC, TFT_RST);

  pinMode(TFT_CS, OUTPUT);
  digitalWrite(TFT_CS, HIGH);
  pinMode(TFT_DC, OUTPUT);
  digitalWrite(TFT_DC, HIGH);
  pinMode(TFT_RST, OUTPUT);
  digitalWrite(TFT_RST, LOW);
  delay(20);
  digitalWrite(TFT_RST, HIGH);
  delay(150);

  SPI.begin(TFT_SCK, TFT_MISO, TFT_MOSI, -1);
  SPI.beginTransaction(SPISettings(1000000, MSBFIRST, SPI_MODE0));

  tftReadIdOnce();
  lastPassMs = millis();
}

void loop() {
  if (millis() - lastPassMs >= 2000) {
    lastPassMs = millis();
    tftReadIdOnce();
  }
}
