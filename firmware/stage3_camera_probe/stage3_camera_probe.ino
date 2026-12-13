/*
 * LOKUMI / Stage 3 camera probe
 *
 * Board : ESP32-S3-N16R8, 40-pin ESP32-S3-CAM
 *         (Freenove FNK0085 compatible, per board comparison)
 * Camera: 24-pin DVP FPC, candidate OV5640
 * Pin map: CAMERA_MODEL_ESP32S3_EYE
 *
 * This sketch ONLY initializes the camera, reads the sensor ID and grabs one
 * frame. It does not use Wi-Fi, motors, TFT or any other peripheral.
 *
 * SAFETY: run only after the FPC has been inserted with the board powered off.
 * If the camera or connector gets hot, unplug USB immediately.
 */

#include <Arduino.h>
#include "esp_camera.h"

#define PWDN_GPIO_NUM  -1
#define RESET_GPIO_NUM -1
#define XCLK_GPIO_NUM  15
#define SIOD_GPIO_NUM  4
#define SIOC_GPIO_NUM  5

#define Y2_GPIO_NUM 11
#define Y3_GPIO_NUM 9
#define Y4_GPIO_NUM 8
#define Y5_GPIO_NUM 10
#define Y6_GPIO_NUM 12
#define Y7_GPIO_NUM 18
#define Y8_GPIO_NUM 17
#define Y9_GPIO_NUM 16

#define VSYNC_GPIO_NUM 6
#define HREF_GPIO_NUM  7
#define PCLK_GPIO_NUM  13

static const char *sensorName(uint16_t pid) {
  switch (pid) {
    case OV2640_PID: return "OV2640";
    case OV3660_PID: return "OV3660";
    case OV5640_PID: return "OV5640";
    default: return "UNKNOWN";
  }
}

static const char B64[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void printBase64(const uint8_t *data, size_t len) {
  char line[80];
  size_t col = 0;
  size_t i = 0;
  while (i + 2 < len) {
    uint32_t v = ((uint32_t)data[i] << 16) |
                 ((uint32_t)data[i + 1] << 8) |
                 (uint32_t)data[i + 2];
    line[col++] = B64[(v >> 18) & 0x3F];
    line[col++] = B64[(v >> 12) & 0x3F];
    line[col++] = B64[(v >> 6) & 0x3F];
    line[col++] = B64[v & 0x3F];
    i += 3;
    if (col >= 76) {
      line[col] = '\0';
      Serial.println(line);
      col = 0;
    }
  }
  if (i < len) {
    uint32_t v = (uint32_t)data[i] << 16;
    if (i + 1 < len) {
      v |= (uint32_t)data[i + 1] << 8;
    }
    line[col++] = B64[(v >> 18) & 0x3F];
    line[col++] = B64[(v >> 12) & 0x3F];
    line[col++] = (i + 1 < len) ? B64[(v >> 6) & 0x3F] : '=';
    line[col++] = '=';
    line[col] = '\0';
    Serial.println(line);
  }
}

void setup() {
  Serial.begin(115200);
  delay(1500);
  Serial.setDebugOutput(true);
  Serial.println();
  Serial.println("==============================================");
  Serial.println(" LOKUMI ROBOT / STAGE 3 / CAMERA PROBE");
  Serial.println("==============================================");
  Serial.printf("Board      : ESP32-S3, PSRAM=%s, free=%u\n",
                psramFound() ? "YES" : "NO",
                (unsigned)ESP.getFreePsram());

  camera_config_t config;
  memset(&config, 0, sizeof(config));
  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer = LEDC_TIMER_0;
  config.pin_d0 = Y2_GPIO_NUM;
  config.pin_d1 = Y3_GPIO_NUM;
  config.pin_d2 = Y4_GPIO_NUM;
  config.pin_d3 = Y5_GPIO_NUM;
  config.pin_d4 = Y6_GPIO_NUM;
  config.pin_d5 = Y7_GPIO_NUM;
  config.pin_d6 = Y8_GPIO_NUM;
  config.pin_d7 = Y9_GPIO_NUM;
  config.pin_xclk = XCLK_GPIO_NUM;
  config.pin_pclk = PCLK_GPIO_NUM;
  config.pin_vsync = VSYNC_GPIO_NUM;
  config.pin_href = HREF_GPIO_NUM;
  config.pin_sccb_sda = SIOD_GPIO_NUM;
  config.pin_sccb_scl = SIOC_GPIO_NUM;
  config.pin_pwdn = PWDN_GPIO_NUM;
  config.pin_reset = RESET_GPIO_NUM;
  config.xclk_freq_hz = 20000000;
  config.pixel_format = PIXFORMAT_JPEG;
  config.frame_size = FRAMESIZE_QVGA;
  config.jpeg_quality = 12;
  config.fb_count = 1;
  config.fb_location = CAMERA_FB_IN_PSRAM;
  config.grab_mode = CAMERA_GRAB_WHEN_EMPTY;
  config.jpeg_buffer_size = 0;

  Serial.println("CAMERA_INIT_BEGIN");
  esp_err_t err = esp_camera_init(&config);
  if (err != ESP_OK) {
    Serial.printf("CAMERA_INIT_FAIL err=0x%X\n", (unsigned)err);
    Serial.println("CHECK_FPC_ORIENTATION_AND_PINOUT");
    return;
  }
  Serial.println("CAMERA_INIT_OK");

  sensor_t *s = esp_camera_sensor_get();
  if (s == nullptr) {
    Serial.println("CAMERA_SENSOR_NULL");
    return;
  }
  Serial.printf("SENSOR_PID=0x%04X (%s) VER=%d MIDH=0x%02X MIDL=0x%02X\n",
                s->id.PID, sensorName(s->id.PID), s->id.VER,
                s->id.MIDH, s->id.MIDL);

  camera_fb_t *fb = esp_camera_fb_get();
  if (fb == nullptr) {
    Serial.println("FRAME_FAIL");
    return;
  }
  Serial.printf("FRAME_OK len=%u width=%u height=%u format=%d\n",
                (unsigned)fb->len, (unsigned)fb->width,
                (unsigned)fb->height, (int)fb->format);
  if (fb->len >= 2) {
    Serial.printf("FRAME_HEAD %02X %02X\n", fb->buf[0], fb->buf[1]);
  }
  Serial.println("JPEG_BEGIN");
  printBase64(fb->buf, fb->len);
  Serial.println("JPEG_END");
  esp_camera_fb_return(fb);
  Serial.println("CAMERA_TEST_DONE");
}

void loop() {
  static uint32_t last = 0;
  if (millis() - last >= 3000) {
    last = millis();
    Serial.printf("[camera] alive uptime=%lu ms freeHeap=%lu\n",
                  (unsigned long)millis(), (unsigned long)ESP.getFreeHeap());
  }
  delay(50);
}
