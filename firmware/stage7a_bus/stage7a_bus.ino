/*
 * LOKUMI / Stage 7A - SPI bus speed + DMA probe
 *
 * Purpose: replace the byte-at-a-time Arduino SPI writes with the ESP-IDF
 * spi_master driver and DMA, then find the highest clock the ILI9341-clone
 * panel accepts.  Nothing about the picture is final here; the pattern is
 * chosen to make corruption obvious.
 *
 * What runs:
 *   1. panel init at 10 MHz (same command sequence as stage6)
 *   2. speed sweep: 10 / 20 / 40 / 60 / 80 MHz, 5 s each, on-screen label
 *   3. panel reset + re-init at 10 MHz (recovery), then a 40 MHz run for 60 s
 *   4. screen keeps the last frame; serial prints one FRAME line per second
 *
 * Evidence to collect:
 *   - SPEED_SET req/actual MHz from spi_device_get_actual_freq()
 *   - FRAME flush_ms/frame_ms/mbps/fps per second
 *   - SPEED_END avg/min/max flush per segment
 *   - the operator watches for smearing / shifted bands / colour errors
 *     at each labelled speed and reports the first bad segment
 *
 * Pins (unchanged, verified in stage6):
 *   SCK 42, MOSI 41, CS 47, DC 21, RST 14   (MISO 1 unused)
 *
 * Buffer strategy: one DMA-capable internal buffer, largest that fits
 * (320 rows = 153,600 B; falls back to 160/80/40/16 rows).  Each chunk is
 * rendered into the buffer, then sent as one DMA transaction.  This is not
 * yet the band/damage renderer of 7B - it deliberately sends the whole
 * screen every frame so the bus, not the renderer, is what gets measured.
 *
 * Threading: single task; setup() and loop() both run on core 1, and the
 * SPI ISR is registered on the core that called spi_bus_initialize().
 *
 * Safety: display only, USB powered, no rewiring.
 */

#include <Arduino.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <driver/spi_master.h>
#include <driver/spi_common.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>

#include "font5x7.h"

static const int8_t TFT_SCK  = 42;
static const int8_t TFT_MOSI = 41;
static const int8_t TFT_CS   = 47;
static const int8_t TFT_DC   = 21;
static const int8_t TFT_RST  = 14;

static const int16_t TFT_W = 240;
static const int16_t TFT_H = 320;

static const uint16_t C_BLACK   = 0x0000;
static const uint16_t C_WHITE   = 0xFFFF;
static const uint16_t C_RED     = 0xF800;
static const uint16_t C_GREEN   = 0x07E0;
static const uint16_t C_BLUE    = 0x001F;
static const uint16_t C_CYAN    = 0x07FF;
static const uint16_t C_MAGENTA = 0xF81F;
static const uint16_t C_YELLOW  = 0xFFE0;

static spi_device_handle_t dev = nullptr;
static uint32_t curHz = 0;
static int curKhz = 0;

static uint8_t *fb = nullptr;
static int fbRows = 0;        // rows carried by one DMA transaction
static size_t fbBytes = 0;

static uint32_t frameNo = 0;

// ESP32-S3 caps one GPSPI DMA transaction at 2^18 bits (SPI_MS_DATA_BITLEN
// is an 18-bit field), i.e. 32,768 bytes.  Longer pixel streams are split
// while CS stays low.  The real value is read back after bus init.
static size_t txMaxBytes = 32768;
static uint32_t txErrors = 0;

// Build with -DSOAK_ONLY=1 for the focused visual acceptance run: skip the
// speed sweep and hold 40 MHz for 120 s.  Default 0 keeps the full sweep.
#ifndef SOAK_ONLY
#define SOAK_ONLY 0
#endif

static void halt(const char *why) {
  Serial.printf("STAGE7A_ABORT %s\n", why);
  while (true) delay(1000);
}

// ---------------------------------------------------------------- SPI plumbing

// Small transactions are copied here: internal RAM, 4-byte aligned, so the
// driver never has to bounce a flash-resident buffer.
static uint8_t scratch[64] __attribute__((aligned(4)));

static bool spiSend(const void *data, size_t n, bool keepCs) {
  if (!dev) return false;
  spi_transaction_t t;
  memset(&t, 0, sizeof(t));
  t.length = n * 8;
  t.tx_buffer = data;
  if (keepCs) t.flags |= SPI_TRANS_CS_KEEP_ACTIVE;
  const esp_err_t err = spi_device_polling_transmit(dev, &t);
  if (err != ESP_OK) {
    if (txErrors < 8) {
      Serial.printf("SPI_TX_FAIL n=%u err=%d\n", (unsigned)n, (int)err);
    }
    txErrors++;
    return false;
  }
  return true;
}

static void cmd8(uint8_t c) {
  scratch[0] = c;
  digitalWrite(TFT_DC, LOW);
  spiSend(scratch, 1, false);
}

static void cmdData(uint8_t c, const uint8_t *d, size_t n) {
  if (!dev) return;
  spi_device_acquire_bus(dev, portMAX_DELAY);
  scratch[0] = c;
  digitalWrite(TFT_DC, LOW);
  spiSend(scratch, 1, true);
  memcpy(scratch, d, n);
  digitalWrite(TFT_DC, HIGH);
  spiSend(scratch, n, false);
  spi_device_release_bus(dev);
}

// 0x2A / 0x2B / 0x2C with CS held low from the command through the pixels.
static bool windowBegin(int x0, int y0, int x1, int y1) {
  if (!dev) return false;
  uint8_t b[4];
  if (spi_device_acquire_bus(dev, portMAX_DELAY) != ESP_OK) return false;

  scratch[0] = 0x2A;
  digitalWrite(TFT_DC, LOW);
  if (!spiSend(scratch, 1, true)) { spi_device_release_bus(dev); return false; }
  b[0] = (uint8_t)(x0 >> 8); b[1] = (uint8_t)x0;
  b[2] = (uint8_t)(x1 >> 8); b[3] = (uint8_t)x1;
  memcpy(scratch, b, 4);
  digitalWrite(TFT_DC, HIGH);
  if (!spiSend(scratch, 4, true)) { spi_device_release_bus(dev); return false; }

  scratch[0] = 0x2B;
  digitalWrite(TFT_DC, LOW);
  if (!spiSend(scratch, 1, true)) { spi_device_release_bus(dev); return false; }
  b[0] = (uint8_t)(y0 >> 8); b[1] = (uint8_t)y0;
  b[2] = (uint8_t)(y1 >> 8); b[3] = (uint8_t)y1;
  memcpy(scratch, b, 4);
  digitalWrite(TFT_DC, HIGH);
  if (!spiSend(scratch, 4, true)) { spi_device_release_bus(dev); return false; }

  scratch[0] = 0x2C;            // RAMWR; CS stays low for the pixel stream
  digitalWrite(TFT_DC, LOW);
  if (!spiSend(scratch, 1, true)) { spi_device_release_bus(dev); return false; }
  digitalWrite(TFT_DC, HIGH);
  return true;
}

// The pixel stream is split into <= txMaxBytes transactions.  Every chunk but
// the last keeps CS active, so the panel sees one uninterrupted RAMWR stream.
static bool windowPixels(const uint8_t *data, size_t n) {
  bool ok = true;
  while (n > 0) {
    const size_t chunk = n > txMaxBytes ? txMaxBytes : n;
    const bool more = chunk < n;
    if (!spiSend(data, chunk, more)) { ok = false; break; }
    data += chunk;
    n -= chunk;
  }
  spi_device_release_bus(dev);
  return ok;
}

static bool addDevice(uint32_t hz) {
  if (dev) {
    const esp_err_t rerr = spi_bus_remove_device(dev);
    if (rerr != ESP_OK) {
      Serial.printf("SPI_REMOVE_FAIL err=%d\n", (int)rerr);
      return false;                 // keep the handle; caller halts
    }
    dev = nullptr;
  }
  spi_device_interface_config_t cfg;
  memset(&cfg, 0, sizeof(cfg));
  cfg.clock_speed_hz = (int)hz;
  cfg.mode = 0;
  cfg.spics_io_num = TFT_CS;
  cfg.queue_size = 1;

  esp_err_t err = spi_bus_add_device(SPI2_HOST, &cfg, &dev);
  if (err != ESP_OK) {
    Serial.printf("SPI_ADD_FAIL hz=%lu err=%d\n", (unsigned long)hz, (int)err);
    dev = nullptr;
    return false;
  }
  int khz = (int)(hz / 1000u);
  if (spi_device_get_actual_freq(dev, &khz) != ESP_OK) khz = (int)(hz / 1000u);
  curHz = hz;
  curKhz = khz;
  Serial.printf("SPEED_SET req_mhz=%.1f actual_mhz=%.2f\n",
                hz / 1e6, khz / 1000.0);
  return true;
}

// ---------------------------------------------------------------- panel init

static bool panelInit() {
  const uint32_t err0 = txErrors;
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

  return txErrors == err0;
}

// ---------------------------------------------------------------- drawing

static int8_t fontIndex(char c) {
  if (c >= 'a' && c <= 'z') c = (char)(c - 32);
  const char *p = strchr(FONT_CHARS, c);
  if (!p || c == '\0') return -1;
  return (int8_t)(p - FONT_CHARS);
}

static void bandPixel(int x, int y, uint16_t color, int by0, int rows) {
  if (x < 0 || x >= TFT_W) return;
  if (y < by0 || y >= by0 + rows) return;
  uint8_t *q = fb + (size_t)(y - by0) * TFT_W * 2 + (size_t)x * 2;
  q[0] = (uint8_t)(color >> 8);
  q[1] = (uint8_t)color;
}

static void bandRect(int x0, int y0, int x1, int y1, uint16_t color,
                     int by0, int rows) {
  if (x0 < 0) x0 = 0;
  if (x1 >= TFT_W) x1 = TFT_W - 1;
  int ya = y0 > by0 ? y0 : by0;
  int yb = y1 < by0 + rows - 1 ? y1 : by0 + rows - 1;
  for (int y = ya; y <= yb; y++) {
    uint8_t *row = fb + (size_t)(y - by0) * TFT_W * 2;
    for (int x = x0; x <= x1; x++) {
      row[x * 2] = (uint8_t)(color >> 8);
      row[x * 2 + 1] = (uint8_t)color;
    }
  }
}

static void drawTextBand(int x, int y, const char *s, uint16_t fg, uint16_t bg,
                         int scale, int by0, int rows) {
  int cx = x;
  while (*s) {
    int8_t idx = fontIndex(*s);
    if (idx >= 0) {
      for (int ry = 0; ry < FONT_H; ry++) {
        uint8_t bits = FONT5X7[idx][ry];
        for (int col = 0; col < FONT_W; col++) {
          uint16_t c = (bits & (1u << col)) ? fg : bg;
          for (int sy = 0; sy < scale; sy++) {
            for (int sx = 0; sx < scale; sx++) {
              bandPixel(cx + col * scale + sx, y + ry * scale + sy, c,
                        by0, rows);
            }
          }
        }
      }
    }
    cx += 6 * scale;
    s++;
  }
}

static void renderBand(int by0, int rows, uint32_t f, const char *label) {
  static const uint16_t bars[6] = {C_RED, C_GREEN, C_BLUE,
                                   C_CYAN, C_MAGENTA, C_YELLOW};
  const int off = (int)((f * 2u) & 15u);
  const int sqx = 120 + (int)(70.0f * cosf(f * 0.06f)) - 12;
  const int sqy = 160 + (int)(100.0f * sinf(f * 0.06f)) - 12;

  for (int yy = 0; yy < rows; yy++) {
    const int y = by0 + yy;
    uint8_t *row = fb + (size_t)yy * TFT_W * 2;
    for (int x = 0; x < TFT_W; x++) {
      uint16_t c;
      if (y >= 288) {
        c = bars[x / 40];
      } else if (x >= sqx && x < sqx + 24 && y >= sqy && y < sqy + 24) {
        c = C_RED;
      } else {
        c = ((((x + off) >> 4) ^ (y >> 4)) & 1) ? C_WHITE : C_BLACK;
      }
      row[x * 2] = (uint8_t)(c >> 8);
      row[x * 2 + 1] = (uint8_t)c;
    }
  }

  // Label: white plate, black text, so it reads on both checker colours.
  int chars = (int)strlen(label);
  int plateW = chars * 18 + 10;
  bandRect(8, 8, 8 + plateW, 35, C_WHITE, by0, rows);
  drawTextBand(13, 12, label, C_BLACK, C_WHITE, 3, by0, rows);
}

// ---------------------------------------------------------------- frame loop

static bool runFrames(uint32_t durationMs, const char *label) {
  const uint32_t tEnd = millis() + durationMs;
  const uint32_t segStart = millis();
  uint32_t frames = 0;
  uint32_t lastPrint = millis();
  uint64_t sumFlush = 0;
  uint64_t minFlush = ~0ull;
  uint64_t maxFlush = 0;

  while ((int32_t)(millis() - tEnd) < 0) {
    const uint64_t tFrame0 = (uint64_t)esp_timer_get_time();
    uint64_t flushUs = 0;
    const uint32_t f = frameNo++;

    for (int y0 = 0; y0 < TFT_H; y0 += fbRows) {
      const int rows = (TFT_H - y0 < fbRows) ? (TFT_H - y0) : fbRows;
      renderBand(y0, rows, f, label);
      if (!windowBegin(0, y0, TFT_W - 1, y0 + rows - 1)) {
        Serial.printf("SEGMENT_ABORT mhz=%.1f reason=window\n", curKhz / 1000.0);
        return false;
      }
      const uint64_t t1 = (uint64_t)esp_timer_get_time();
      const bool sent = windowPixels(fb, (size_t)rows * TFT_W * 2);
      const uint64_t t2 = (uint64_t)esp_timer_get_time();
      if (!sent) {
        Serial.printf("SEGMENT_ABORT mhz=%.1f reason=pixels\n", curKhz / 1000.0);
        return false;
      }
      flushUs += t2 - t1;
    }

    const uint64_t frameUs = (uint64_t)esp_timer_get_time() - tFrame0;
    frames++;
    sumFlush += flushUs;
    if (flushUs < minFlush) minFlush = flushUs;
    if (flushUs > maxFlush) maxFlush = flushUs;

    if (millis() - lastPrint >= 1000) {
      const double pixelsBytes = (double)TFT_W * TFT_H * 2.0;
      const double mbps = pixelsBytes * 8.0 / (double)flushUs;  // bit/us = Mbit/s
      Serial.printf("FRAME mhz=%.2f f=%lu flush_ms=%.2f frame_ms=%.2f "
                    "mbps=%.2f fps=%.1f\n",
                    curKhz / 1000.0, (unsigned long)f,
                    flushUs / 1000.0, frameUs / 1000.0,
                    mbps, 1e6 / (double)frameUs);
      lastPrint += 1000;
    }
  }

  const uint32_t elapsed = millis() - segStart;
  Serial.printf("SPEED_END req_mhz=%.1f actual_mhz=%.2f frames=%lu "
                "avg_flush_ms=%.2f min_ms=%.2f max_ms=%.2f elapsed_ms=%lu\n",
                curHz / 1e6, curKhz / 1000.0, (unsigned long)frames,
                (double)sumFlush / 1000.0 / (frames ? frames : 1),
                (double)minFlush / 1000.0, (double)maxFlush / 1000.0,
                (unsigned long)elapsed);
  return true;
}

// Static soak: the same picture every pass (f = 0), so any change on the
// panel is a real fault, not the test animation.  A 20 s no-write hold at
// the end separates write-path artefacts from backlight/power flicker.
static bool runStaticSoak(uint32_t durationMs, const char *label) {
  const uint32_t tStart = millis();
  const uint32_t tEnd = tStart + durationMs;
  uint32_t passes = 0;
  uint64_t sumFlush = 0;
  uint64_t minFlush = ~0ull;
  uint64_t maxFlush = 0;
  uint32_t lastPrint = millis();

  while ((int32_t)(millis() - tEnd) < 0) {
    uint64_t flushUs = 0;
    for (int y0 = 0; y0 < TFT_H; y0 += fbRows) {
      const int rows = (TFT_H - y0 < fbRows) ? (TFT_H - y0) : fbRows;
      renderBand(y0, rows, 0, label);          // f = 0: frozen pattern
      if (!windowBegin(0, y0, TFT_W - 1, y0 + rows - 1)) {
        Serial.printf("STATIC_ABORT mhz=%.2f reason=window\n",
                      curKhz / 1000.0);
        return false;
      }
      const uint64_t t1 = (uint64_t)esp_timer_get_time();
      if (!windowPixels(fb, (size_t)rows * TFT_W * 2)) {
        Serial.printf("STATIC_ABORT mhz=%.2f reason=pixels\n",
                      curKhz / 1000.0);
        return false;
      }
      flushUs += (uint64_t)esp_timer_get_time() - t1;
    }

    passes++;
    sumFlush += flushUs;
    if (flushUs < minFlush) minFlush = flushUs;
    if (flushUs > maxFlush) maxFlush = flushUs;

    if (millis() - lastPrint >= 1000) {
      Serial.printf("STATIC mhz=%.2f passes=%lu flush_ms=%.2f\n",
                    curKhz / 1000.0, (unsigned long)passes,
                    flushUs / 1000.0);
      lastPrint += 1000;
    }
    delay(450);
  }

  Serial.printf("STATIC_END actual_mhz=%.2f passes=%lu avg_flush_ms=%.2f "
                "min_ms=%.2f max_ms=%.2f elapsed_ms=%lu\n",
                curKhz / 1000.0, (unsigned long)passes,
                (double)sumFlush / 1000.0 / (passes ? passes : 1),
                (double)minFlush / 1000.0, (double)maxFlush / 1000.0,
                (unsigned long)(millis() - tStart));
  return true;
}

// ---------------------------------------------------------------- setup

void setup() {
  Serial.begin(115200);
  delay(300);

  Serial.println();
  Serial.println("STAGE7A_BOOT");
  Serial.printf("CHIP %s rev=%d cores=%d\n", ESP.getChipModel(),
                ESP.getChipRevision(), ESP.getChipCores());
  Serial.printf("HEAP free=%u largest_dma=%u\n", (unsigned)ESP.getFreeHeap(),
                (unsigned)heap_caps_get_largest_free_block(
                    MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));

  pinMode(TFT_DC, OUTPUT);
  pinMode(TFT_RST, OUTPUT);
  digitalWrite(TFT_DC, HIGH);
  digitalWrite(TFT_RST, HIGH);

  static const int candidates[] = {TFT_H, 160, 80, 40, 16};
  for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
    const size_t bytes = (size_t)candidates[i] * TFT_W * 2;
    fb = (uint8_t *)heap_caps_malloc(bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (fb) {
      fbRows = candidates[i];
      fbBytes = bytes;
      break;
    }
  }
  if (!fb) {
    Serial.println("FB_ALLOC_FAIL");
    while (true) delay(1000);
  }
  Serial.printf("FB rows=%d bytes=%u aligned=%d\n", fbRows,
                (unsigned)fbBytes, (int)(((uintptr_t)fb & 3u) == 0));

  spi_bus_config_t bus;
  memset(&bus, 0, sizeof(bus));
  bus.mosi_io_num = TFT_MOSI;
  bus.miso_io_num = -1;
  bus.sclk_io_num = TFT_SCK;
  bus.quadwp_io_num = -1;
  bus.quadhd_io_num = -1;
  bus.data4_io_num = -1;              // GPIO0 is BOOT strap / mic WS: never touch
  bus.data5_io_num = -1;
  bus.data6_io_num = -1;
  bus.data7_io_num = -1;
  bus.max_transfer_sz = (int)txMaxBytes;   // one DMA transaction, not one frame

  esp_err_t err = spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO);
  if (err != ESP_OK) {
    Serial.printf("SPI_BUS_FAIL err=%d\n", (int)err);
    while (true) delay(1000);
  }
  size_t maxTx = 0;
  if (spi_bus_get_max_transaction_len(SPI2_HOST, &maxTx) != ESP_OK ||
      maxTx == 0) {
    maxTx = 32768;
  }
  txMaxBytes = maxTx & ~(size_t)3;
  if (txMaxBytes > 32640) txMaxBytes = 32640;   // 68 rows; stays below the 2^18-bit edge
  Serial.printf("SPI_BUS_OK host=SPI2 dma=auto tx_max_bytes=%u\n",
                (unsigned)txMaxBytes);

  if (!addDevice(8000000u)) {          // same clock as the proven stage6 path
    Serial.println("PANEL_ABORT no_device");
    while (true) delay(1000);
  }
  if (!panelInit()) halt("PANEL_INIT_FAIL");
  Serial.println("PANEL_INIT done mhz=8");

#if SOAK_ONLY
  // Focused visual acceptance: no sweep, a frozen picture at 40 MHz, then a
  // 20 s no-write hold.  Only real panel faults can change the image.
  if (!addDevice(40000000u)) halt("SOAK_ADD_FAIL");
  char soakLabel[16];
  snprintf(soakLabel, sizeof(soakLabel), "%.0f MHZ", curKhz / 1000.0);
  Serial.printf("STATIC_BEGIN actual_mhz=%.2f hold_ms=60000\n",
                curKhz / 1000.0);
  if (!runStaticSoak(60000, soakLabel)) halt("STATIC_SPI_FAULT");
  Serial.println("STATIC_HOLD 20000");
  delay(20000);
  Serial.println("STAGE7A_STATIC_DONE");
  while (true) delay(1000);
#else
  // 60 MHz is not reachable from the 80 MHz APB source (integer pre/n divider
  // falls back to 40 MHz); the sweep uses only points this chip can make.
  static const uint32_t sweep[] = {10000000u, 20000000u, 40000000u,
                                   80000000u};
  for (size_t i = 0; i < sizeof(sweep) / sizeof(sweep[0]); i++) {
    if (!addDevice(sweep[i])) halt("SWEEP_ADD_FAIL");
    char label[16];
    snprintf(label, sizeof(label), "%.0f MHZ", curKhz / 1000.0);
    Serial.printf("SPEED_BEGIN req_mhz=%.1f actual_mhz=%.2f hold_ms=5000\n",
                  sweep[i] / 1e6, curKhz / 1000.0);
    if (!runFrames(5000, label)) halt("SWEEP_SPI_FAULT");
  }

  // Recover from whatever a too-fast segment may have done to the panel.
  if (!addDevice(8000000u)) halt("RECOVER_ADD_FAIL");
  if (!panelInit()) halt("PANEL_REINIT_FAIL");
  Serial.println("PANEL_REINIT done mhz=8");

  if (!addDevice(40000000u)) halt("RUN_ADD_FAIL");
  char runLabel[16];
  snprintf(runLabel, sizeof(runLabel), "%.0f MHZ", curKhz / 1000.0);
  Serial.printf("RUN_BEGIN actual_mhz=%.2f hold_ms=60000\n", curKhz / 1000.0);
  if (!runFrames(60000, runLabel)) halt("RUN_SPI_FAULT");
  Serial.println("RUN_END");

  Serial.println("STAGE7A_DONE");
  while (true) delay(1000);
#endif
}

void loop() {}
