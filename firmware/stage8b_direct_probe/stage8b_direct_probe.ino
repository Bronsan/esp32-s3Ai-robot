/*
 * LOKUMI / Stage 8B - direct-to-SiliconFlow bring-up probe
 *
 * Product decision (2026-11-27): the robot is independent.  It talks to
 * api.siliconflow.cn itself; the local FastAPI server is test/optional.
 * The API key lives only in the git-ignored voice_secrets.h on the device.
 * This sketch never prints, screens or logs the key or the Wi-Fi password.
 *
 * Bring-up order:
 *   1. reuse the Wi-Fi credentials already saved in NVS "lokumi"
 *   2. SNTP time sync (TLS needs a valid clock)
 *   3. NetworkClientSecure + built-in Mozilla CA bundle, no setInsecure()
 *   4. GET /v1/models, log only the HTTP status (401 = reachable, no key;
 *      200 = key accepted)
 *   5. serial commands for the real chain:
 *        net             GET /v1/models
 *        asr             capture (5 s wake window, 3 s silence end) -> ASR
 *        llm <text>      LLM only (ASCII input)
 *        tts             TTS the fixed Chinese phrase, stream and measure
 *        round           capture -> ASR -> LLM -> TTS
 *        heap / reboot / help
 *
 * Audio capture is the 7K state machine, no UI: 5 s for the first sound
 * above -45 dBFS, then keep recording until 3 s below -50 dBFS, hard cap
 * 30 s.  WAV is 16 kHz / mono / s16le in PSRAM (~960 KB worst case).
 * ASR is multipart to SenseVoiceSmall.  TTS is chunked raw PCM decoded with
 * HTTPClient::writeToStream(), never the bare socket.  PCM is buffered in
 * PSRAM, measured, then clocked out on I2S TX to the MAX98357A; TTSPLAY ok=1
 * is printed only after the buffer has actually been written to the amp.
 *
 * Hardware: INMP441 BCLK 48 / WS 0 / DIN 3, 16 kHz, left slot.
 * MAX98357A BCLK 19 / LRC 20 / DIN 45, 16 kHz, mono PCM duplicated to L/R.
 * The shared WS2812 on GPIO48 is latched dark after capture.  No camera,
 * no display, USB power only.
 *
 * The key header is optional at compile time: an absent or empty header
 * still builds, logs KEY present=0, and the TLS/401 path can be verified.
 */

#include <Arduino.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <Preferences.h>
#include <WiFi.h>
#include <NetworkClient.h>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <ESP_I2S.h>
#include <esp_heap_caps.h>
#include <esp_sntp.h>
#include <esp_timer.h>

#include "probe_types.h"

#if __has_include("voice_secrets.h")
#include "voice_secrets.h"
#endif
#ifndef SILICONFLOW_API_KEY
#define SILICONFLOW_API_KEY ""
#endif

// ---------------------------------------------------------------- constants

static const char *API_BASE = "https://api.siliconflow.cn";
static const char *ASR_MODEL = "FunAudioLLM/SenseVoiceSmall";
static const char *LLM_MODEL = "deepseek-ai/DeepSeek-V3.2";
static const char *TTS_MODEL = "FunAudioLLM/CosyVoice2-0.5B";
static const char *TTS_VOICE = "FunAudioLLM/CosyVoice2-0.5B:claire";
static const char *SYSTEM_PROMPT =
    "你是桌面机器人 Lokumi，用简短、自然的中文口语回答，最多120字。"
    "不要输出GPIO、命令、代码或任何硬件操作指令，不要假装已经操作了硬件。";

static const int8_t MIC_BCLK = 48;
static const int8_t MIC_WS = 0;
static const int8_t MIC_DIN = 3;
static const int8_t MIC_LED = 48;
static const int8_t AMP_BCLK = 19;
static const int8_t AMP_LRC = 20;
static const int8_t AMP_DIN = 45;
static const uint32_t MIC_RATE = 16000;
static const uint32_t MIC_CHUNK = 512;             // 32 ms of frames
static const uint32_t MIC_WINDOW = MIC_RATE / 10;  // 100 ms

static const uint32_t WAKE_MS = 5000;
static const uint32_t SILENCE_MS = 3000;
static const uint32_t CAP_MS = 30000;
static const float ONSET_DBFS = -45.0f;
static const float SILENCE_DBFS = -50.0f;

static const size_t WAV_MAX = 44 + (size_t)MIC_RATE * 2 * 30;  // 960,044 B
static const size_t REQ_MAX = WAV_MAX + 512;
static const uint16_t CONNECT_TIMEOUT_MS = 8000;
static const uint16_t ASR_TIMEOUT_MS = 15000;
static const uint16_t LLM_TIMEOUT_MS = 15000;
static const uint16_t TTS_TIMEOUT_MS = 8000;
static const uint32_t TTS_TOTAL_MS = 35000;
static const size_t TTS_MIN_BYTES = (size_t)MIC_RATE * 2 / 10;  // 100 ms
static const size_t TTS_BUF_MAX = 4 * 1024 * 1024;  // ~131 s of 16 kHz s16

// ---------------------------------------------------------------- state

static I2SClass micI2S;
static I2SClass ampI2S;
static int16_t micBuf[MIC_CHUNK * 2];
static uint8_t *wavBuf = nullptr;
static uint8_t *reqBuf = nullptr;
static uint8_t *ttsBuf = nullptr;
static bool wifiUp = false;
static bool timeOk = false;

static String histUser[3];
static String histAsst[3];
static int histCount = 0;

// Serial provisioning: `prov` then one SSID line and one password line.
// Values are deliberately never logged; the PC-side script reads them from a
// hidden local prompt and sends them over USB serial only.
static int provStep = 0;
static String provSsid;
static String provPass;

// ---------------------------------------------------------------- mini JSON

static void appendUtf8(String &out, uint32_t cp) {
  if (cp <= 0x7F) {
    out += (char)cp;
  } else if (cp <= 0x7FF) {
    out += (char)(0xC0 | (cp >> 6));
    out += (char)(0x80 | (cp & 0x3F));
  } else if (cp <= 0xFFFF) {
    out += (char)(0xE0 | (cp >> 12));
    out += (char)(0x80 | ((cp >> 6) & 0x3F));
    out += (char)(0x80 | (cp & 0x3F));
  } else {
    out += (char)(0xF0 | (cp >> 18));
    out += (char)(0x80 | ((cp >> 12) & 0x3F));
    out += (char)(0x80 | ((cp >> 6) & 0x3F));
    out += (char)(0x80 | (cp & 0x3F));
  }
}

static bool hex4(const String &s, int &pos, uint32_t &v) {
  if (pos + 4 > (int)s.length()) return false;
  v = 0;
  for (int i = 0; i < 4; i++) {
    const char h = s[pos++];
    v <<= 4;
    if (h >= '0' && h <= '9') v |= (uint32_t)(h - '0');
    else if (h >= 'a' && h <= 'f') v |= (uint32_t)(h - 'a' + 10);
    else if (h >= 'A' && h <= 'F') v |= (uint32_t)(h - 'A' + 10);
    else return false;
  }
  return true;
}

// Decode the JSON string that follows "key":.  The API returns UTF-8 plus
// optional \uXXXX escapes; both are handled, including surrogate pairs.
static bool jsonString(const String &src, const char *key, String &out) {
  const String pat = String("\"") + key + "\":";
  int pos = src.indexOf(pat);
  if (pos < 0) return false;
  pos += pat.length();
  while (pos < (int)src.length() &&
         (src[pos] == ' ' || src[pos] == '\t' || src[pos] == '\r' ||
          src[pos] == '\n')) {
    pos++;
  }
  if (pos >= (int)src.length() || src[pos] != '"') return false;
  pos++;
  out = "";
  out.reserve(256);
  while (pos < (int)src.length()) {
    const char c = src[pos++];
    if (c == '"') return true;
    if (c != '\\') {
      out += c;
      continue;
    }
    if (pos >= (int)src.length()) return false;
    const char e = src[pos++];
    switch (e) {
      case '"': out += '"'; break;
      case '\\': out += '\\'; break;
      case '/': out += '/'; break;
      case 'b': out += '\b'; break;
      case 'f': out += '\f'; break;
      case 'n': out += '\n'; break;
      case 'r': out += '\r'; break;
      case 't': out += '\t'; break;
      case 'u': {
        uint32_t cp = 0;
        if (!hex4(src, pos, cp)) return false;
        if (cp >= 0xD800 && cp <= 0xDBFF && pos + 6 <= (int)src.length() &&
            src[pos] == '\\' && src[pos + 1] == 'u') {
          pos += 2;
          uint32_t lo = 0;
          if (!hex4(src, pos, lo)) return false;
          cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
        }
        appendUtf8(out, cp);
        break;
      }
      default: out += e; break;
    }
  }
  return false;
}

static String jsonEscape(const String &s) {
  String o;
  o.reserve(s.length() + 16);
  for (int i = 0; i < (int)s.length(); i++) {
    const uint8_t c = (uint8_t)s[i];
    switch (c) {
      case '"': o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\b': o += "\\b"; break;
      case '\f': o += "\\f"; break;
      case '\n': o += "\\n"; break;
      case '\r': o += "\\r"; break;
      case '\t': o += "\\t"; break;
      default:
        if (c < 0x20) {
          char b[7];
          snprintf(b, sizeof b, "\\u%04x", c);
          o += b;
        } else {
          o += (char)c;
        }
    }
  }
  return o;
}

static String oneLine(const String &s, int maxLen) {
  String o = s;
  o.replace("\r", " ");
  o.replace("\n", " ");
  if ((int)o.length() > maxLen) o = o.substring(0, maxLen) + "...";
  return o;
}

// ---------------------------------------------------------------- key / log

static bool keyReady() {
  const char *k = SILICONFLOW_API_KEY;
  return k && k[0] && strcmp(k, "<paste-key-here>") != 0;
}

// Never pass the key itself; only its presence and length bucket.
static void logKeyState() {
  if (!keyReady()) {
    Serial.println("KEY present=0 note=expect_401");
    return;
  }
  const unsigned n = (unsigned)strlen(SILICONFLOW_API_KEY);
  Serial.printf("KEY present=1 len_bucket=%s\n",
                n < 40 ? "short" : (n < 80 ? "normal" : "long"));
}

// ---------------------------------------------------------------- Wi-Fi / time

static bool wifiConnectSaved() {
  Preferences prefs;
  if (!prefs.begin("lokumi", true)) {
    Serial.println("WIFI nvs=0");
    return false;
  }
  const String ssid = prefs.getString("ssid", "");
  String pass = prefs.getString("pass", "");
  prefs.end();
  if (!ssid.length()) {
    Serial.println("WIFI saved=0");
    return false;
  }

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
  WiFi.begin(ssid.c_str(), pass.c_str());
  pass = "";
  const uint32_t t0 = millis();
  while (millis() - t0 < 20000) {
    if (WiFi.status() == WL_CONNECTED) {
      wifiUp = true;
      Serial.printf("WIFI ok=1 ip=%s rssi=%d ms=%lu\n",
                    WiFi.localIP().toString().c_str(), WiFi.RSSI(),
                    (unsigned long)(millis() - t0));
      return true;
    }
    delay(250);
  }
  wifiUp = false;
  Serial.printf("WIFI ok=0 status=%d ms=%lu\n", (int)WiFi.status(),
                (unsigned long)(millis() - t0));
  return false;
}

static bool timeSync() {
  // TLS certificate validity needs a real clock.  Aliyun first for the
  // device's network, then the global pool as fallback.
  IPAddress ntpIp;
  const int dns = WiFi.hostByName("ntp.aliyun.com", ntpIp);
  Serial.printf("TIME dns=%d ip=%s\n", dns, ntpIp.toString().c_str());
  configTime(0, 0, "ntp.aliyun.com", "cn.pool.ntp.org", "pool.ntp.org");
  const uint32_t t0 = millis();
  int lastSlot = -1;
  while (millis() - t0 < 30000) {
    const time_t now = time(nullptr);
    if (now > 1700000000) {
      timeOk = true;
      Serial.printf("TIME ok=1 epoch=%lu ms=%lu\n", (unsigned long)now,
                    (unsigned long)(millis() - t0));
      return true;
    }
    const int slot = (int)((millis() - t0) / 5000);
    if (slot != lastSlot) {
      lastSlot = slot;
      Serial.printf("TIME wait=%d sntp=%d now=%ld wifi=%d\n", slot * 5,
                    (int)sntp_get_sync_status(), (long)now,
                    (int)WiFi.status());
    }
    delay(250);
  }
  timeOk = false;
  Serial.println("TIME ok=0");
  return false;
}

// Save new credentials only after a successful association, so a typo does
// not destroy the working network.  Never print SSID or password.
static bool wifiProvision(const String &ssid, const String &pass) {
  if (!ssid.length()) {
    Serial.println("PROV ok=0 reason=ssid_empty");
    return false;
  }
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
  WiFi.disconnect(false, false);
  delay(200);
  WiFi.begin(ssid.c_str(), pass.c_str());
  const uint32_t t0 = millis();
  while (millis() - t0 < 20000) {
    if (WiFi.status() == WL_CONNECTED) {
      Preferences prefs;
      if (prefs.begin("lokumi", false)) {
        prefs.putString("ssid", ssid);
        prefs.putString("pass", pass);
        prefs.end();
      }
      wifiUp = true;
      Serial.printf("PROV ok=1 ip=%s rssi=%d ms=%lu saved=1\n",
                    WiFi.localIP().toString().c_str(), WiFi.RSSI(),
                    (unsigned long)(millis() - t0));
      return true;
    }
    delay(250);
  }
  wifiUp = false;
  Serial.printf("PROV ok=0 status=%d ms=%lu saved=0\n", (int)WiFi.status(),
                (unsigned long)(millis() - t0));
  return false;
}

static bool ensureNetwork() {
  if (WiFi.status() != WL_CONNECTED) {
    wifiUp = false;
    if (!wifiConnectSaved()) return false;
  } else {
    wifiUp = true;
  }
  if (!timeOk && !timeSync()) return false;
  Serial.printf("NET wifi=%d time=%d ip=%s\n", (int)WiFi.status(),
                timeOk ? 1 : 0, WiFi.localIP().toString().c_str());
  return true;
}

static void diagTcp(const char *host, uint16_t port) {
  NetworkClient tcp;
  tcp.setTimeout(6000);
  const uint32_t t0 = millis();
  const int ok = tcp.connect(host, port);
  Serial.printf("DIAG tcp %s:%u=%d ms=%lu\n", host, (unsigned)port, ok,
                (unsigned long)(millis() - t0));
  if (ok && port == 80) {
    tcp.print(String("GET /v1/models HTTP/1.0\r\nHost: ") + host +
              "\r\nConnection: close\r\n\r\n");
    const uint32_t t1 = millis();
    while (!tcp.available() && millis() - t1 < 5000) delay(10);
    if (tcp.available()) {
      String line = tcp.readStringUntil('\n');
      line.trim();
      Serial.printf("DIAG http80 first=%s\n", oneLine(line, 80).c_str());
    }
  }
  tcp.stop();
}

static void netDiag() {
  Serial.printf("DIAG wifi=%d ip=%s rssi=%d\n", (int)WiFi.status(),
                WiFi.localIP().toString().c_str(), WiFi.RSSI());
  IPAddress api;
  const int dns = WiFi.hostByName("api.siliconflow.cn", api);
  Serial.printf("DIAG dns_api=%d ip=%s\n", dns, api.toString().c_str());
  diagTcp("api.siliconflow.cn", 443);
  diagTcp("www.baidu.com", 443);
  diagTcp("1.1.1.1", 443);
  diagTcp("api.siliconflow.cn", 80);
}

// ---------------------------------------------------------------- HTTP

static void prepare(HTTPClient &http, NetworkClientSecure &client,
                    const String &url, uint16_t timeoutMs) {
  client.setTimeout(timeoutMs);
  client.useBuiltinCACertBundle();  // never setInsecure()
  http.setTimeout(timeoutMs);
  http.begin(client, url);
  http.addHeader("Authorization", String("Bearer ") + SILICONFLOW_API_KEY);
}

static const char *classifyHttp(int code, NetworkClientSecure &client,
                                char *err, size_t errLen) {
  err[0] = 0;
  if (code == 401 || code == 403) return "E_AUTH";
  if (code > 0) return "E_HTTP";
  if (client.lastError(err, errLen) > 0 && err[0]) {
    if (strstr(err, "cert") || strstr(err, "x509") || strstr(err, "X509") ||
        strstr(err, "handshake") || strstr(err, "SSL") || strstr(err, "TLS")) {
      return "E_TLS";
    }
  }
  return "E_NET";
}

static int getModels(int &bodyLen, char *err, size_t errLen, uint32_t &ms) {
  HTTPClient http;
  NetworkClientSecure client;
  prepare(http, client, String(API_BASE) + "/v1/models", CONNECT_TIMEOUT_MS);
  const uint32_t t0 = millis();
  const int code = http.GET();
  ms = millis() - t0;
  bodyLen = 0;
  if (code > 0) {
    const String body = http.getString();
    bodyLen = (int)body.length();
    err[0] = 0;
  } else {
    classifyHttp(code, client, err, errLen);
  }
  http.end();
  return code;
}

static int postJson(const String &url, const String &payload, uint16_t timeoutMs,
                    String &resp, char *err, size_t errLen, uint32_t &ms) {
  HTTPClient http;
  NetworkClientSecure client;
  prepare(http, client, url, timeoutMs);
  http.addHeader("Content-Type", "application/json");
  const uint32_t t0 = millis();
  const int code = http.POST((uint8_t *)payload.c_str(), payload.length());
  ms = millis() - t0;
  resp = "";
  if (code > 0) {
    resp = http.getString();
    err[0] = 0;
  } else {
    classifyHttp(code, client, err, errLen);
  }
  http.end();
  return code;
}

// One retry only before any first byte: transport error, 5xx, or 429.
static int postJsonRetry(const String &url, const String &payload,
                         uint16_t timeoutMs, String &resp, char *err,
                         size_t errLen, uint32_t &ms) {
  int code = postJson(url, payload, timeoutMs, resp, err, errLen, ms);
  if (code < 0 || code >= 500 || code == 429) {
    Serial.printf("RETRY code=%d err=%s\n", code, err);
    delay(400);
    code = postJson(url, payload, timeoutMs, resp, err, errLen, ms);
  }
  return code;
}

// ---------------------------------------------------------------- WAV / capture

static void putLe16(uint8_t *p, uint16_t v) {
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
}

static void putLe32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
  p[2] = (uint8_t)(v >> 16);
  p[3] = (uint8_t)(v >> 24);
}

static void wavHeader(uint8_t *p, uint32_t dataBytes) {
  memcpy(p, "RIFF", 4);
  putLe32(p + 4, 36 + dataBytes);
  memcpy(p + 8, "WAVEfmt ", 8);
  putLe32(p + 16, 16);
  putLe16(p + 20, 1);       // PCM
  putLe16(p + 22, 1);       // mono
  putLe32(p + 24, MIC_RATE);
  putLe32(p + 28, MIC_RATE * 2);
  putLe16(p + 32, 2);
  putLe16(p + 34, 16);
  memcpy(p + 36, "data", 4);
  putLe32(p + 40, dataBytes);
}

static CaptureResult captureWav() {
  CaptureResult r = {};
  if (!wavBuf) {
    Serial.println("CAPTURE ok=0 reason=no_psram");
    return r;
  }

  micI2S.setPins(MIC_BCLK, MIC_WS, -1, MIC_DIN);
  if (!micI2S.begin(I2S_MODE_STD, MIC_RATE, I2S_DATA_BIT_WIDTH_16BIT,
                    I2S_SLOT_MODE_STEREO)) {
    Serial.printf("CAPTURE ok=0 reason=i2s err=%d\n", micI2S.lastError());
    return r;
  }
  // Do not touch the shared WS2812 while I2S owns GPIO48; 7K only latches it
  // dark after micI2S.end().  A RGB write here would steal the BCLK pin.

  // INMP441 settles for ~200 ms after the clock starts.  Bound the skip so a
  // dead mic cannot spin here forever.
  uint32_t skip = MIC_RATE / 5;
  const uint32_t skipStart = millis();
  while (skip > 0 && millis() - skipStart < 3000) {
    const uint32_t n = skip > MIC_CHUNK ? MIC_CHUNK : skip;
    const size_t got = micI2S.readBytes((char *)micBuf, (size_t)n * 4);
    if (got < 4) {
      vTaskDelay(pdMS_TO_TICKS(1));
      continue;
    }
    skip -= (uint32_t)(got / 4);
  }
  if (skip > 0) {
    Serial.println("CAPTURE ok=0 reason=mic_no_data");
    micI2S.end();
    rgbLedWrite(MIC_LED, 0, 0, 0);
    return r;
  }

  const uint32_t t0 = millis();
  size_t dataBytes = 0;
  bool speech = false;
  uint32_t onsetMs = 0;
  uint32_t lastSoundMs = 0;
  float peakDb = -60.0f;

  while (millis() - t0 < CAP_MS) {
    uint32_t frames = 0;
    double sum = 0.0, sumsq = 0.0;
    const uint32_t winStart = millis();
    while (frames < MIC_WINDOW && millis() - winStart < 2000) {
      uint32_t n = MIC_WINDOW - frames;
      if (n > MIC_CHUNK) n = MIC_CHUNK;
      const size_t want = (size_t)n * 4;
      size_t got = micI2S.readBytes((char *)micBuf, want);
      if (got < 4) {
        vTaskDelay(pdMS_TO_TICKS(1));
        continue;
      }
      const uint32_t fr = (uint32_t)(got / 4);
      int16_t *dst = (int16_t *)(wavBuf + 44 + dataBytes);
      for (uint32_t i = 0; i < fr; i++) {
        const int16_t l = micBuf[2 * i];  // left slot = INMP441
        dst[i] = l;
        sum += (double)l;
        sumsq += (double)l * (double)l;
      }
      dataBytes += (size_t)fr * 2;
      frames += fr;
      if (44 + dataBytes + (size_t)MIC_CHUNK * 2 >= WAV_MAX) break;
    }
    if (frames == 0) break;

    const double mean = sum / (double)frames;
    double var = sumsq / (double)frames - mean * mean;
    if (var < 0.0) var = 0.0;
    const double ac = sqrt(var);
    double dbfs = ac < 1.0 ? -60.0 : 20.0 * log10(ac / 32768.0);
    if (dbfs < -60.0) dbfs = -60.0;
    if ((float)dbfs > peakDb) peakDb = (float)dbfs;

    const uint32_t elapsed = millis() - t0;
    if (!speech && dbfs > ONSET_DBFS) {
      speech = true;
      onsetMs = elapsed;
      lastSoundMs = elapsed;
      Serial.printf("CAPTURE speech=1 onset_ms=%lu dbfs=%.1f\n",
                    (unsigned long)onsetMs, dbfs);
    } else if (speech && dbfs > SILENCE_DBFS) {
      lastSoundMs = elapsed;
    }

    if (!speech && elapsed >= WAKE_MS) break;
    if (speech && elapsed - lastSoundMs >= SILENCE_MS) break;
    if (44 + dataBytes + (size_t)MIC_CHUNK * 2 >= WAV_MAX) break;
  }

  const uint32_t ms = millis() - t0;
  micI2S.end();
  rgbLedWrite(MIC_LED, 0, 0, 0);  // latch the shared LED dark

  if (speech) wavHeader(wavBuf, (uint32_t)dataBytes);
  r.ok = true;
  r.speech = speech;
  r.ms = ms;
  r.onsetMs = onsetMs;
  r.bytes = speech ? 44 + dataBytes : 0;
  r.peakDb = peakDb;
  return r;
}

// ---------------------------------------------------------------- ASR

static int buildMultipart(size_t wavBytes, size_t &total) {
  const char *b = "----lokumi8b";
  const String head = String("--") + b +
                      "\r\nContent-Disposition: form-data; name=\"model\""
                      "\r\n\r\n" +
                      ASR_MODEL +
                      "\r\n--" + b +
                      "\r\nContent-Disposition: form-data; name=\"file\"; "
                      "filename=\"audio.wav\"\r\nContent-Type: audio/wav"
                      "\r\n\r\n";
  const String tail = String("\r\n--") + b + "--\r\n";
  total = head.length() + wavBytes + tail.length();
  if (total > REQ_MAX) return 0;
  memcpy(reqBuf, head.c_str(), head.length());
  memcpy(reqBuf + head.length(), wavBuf, wavBytes);
  memcpy(reqBuf + head.length() + wavBytes, tail.c_str(), tail.length());
  return 1;
}

static int asrRequest(const CaptureResult &cap, String &text, char *err,
                      size_t errLen, uint32_t &ms) {
  size_t total = 0;
  if (!buildMultipart(cap.bytes, total)) {
    snprintf(err, errLen, "multipart_too_large");
    return -100;
  }

  const String url = String(API_BASE) + "/v1/audio/transcriptions";
  HTTPClient http;
  NetworkClientSecure client;
  prepare(http, client, url, ASR_TIMEOUT_MS);
  http.addHeader("Content-Type", "multipart/form-data; boundary=----lokumi8b");

  const uint32_t t0 = millis();
  int code = http.POST(reqBuf, total);
  ms = millis() - t0;
  String resp;
  if (code > 0) {
    resp = http.getString();
    err[0] = 0;
  } else {
    classifyHttp(code, client, err, errLen);
  }
  http.end();

  if (code < 0 || code >= 500) {
    Serial.printf("RETRY code=%d err=%s\n", code, err);
    delay(400);
    HTTPClient http2;
    NetworkClientSecure client2;
    prepare(http2, client2, url, ASR_TIMEOUT_MS);
    http2.addHeader("Content-Type", "multipart/form-data; boundary=----lokumi8b");
    const uint32_t t1 = millis();
    code = http2.POST(reqBuf, total);
    ms = millis() - t1;
    resp = "";
    if (code > 0) {
      resp = http2.getString();
      err[0] = 0;
    } else {
      classifyHttp(code, client2, err, errLen);
    }
    http2.end();
  }

  text = "";
  if (code == 200) {
    if (!jsonString(resp, "text", text)) {
      snprintf(err, errLen, "no_text_field");
      return -101;
    }
    text.trim();
    if (!text.length()) {
      snprintf(err, errLen, "empty_transcript");
      return -102;
    }
  }
  return code;
}

// ---------------------------------------------------------------- LLM

static void historyAdd(const String &user, const String &assistant) {
  if (histCount == 3) {
    for (int i = 1; i < 3; i++) {
      histUser[i - 1] = histUser[i];
      histAsst[i - 1] = histAsst[i];
    }
    histCount = 2;
  }
  histUser[histCount] = user;
  histAsst[histCount] = assistant;
  histCount++;
}

static int llmRequest(const String &userText, String &reply, char *err,
                      size_t errLen, uint32_t &ms) {
  String payload = String("{\"model\":\"") + LLM_MODEL +
                   "\",\"messages\":[{\"role\":\"system\",\"content\":\"" +
                   jsonEscape(SYSTEM_PROMPT) + "\"}";
  for (int i = 0; i < histCount; i++) {
    payload += ",{\"role\":\"user\",\"content\":\"" + jsonEscape(histUser[i]) +
               "\"},{\"role\":\"assistant\",\"content\":\"" +
               jsonEscape(histAsst[i]) + "\"}";
  }
  payload += ",{\"role\":\"user\",\"content\":\"" + jsonEscape(userText) +
             "\"}],\"max_tokens\":200,\"temperature\":0.7,\"stream\":false}";

  const String url = String(API_BASE) + "/v1/chat/completions";
  String resp;
  const int code =
      postJsonRetry(url, payload, LLM_TIMEOUT_MS, resp, err, errLen, ms);
  reply = "";
  if (code == 200) {
    if (!jsonString(resp, "content", reply)) {
      snprintf(err, errLen, "no_content_field");
      return -101;
    }
    reply.trim();
    if (!reply.length()) {
      snprintf(err, errLen, "empty_content");
      return -102;
    }
    historyAdd(userText, reply);
  }
  return code;
}

// ---------------------------------------------------------------- TTS

static void peakScan(const uint8_t *p, int n, int &carry, int16_t &peak) {
  for (int i = 0; i < n; i++) {
    if (carry < 0) {
      carry = p[i];
    } else {
      const int16_t s = (int16_t)(carry | (p[i] << 8));
      carry = -1;
      const int a = s < 0 ? -(int)s : (int)s;
      if (a > peak) peak = (int16_t)a;
    }
  }
}

// HTTPClient::writeToStream() runs the chunked decoder and pushes the decoded
// payload here; we never read the bare socket.  Payload is copied into PSRAM
// for playback and measured on the way in.
class PcmSink : public Stream {
 public:
  PcmSink(uint8_t *dst, size_t cap) : dst(dst), cap(cap) {}

  size_t bytes = 0;
  int16_t peak = 0;
  uint64_t firstUs = 0;
  int carry = -1;
  size_t stored = 0;
  bool truncated = false;

  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t *p, size_t n) override {
    if (firstUs == 0 && n) firstUs = (uint64_t)esp_timer_get_time();
    bytes += n;
    peakScan(p, (int)n, carry, peak);
    if (dst && stored < cap) {
      size_t k = n;
      if (k > cap - stored) {
        k = cap - stored;
        truncated = true;
      }
      memcpy(dst + stored, p, k);
      stored += k;
    } else if (dst && n) {
      truncated = true;
    }
    return n;
  }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }

 private:
  uint8_t *dst;
  size_t cap;
};

static int ttsRequest(const String &text, uint32_t &firstMs, uint32_t &totalMs,
                      size_t &bytes, int16_t &peak, size_t &stored,
                      bool &truncated, char *err, size_t errLen) {
  const String payload =
      String("{\"model\":\"") + TTS_MODEL + "\",\"input\":\"" +
      jsonEscape(text) + "\",\"voice\":\"" + TTS_VOICE +
      "\",\"response_format\":\"pcm\",\"sample_rate\":16000,\"stream\":true}";

  HTTPClient http;
  NetworkClientSecure client;
  prepare(http, client, String(API_BASE) + "/v1/audio/speech", TTS_TIMEOUT_MS);
  http.addHeader("Content-Type", "application/json");

  const uint64_t t0us = (uint64_t)esp_timer_get_time();
  int code = http.POST((uint8_t *)payload.c_str(), payload.length());
  firstMs = 0;
  totalMs = 0;
  bytes = 0;
  peak = 0;
  stored = 0;
  truncated = false;
  if (code != 200) {
    if (code > 0) {
      http.getString();  // drain the small error body
      snprintf(err, errLen, "http_%d", code);
    } else {
      classifyHttp(code, client, err, errLen);
    }
    http.end();
    return code;
  }

  PcmSink sink(ttsBuf, ttsBuf ? TTS_BUF_MAX : 0);
  const int written = http.writeToStream(&sink);
  const uint64_t t1us = (uint64_t)esp_timer_get_time();
  firstMs = sink.firstUs ? (uint32_t)((sink.firstUs - t0us) / 1000) : 0;
  totalMs = (uint32_t)((t1us - t0us) / 1000);
  bytes = sink.bytes;
  peak = sink.peak;
  stored = sink.stored;
  truncated = sink.truncated;
  http.end();

  if (written < 0) {
    snprintf(err, errLen, "stream_error");
    return -106;
  }
  if (totalMs > TTS_TOTAL_MS) {
    snprintf(err, errLen, "tts_total_timeout");
    return -103;
  }
  if (bytes < TTS_MIN_BYTES) {
    snprintf(err, errLen, "short_stream");
    return -105;
  }
  return code;
}

// ---------------------------------------------------------------- commands

static void logHeap() {
  Serial.printf("HEAP int_free=%u int_largest=%u psram_free=%u psram_total=%u\n",
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                (unsigned)ESP.getPsramSize());
}

static void runAsr(CaptureResult &cap, String &text) {
  Serial.printf("CAPTURE speech=%d wav_bytes=%u ms=%lu onset_ms=%lu peak=%.1f\n",
                cap.speech ? 1 : 0, (unsigned)cap.bytes,
                (unsigned long)cap.ms, (unsigned long)cap.onsetMs,
                (double)cap.peakDb);
  text = "";
  if (!cap.speech) {
    Serial.println("ERR code=E_ASR detail=no_speech_in_wake_window");
    return;
  }
  if (cap.bytes < 44 + (size_t)MIC_RATE / 2) {  // < 0.5 s
    Serial.println("ERR code=E_ASR detail=too_short");
    return;
  }

  char err[96] = {0};
  uint32_t ms = 0;
  const int code = asrRequest(cap, text, err, sizeof err, ms);
  Serial.printf("ASR code=%d ms=%lu text_len=%u err=%s\n", code,
                (unsigned long)ms, (unsigned)text.length(), err);
  if (code == 200) {
    Serial.printf("ASR text=%s\n", oneLine(text, 240).c_str());
  } else {
    Serial.printf("ERR code=%s detail=asr_http_%d\n",
                  (code == 401 || code == 403) ? "E_AUTH" : "E_ASR", code);
  }
}

static void runLlm(const String &userText) {
  char err[96] = {0};
  uint32_t ms = 0;
  String reply;
  const int code = llmRequest(userText, reply, err, sizeof err, ms);
  Serial.printf("LLM code=%d ms=%lu reply_len=%u err=%s\n", code,
                (unsigned long)ms, (unsigned)reply.length(), err);
  if (code == 200) {
    Serial.printf("LLM text=%s\n", oneLine(reply, 300).c_str());
  } else {
    Serial.printf("ERR code=%s detail=llm_http_%d\n",
                  (code == 401 || code == 403) ? "E_AUTH" : "E_LLM", code);
  }
}

static bool playPcm(const uint8_t *src, size_t n) {
  if (!src || n < 2) {
    Serial.println("TTSPLAY ok=0 reason=no_pcm");
    return false;
  }
  ampI2S.setPins(AMP_BCLK, AMP_LRC, AMP_DIN, -1);
  if (!ampI2S.begin(I2S_MODE_STD, MIC_RATE, I2S_DATA_BIT_WIDTH_16BIT,
                    I2S_SLOT_MODE_STEREO)) {
    Serial.printf("TTSPLAY ok=0 reason=i2s err=%d\n", ampI2S.lastError());
    return false;
  }

  const uint32_t pcmMs = (uint32_t)((uint64_t)(n / 2) * 1000 / MIC_RATE);
  const uint32_t deadline = pcmMs + 5000;
  int16_t frame[512];  // 256 mono samples, duplicated into L/R
  size_t off = 0;
  const uint32_t t0 = millis();
  bool ok = true;
  while (off + 1 < n) {
    size_t frames = (n - off) / 2;
    if (frames > 256) frames = 256;
    for (size_t i = 0; i < frames; i++) {
      const int16_t s = (int16_t)((uint16_t)src[off + 2 * i] |
                                  ((uint16_t)src[off + 2 * i + 1] << 8));
      frame[2 * i] = s;
      frame[2 * i + 1] = s;
    }
    const uint8_t *p = (const uint8_t *)frame;
    const size_t want = frames * 4;
    size_t sent = 0;
    while (sent < want) {
      const size_t w = ampI2S.write(p + sent, want - sent);
      if (w) {
        sent += w;
      } else {
        delay(1);
        if (millis() - t0 > deadline) {
          ok = false;
          break;
        }
      }
    }
    if (!ok) break;
    off += frames * 2;
  }
  ampI2S.end();
  Serial.printf("TTSPLAY ok=%d bytes=%u pcm_ms=%lu ms=%lu\n", ok ? 1 : 0,
                (unsigned)off, (unsigned long)pcmMs,
                (unsigned long)(millis() - t0));
  return ok;
}

static void runTts(const String &text) {
  char err[96] = {0};
  uint32_t firstMs = 0, totalMs = 0;
  size_t bytes = 0, stored = 0;
  int16_t peak = 0;
  bool truncated = false;
  int code = ttsRequest(text, firstMs, totalMs, bytes, peak, stored,
                        truncated, err, sizeof err);
  if ((code < 0 || code >= 500) && firstMs == 0) {
    Serial.printf("TTS retry=1 after=%d\n", code);
    code = ttsRequest(text, firstMs, totalMs, bytes, peak, stored,
                      truncated, err, sizeof err);
  }
  const uint32_t pcmMs =
      (uint32_t)((uint64_t)bytes * 1000 / (MIC_RATE * 2));
  Serial.printf("TTS code=%d first_ms=%lu total_ms=%lu bytes=%u pcm_ms=%lu "
                "peak=%d err=%s\n",
                code, (unsigned long)firstMs, (unsigned long)totalMs,
                (unsigned)bytes, (unsigned long)pcmMs, (int)peak, err);
  if (code == 200) {
    Serial.printf("TTS note=stream_complete stored=%u truncated=%d\n",
                  (unsigned)stored, truncated ? 1 : 0);
    Serial.printf("TTSPLAY start bytes=%u pcm_ms=%lu\n", (unsigned)stored,
                  (unsigned long)((uint64_t)(stored / 2) * 1000 / MIC_RATE));
    playPcm(ttsBuf, stored);
  } else {
    Serial.printf("ERR code=%s detail=tts_http_%d\n",
                  (code == 401 || code == 403) ? "E_AUTH" : "E_TTS", code);
  }
}

static void runRound() {
  if (!keyReady()) {
    Serial.println("ERR code=E_AUTH detail=key_missing");
    return;
  }
  if (!ensureNetwork()) {
    Serial.println("ERR code=E_NET detail=network_or_time");
    return;
  }

  CaptureResult cap = captureWav();
  String text;
  runAsr(cap, text);
  if (!text.length()) return;

  char err[96] = {0};
  uint32_t ms = 0;
  String reply;
  const int llmCode = llmRequest(text, reply, err, sizeof err, ms);
  Serial.printf("LLM code=%d ms=%lu reply_len=%u err=%s\n", llmCode,
                (unsigned long)ms, (unsigned)reply.length(), err);
  if (llmCode != 200 || !reply.length()) {
    Serial.printf("ERR code=%s detail=llm_http_%d\n",
                  (llmCode == 401 || llmCode == 403) ? "E_AUTH" : "E_LLM",
                  llmCode);
    return;
  }
  Serial.printf("LLM text=%s\n", oneLine(reply, 300).c_str());
  runTts(reply);
}

static void handleCommand(String cmd) {
  cmd.trim();
  if (!cmd.length()) return;
  Serial.printf("CMD %s\n", oneLine(cmd, 160).c_str());

  if (cmd == "help") {
    Serial.println("CMDS net | diag | prov | cap | asr | llm <text> | tts | round | heap | reboot");
    return;
  }
  if (cmd == "prov") {
    provStep = 1;
    provSsid = "";
    provPass = "";
    Serial.println("PROV ready=1 next=ssid_line");
    return;
  }
  if (cmd == "cap") {
    // Mic-only bring-up: no network, no key.  Speak after sending this.
    const CaptureResult cap = captureWav();
    Serial.printf("CAPTURE speech=%d wav_bytes=%u ms=%lu onset_ms=%lu peak=%.1f\n",
                  cap.speech ? 1 : 0, (unsigned)cap.bytes,
                  (unsigned long)cap.ms, (unsigned long)cap.onsetMs,
                  (double)cap.peakDb);
    return;
  }
  if (cmd == "diag") {
    netDiag();
    return;
  }
  if (cmd == "net") {
    if (!ensureNetwork()) {
      Serial.println("ERR code=E_NET detail=network_or_time");
      return;
    }
    char err[96] = {0};
    int bodyLen = 0;
    uint32_t ms = 0;
    const int code = getModels(bodyLen, err, sizeof err, ms);
    Serial.printf("HTTP models code=%d ms=%lu body=%d err=%s\n", code,
                  (unsigned long)ms, bodyLen, err);
    if (code == 401) Serial.println("NET tls_ok=1 auth_ok=0 expected_without_key");
    else if (code == 200) Serial.println("NET tls_ok=1 auth_ok=1");
    else if (code < 0) Serial.println("ERR code=E_TLS detail=check_time_and_bundle");
    return;
  }
  if (cmd == "asr") {
    if (!ensureNetwork()) {
      Serial.println("ERR code=E_NET detail=network_or_time");
      return;
    }
    CaptureResult cap = captureWav();
    String text;
    runAsr(cap, text);
    return;
  }
  if (cmd.startsWith("llm ")) {
    if (!keyReady()) {
      Serial.println("ERR code=E_AUTH detail=key_missing");
      return;
    }
    if (!ensureNetwork()) {
      Serial.println("ERR code=E_NET detail=network_or_time");
      return;
    }
    runLlm(cmd.substring(4));
    return;
  }
  if (cmd == "tts") {
    if (!keyReady()) {
      Serial.println("ERR code=E_AUTH detail=key_missing");
      return;
    }
    if (!ensureNetwork()) {
      Serial.println("ERR code=E_NET detail=network_or_time");
      return;
    }
    runTts("你好，我是 Lokumi。今天想聊点什么？");
    return;
  }
  if (cmd == "round") {
    runRound();
    return;
  }
  if (cmd == "heap") {
    logHeap();
    return;
  }
  if (cmd == "reboot") {
    Serial.println("REBOOT requested=1");
    delay(150);
    ESP.restart();
  }
  Serial.println("ERR code=E_CMD detail=unknown");
}

// ---------------------------------------------------------------- setup/loop

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println();
  Serial.println("STAGE8B_BOOT");
  Serial.printf("CHIP %s rev=%d cores=%d psram=%u\n", ESP.getChipModel(),
                (int)ESP.getChipRevision(), (int)ESP.getChipCores(),
                (unsigned)ESP.getPsramSize());
  logHeap();

  wavBuf = (uint8_t *)heap_caps_malloc(WAV_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  reqBuf = (uint8_t *)heap_caps_malloc(REQ_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  ttsBuf = (uint8_t *)heap_caps_malloc(TTS_BUF_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  Serial.printf("PSRAM wav=%u req=%u tts=%u ok=%d\n", (unsigned)WAV_MAX,
                (unsigned)REQ_MAX, (unsigned)TTS_BUF_MAX,
                (wavBuf && reqBuf && ttsBuf) ? 1 : 0);

  logKeyState();
  if (!wifiConnectSaved()) {
    Serial.println("BOOT wifi=0 commands_need_saved_credentials");
  } else if (!timeSync()) {
    Serial.println("BOOT time=0 tls_will_fail");
  } else {
    char err[96] = {0};
    int bodyLen = 0;
    uint32_t ms = 0;
    const int code = getModels(bodyLen, err, sizeof err, ms);
    Serial.printf("BOOT models code=%d ms=%lu body=%d err=%s\n", code,
                  (unsigned long)ms, bodyLen, err);
    if (code == 401) Serial.println("BOOT tls_ok=1 auth_ok=0");
    else if (code == 200) Serial.println("BOOT tls_ok=1 auth_ok=1");
    else if (code < 0) Serial.println("BOOT tls_ok=0");
  }
  Serial.println("STAGE8B_READY cmds=net/asr/llm/tts/round/heap");
}

void loop() {
  static String line;
  while (Serial.available()) {
    const char c = (char)Serial.read();
    if (c == '\r' || c == '\n') {
      if (provStep == 2) {
        // Password: the empty string is valid for an open network.
        provPass = line;
        line = "";
        provStep = 0;
        const bool ok = wifiProvision(provSsid, provPass);
        provSsid = "";
        provPass = "";
        Serial.printf("PROV done=1 ok=%d\n", ok ? 1 : 0);
      } else if (provStep == 1) {
        if (line.length()) {
          provSsid = line;
          line = "";
          provStep = 2;
          Serial.println("PROV ssid_received=1 next=pass_line");
        } else {
          Serial.println("PROV ok=0 reason=ssid_empty");
          provStep = 0;
        }
      } else if (line.length()) {
        handleCommand(line);
        line = "";
      }
    } else if (line.length() < 400) {
      line += c;
    }
  }
  delay(10);
}
