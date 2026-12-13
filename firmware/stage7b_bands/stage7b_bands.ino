/*
 * LOKUMI / Stage 7B - 16-row bands + damage rendering
 *
 * 7A proved 40 MHz is clean but a full-frame write disturbs the panel while
 * it scans (no TE): the image flickers during writes and is perfectly still
 * when writes stop.  7B therefore never sends a full frame in normal use:
 * the screen is split into 20 bands of 16 rows (7,680 B each, 1.54 ms at
 * 40 MHz); drawing marks damaged bands and only those are rendered + sent.
 * No damage -> no SPI traffic at all.
 *
 * Test sequence (90 s):
 *   SMALL 60 s : 24x24 square bouncing at 60 fps, 2-4 bands per frame
 *   IDLE  10 s : label change only, then frames=0
 *   BAR   15 s : 120x48 bar, 4-8 bands per frame
 *   IDLE   5 s : frames=0
 *
 * Serial evidence per second:
 *   FRAME phase=.. frames=.. bands=.. busy_ms=.. band_ms=.. fps=..
 *   IDLE  mhz=.. frames=0 bands=0
 *
 * Pins unchanged: SCK 42, MOSI 41, CS 47, DC 21, RST 14.
 * Display only, USB powered, no rewiring.
 */

#include <Arduino.h>
#include <stdio.h>
#include <string.h>

#include <driver/spi_master.h>
#include <driver/spi_common.h>
#include <esp_timer.h>

#include "font5x7.h"

static const int8_t TFT_SCK  = 42;
static const int8_t TFT_MOSI = 41;
static const int8_t TFT_CS   = 47;
static const int8_t TFT_DC   = 21;
static const int8_t TFT_RST  = 14;

static const int16_t TFT_W = 240;
static const int16_t TFT_H = 320;

static const int16_t BAND_H = 16;
static const int16_t BAND_COUNT = TFT_H / BAND_H;      // 20
static const uint32_t ALL_BANDS = (1u << BAND_COUNT) - 1u;

// v2 palette in RGB565 (same roles as docs/DESKTOP_UI.md 4.2)
static const uint16_t C_BG     = 0xEF5F;   // #EDEBFB
static const uint16_t C_GRID   = 0xDEBE;   // #D9D6F2
static const uint16_t C_INK    = 0x3A0E;   // #3F4270
static const uint16_t C_MUTED  = 0x5B11;   // #5F638C
static const uint16_t C_ACCENT = 0x6BDD;   // #6F78E8
static const uint16_t C_WHITE  = 0xFFFF;

static spi_device_handle_t dev = nullptr;
static int curKhz = 0;

static uint8_t bandBuf[BAND_H * TFT_W * 2] __attribute__((aligned(4)));
static uint32_t dirty = 0;
static uint32_t statBands = 0;
static uint64_t statFlushUs = 0;

static const char *phaseName = "SMALL";

struct Sprite {
  int x, y, w, h;
  int vx, vy;
};
static Sprite sprite = {20, 96, 24, 24, 3, 2};

static void halt(const char *why) {
  Serial.printf("STAGE7B_ABORT %s\n", why);
  while (true) delay(1000);
}

// ---------------------------------------------------------------- SPI plumbing

static uint8_t scratch[64] __attribute__((aligned(4)));
static size_t txMaxBytes = 32768;
static uint32_t txErrors = 0;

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

  scratch[0] = 0x2C;
  digitalWrite(TFT_DC, LOW);
  if (!spiSend(scratch, 1, true)) { spi_device_release_bus(dev); return false; }
  digitalWrite(TFT_DC, HIGH);
  return true;
}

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
      return false;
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
  curKhz = khz;
  Serial.printf("SPEED_SET req_mhz=%.1f actual_mhz=%.2f\n", hz / 1e6,
                khz / 1000.0);
  return true;
}

// ---------------------------------------------------------------- panel init

static bool panelInit() {
  const uint32_t err0 = txErrors;
  digitalWrite(TFT_RST, LOW);
  delay(20);
  digitalWrite(TFT_RST, HIGH);
  delay(150);

  cmd8(0x01);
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

static inline void putPixel(int x, int yy, uint16_t color) {
  uint8_t *q = bandBuf + (size_t)yy * TFT_W * 2 + (size_t)x * 2;
  q[0] = (uint8_t)(color >> 8);
  q[1] = (uint8_t)color;
}

static void bandPixel(int x, int y, uint16_t color, int by0, int rows) {
  if (x < 0 || x >= TFT_W) return;
  if (y < by0 || y >= by0 + rows) return;
  putPixel(x, y - by0, color);
}

static void bandRect(int x0, int y0, int x1, int y1, uint16_t color,
                     int by0, int rows) {
  if (x0 < 0) x0 = 0;
  if (x1 >= TFT_W) x1 = TFT_W - 1;
  int ya = y0 > by0 ? y0 : by0;
  int yb = y1 < by0 + rows - 1 ? y1 : by0 + rows - 1;
  for (int y = ya; y <= yb; y++) {
    for (int x = x0; x <= x1; x++) putPixel(x, y - by0, color);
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

static void bandBackground(int y0) {
  for (int yy = 0; yy < BAND_H; yy++) {
    const int y = y0 + yy;
    for (int x = 0; x < TFT_W; x++) {
      const uint16_t c = ((x & 15) == 0 || (y & 15) == 0) ? C_GRID : C_BG;
      putPixel(x, yy, c);
    }
  }
}

static void renderBand(int b) {
  const int y0 = b * BAND_H;
  bandBackground(y0);

  // Static header/footer are fully inside one band each, so their plates
  // never need a second band's write.
  bandRect(6, 0, 118, 15, C_BG, y0, BAND_H);
  drawTextBand(8, 1, "LOKUMI 7B", C_INK, C_BG, 2, y0, BAND_H);

  bandRect(6, 32, 70, 47, C_BG, y0, BAND_H);
  drawTextBand(8, 33, phaseName, C_ACCENT, C_BG, 2, y0, BAND_H);

  bandRect(6, 288, 178, 303, C_BG, y0, BAND_H);
  drawTextBand(8, 289, "BAND 16 40 MHZ", C_MUTED, C_BG, 2, y0, BAND_H);

  bandRect(sprite.x, sprite.y, sprite.x + sprite.w - 1,
           sprite.y + sprite.h - 1, C_ACCENT, y0, BAND_H);
  bandRect(sprite.x + 3, sprite.y + 3, sprite.x + 6, sprite.y + 6,
           C_WHITE, y0, BAND_H);
}

// ---------------------------------------------------------------- damage

static void damageRect(int x0, int y0, int x1, int y1) {
  if (x0 < 0) x0 = 0;
  if (y0 < 0) y0 = 0;
  if (x1 >= TFT_W) x1 = TFT_W - 1;
  if (y1 >= TFT_H) y1 = TFT_H - 1;
  if (x0 > x1 || y0 > y1) return;
  const int b0 = y0 / BAND_H;
  const int b1 = y1 / BAND_H;
  for (int b = b0; b <= b1; b++) dirty |= (1u << b);
}

static bool flushDirty() {
  statBands = 0;
  statFlushUs = 0;
  uint32_t mask = dirty;
  dirty = 0;
  while (mask) {
    const int b = __builtin_ctz(mask);
    mask &= mask - 1;
    renderBand(b);
    const int y0 = b * BAND_H;
    if (!windowBegin(0, y0, TFT_W - 1, y0 + BAND_H - 1)) return false;
    const uint64_t t1 = (uint64_t)esp_timer_get_time();
    if (!windowPixels(bandBuf, sizeof(bandBuf))) return false;
    statFlushUs += (uint64_t)esp_timer_get_time() - t1;
    statBands++;
  }
  return true;
}

// ---------------------------------------------------------------- motion

static void setSprite(int x, int y, int w, int h, int vx, int vy) {
  damageRect(sprite.x, sprite.y, sprite.x + sprite.w - 1,
             sprite.y + sprite.h - 1);
  sprite.x = x; sprite.y = y; sprite.w = w; sprite.h = h;
  sprite.vx = vx; sprite.vy = vy;
  damageRect(x, y, x + w - 1, y + h - 1);
}

static void moveSprite(bool bar) {
  const int ox = sprite.x;
  const int oy = sprite.y;
  sprite.x += sprite.vx;
  if (!bar) {
    sprite.y += sprite.vy;
    if (sprite.x < 16) { sprite.x = 16; sprite.vx = -sprite.vx; }
    else if (sprite.x + sprite.w > 224) {
      sprite.x = 224 - sprite.w; sprite.vx = -sprite.vx;
    }
    if (sprite.y < 64) { sprite.y = 64; sprite.vy = -sprite.vy; }
    else if (sprite.y + sprite.h > 248) {
      sprite.y = 248 - sprite.h; sprite.vy = -sprite.vy;
    }
  } else {
    if (sprite.x < 8) { sprite.x = 8; sprite.vx = -sprite.vx; }
    else if (sprite.x + sprite.w > 232) {
      sprite.x = 232 - sprite.w; sprite.vx = -sprite.vx;
    }
  }
  damageRect(ox, oy, ox + sprite.w - 1, oy + sprite.h - 1);
  damageRect(sprite.x, sprite.y, sprite.x + sprite.w - 1,
             sprite.y + sprite.h - 1);
}

// ---------------------------------------------------------------- phases

enum { MODE_SMALL, MODE_IDLE, MODE_BAR };

struct Phase {
  const char *name;
  uint32_t ms;
  uint8_t mode;
};

static const Phase PHASES[] = {
  {"SMALL", 60000, MODE_SMALL},
  {"IDLE",  10000, MODE_IDLE},
  {"BAR",   15000, MODE_BAR},
  {"IDLE",   5000, MODE_IDLE},
};

static void runPhases() {
  for (size_t i = 0; i < sizeof(PHASES) / sizeof(PHASES[0]); i++) {
    const Phase &ph = PHASES[i];
    if (strcmp(phaseName, ph.name) != 0) {
      phaseName = ph.name;
      damageRect(6, 32, 70, 47);
    }
    if (ph.mode == MODE_BAR && sprite.w != 120) {
      setSprite(20, 120, 120, 48, 3, 0);
    }

    const uint32_t tStart = millis();
    const uint32_t tEnd = tStart + ph.ms;
    Serial.printf("PHASE %s ms=%lu\n", ph.name, (unsigned long)ph.ms);

    uint32_t frames = 0, bands = 0;
    uint64_t sumBusy = 0, sumFlush = 0;
    uint32_t secStart = millis();
    uint32_t secFrames = 0, secBands = 0;
    uint64_t secBusy = 0, secFlush = 0;

    while ((int32_t)(millis() - tEnd) < 0) {
      const uint32_t fStartMs = millis();
      const uint64_t fStartUs = (uint64_t)esp_timer_get_time();
      if (ph.mode != MODE_IDLE) {
        moveSprite(ph.mode == MODE_BAR);
      }
      if (dirty) {
        if (!flushDirty()) halt("BAND_FLUSH_FAIL");
        const uint64_t busy = (uint64_t)esp_timer_get_time() - fStartUs;
        frames++;
        bands += statBands;
        sumBusy += busy;
        sumFlush += statFlushUs;
        secFrames++;
        secBands += statBands;
        secBusy += busy;
        secFlush += statFlushUs;
      }
      if (ph.mode != MODE_IDLE) {
        const uint32_t el = millis() - fStartMs;
        if (el < 16) delay(16 - el);
      } else {
        delay(10);
      }

      const uint32_t now = millis();
      if (now - secStart >= 1000) {
        const uint32_t span = now - secStart;
        if (secFrames == 0) {
          Serial.printf("IDLE mhz=%.2f frames=0 bands=0\n", curKhz / 1000.0);
        } else {
          Serial.printf("FRAME phase=%s mhz=%.2f frames=%lu bands=%lu "
                        "busy_ms=%.2f band_ms=%.2f fps=%.1f\n",
                        ph.name, curKhz / 1000.0,
                        (unsigned long)secFrames, (unsigned long)secBands,
                        (double)secBusy / 1000.0 / secFrames,
                        (double)secFlush / 1000.0 / (secBands ? secBands : 1),
                        (double)secFrames * 1000.0 / span);
        }
        secStart = now;
        secFrames = 0; secBands = 0; secBusy = 0; secFlush = 0;
      }
    }

    const uint32_t elapsed = millis() - tStart;
    Serial.printf("PHASE_END %s frames=%lu bands=%lu avg_busy_ms=%.2f "
                  "avg_band_ms=%.2f fps=%.1f elapsed_ms=%lu\n",
                  ph.name, (unsigned long)frames, (unsigned long)bands,
                  (double)sumBusy / 1000.0 / (frames ? frames : 1),
                  (double)sumFlush / 1000.0 / (bands ? bands : 1),
                  (double)frames * 1000.0 / (elapsed ? elapsed : 1),
                  (unsigned long)elapsed);
  }
}

// ---------------------------------------------------------------- setup

void setup() {
  Serial.begin(115200);
  delay(300);

  Serial.println();
  Serial.println("STAGE7B_BOOT");
  Serial.printf("CHIP %s rev=%d cores=%d\n", ESP.getChipModel(),
                ESP.getChipRevision(), ESP.getChipCores());
  Serial.printf("HEAP free=%u largest_dma=%u\n", (unsigned)ESP.getFreeHeap(),
                (unsigned)heap_caps_get_largest_free_block(
                    MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));

  pinMode(TFT_DC, OUTPUT);
  pinMode(TFT_RST, OUTPUT);
  digitalWrite(TFT_DC, HIGH);
  digitalWrite(TFT_RST, HIGH);

  spi_bus_config_t bus;
  memset(&bus, 0, sizeof(bus));
  bus.mosi_io_num = TFT_MOSI;
  bus.miso_io_num = -1;
  bus.sclk_io_num = TFT_SCK;
  bus.quadwp_io_num = -1;
  bus.quadhd_io_num = -1;
  bus.data4_io_num = -1;
  bus.data5_io_num = -1;
  bus.data6_io_num = -1;
  bus.data7_io_num = -1;
  bus.max_transfer_sz = (int)sizeof(bandBuf);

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
  if (txMaxBytes > 32640) txMaxBytes = 32640;
  Serial.printf("SPI_BUS_OK host=SPI2 dma=auto band_bytes=%u "
                "tx_max_bytes=%u\n", (unsigned)sizeof(bandBuf),
                (unsigned)txMaxBytes);

  if (!addDevice(8000000u)) halt("BOOT_ADD_FAIL");
  if (!panelInit()) halt("PANEL_INIT_FAIL");
  Serial.println("PANEL_INIT done mhz=8");

  if (!addDevice(40000000u)) halt("RUN_ADD_FAIL");
  Serial.printf("RUN_CLOCK actual_mhz=%.2f\n", curKhz / 1000.0);

  phaseName = "SMALL";
  dirty = ALL_BANDS;
  const uint64_t t1 = (uint64_t)esp_timer_get_time();
  if (!flushDirty()) halt("INIT_FLUSH_FAIL");
  Serial.printf("INIT_FLUSH bands=%lu flush_ms=%.2f\n",
                (unsigned long)statBands, statFlushUs / 1000.0);
  (void)t1;

  runPhases();
  Serial.println("STAGE7B_DONE");
  while (true) delay(1000);
}

void loop() {}
