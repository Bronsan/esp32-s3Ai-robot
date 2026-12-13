/*
 * LOKUMI / Stage 4c: camera HTTP preview (LAN only)
 *
 * Board : ESP32-S3-N16R8, 40-pin ESP32-S3-CAM (Freenove FNK0085 compatible)
 * Camera: OV5640, 24-pin DVP FPC, CAMERA_MODEL_ESP32S3_EYE mapping
 *
 * What it does:
 *   - Connects to the 2.4 GHz Wi-Fi in wifi_secrets.h (local copy, gitignored).
 *   - Initializes the camera at VGA (640x480) JPEG.
 *   - Serves a small page at / that refreshes /capture every ~700 ms.
 *   - Serves /status as JSON for debugging.
 *   - No cloud, no external requests, no motors/TFT.
 *
 * Open the printed URL on a phone/PC on the same LAN.
 * If the image is blurry, aim at a target 30-50 cm away and gently turn the
 * lens (do not force it).
 *
 * SAFETY: the camera FPC must only be inserted/reinserted with the board off.
 */

#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include "esp_camera.h"
#include "wifi_secrets.h"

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

static WebServer server(80);
static bool serverStarted = false;
static uint32_t frameCount = 0;
static uint32_t lastStatusMs = 0;

static const char INDEX_HTML[] PROGMEM = R"rawliteral(
<!doctype html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>LOKUMI Camera</title>
<style>
  :root { color-scheme: dark; }
  body { margin: 0; padding: 16px; background: #101114; color: #e8e8ea;
         font-family: system-ui, -apple-system, "Segoe UI", sans-serif; text-align: center; }
  h1 { font-size: 18px; font-weight: 600; margin: 0 0 12px; }
  img { width: 100%; max-width: 640px; height: auto; border-radius: 8px;
        background: #000; border: 1px solid #2a2c33; }
  #status { margin-top: 10px; font-size: 13px; color: #9aa0aa; white-space: pre-wrap; }
  .hint { margin-top: 8px; font-size: 12px; color: #6f7480; }
</style>
</head>
<body>
<h1>LOKUMI Camera</h1>
<img id="snap" src="/capture" alt="camera">
<div id="status">loading...</div>
<div class="hint">每 700 ms 刷新；若画面模糊，对准 30–50 cm 的目标并轻调镜头。</div>
<script>
const img = document.getElementById('snap');
const st = document.getElementById('status');
let busy = false;
async function tick() {
  if (busy) return;
  busy = true;
  try {
    const r = await fetch('/status', { cache: 'no-store' });
    st.textContent = await r.text();
  } catch (e) {
    st.textContent = 'status: ' + e;
  }
  const next = new Image();
  next.onload = () => { img.src = next.src; busy = false; };
  next.onerror = () => { setTimeout(() => { busy = false; }, 1000); };
  next.src = '/capture?t=' + Date.now();
}
setInterval(tick, 700);
tick();
</script>
</body>
</html>
)rawliteral";

static void handleRoot() {
  server.send_P(200, "text/html; charset=utf-8", INDEX_HTML);
}

static void handleCapture() {
  camera_fb_t *fb = esp_camera_fb_get();
  if (fb == nullptr) {
    server.send(503, "text/plain; charset=utf-8", "CAMERA_FB_FAIL");
    return;
  }
  frameCount++;
  server.sendHeader("Cache-Control", "no-store, no-cache, must-revalidate, max-age=0");
  server.sendHeader("Pragma", "no-cache");
  server.send_P(200, "image/jpeg", reinterpret_cast<const char *>(fb->buf), fb->len);
  esp_camera_fb_return(fb);
}

static void handleStatus() {
  sensor_t *s = esp_camera_sensor_get();
  char buf[320];
  snprintf(buf, sizeof(buf),
           "{\"ip\":\"%s\",\"rssi\":%d,\"pid\":\"0x%04X\",\"frames\":%lu,"
           "\"free_heap\":%lu,\"free_psram\":%lu,\"uptime_ms\":%lu}",
           WiFi.localIP().toString().c_str(),
           (int)WiFi.RSSI(),
           s ? (unsigned)s->id.PID : 0u,
           (unsigned long)frameCount,
           (unsigned long)ESP.getFreeHeap(),
           (unsigned long)ESP.getFreePsram(),
           (unsigned long)millis());
  server.send(200, "application/json; charset=utf-8", buf);
}

static void handleNotFound() {
  server.send(404, "text/plain; charset=utf-8", "NOT_FOUND");
}

static void startServer() {
  server.on("/", HTTP_GET, handleRoot);
  server.on("/capture", HTTP_GET, handleCapture);
  server.on("/status", HTTP_GET, handleStatus);
  server.onNotFound(handleNotFound);
  server.begin();
  serverStarted = true;
  Serial.println("HTTP_SERVER_STARTED");
  Serial.printf("CAMERA_STREAM_READY url=http://%s/\n",
                WiFi.localIP().toString().c_str());
}

static bool connectWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.setHostname("lokumi-cam");
  Serial.println("WIFI_CONNECT_BEGIN");
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  const uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 30000) {
    delay(500);
    Serial.print('.');
  }
  Serial.println();
  if (WiFi.status() != WL_CONNECTED) {
    Serial.printf("WIFI_CONNECT_FAILED status=%d\n", (int)WiFi.status());
    return false;
  }
  Serial.printf("WIFI_OK ip=%s rssi=%d\n",
                WiFi.localIP().toString().c_str(), (int)WiFi.RSSI());
  return true;
}

void setup() {
  Serial.begin(115200);
  delay(1500);
  Serial.println();
  Serial.println("==============================================");
  Serial.println(" LOKUMI ROBOT / STAGE 4c / CAMERA PREVIEW");
  Serial.println("==============================================");
  Serial.printf("PSRAM=%s free=%lu\n",
                psramFound() ? "YES" : "NO",
                (unsigned long)ESP.getFreePsram());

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
  config.frame_size = FRAMESIZE_VGA;
  config.jpeg_quality = 10;
  config.fb_count = 2;
  config.fb_location = CAMERA_FB_IN_PSRAM;
  config.grab_mode = CAMERA_GRAB_LATEST;
  config.jpeg_buffer_size = 0;

  Serial.println("CAMERA_INIT_BEGIN");
  esp_err_t err = esp_camera_init(&config);
  if (err != ESP_OK) {
    Serial.printf("CAMERA_INIT_FAIL err=0x%X\n", (unsigned)err);
    Serial.println("CHECK_FPC_ORIENTATION_AND_PINOUT");
    return;
  }
  sensor_t *s = esp_camera_sensor_get();
  if (s != nullptr) {
    Serial.printf("SENSOR_PID=0x%04X VER=%d\n", s->id.PID, s->id.VER);
  } else {
    Serial.println("CAMERA_SENSOR_NULL");
  }
  Serial.println("CAMERA_INIT_OK");

  if (!connectWiFi()) {
    return;
  }
  startServer();
}

void loop() {
  if (WiFi.status() == WL_CONNECTED) {
    if (!serverStarted) {
      startServer();
    }
    server.handleClient();
  }

  const uint32_t now = millis();
  if (now - lastStatusMs >= 5000) {
    lastStatusMs = now;
    Serial.printf("[cam] conn=%d ip=%s rssi=%d frames=%lu heap=%lu psram=%lu\n",
                  (int)WiFi.status(),
                  WiFi.localIP().toString().c_str(),
                  (int)WiFi.RSSI(),
                  (unsigned long)frameCount,
                  (unsigned long)ESP.getFreeHeap(),
                  (unsigned long)ESP.getFreePsram());
  }

  delay(2);
}
