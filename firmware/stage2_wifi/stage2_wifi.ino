/*
 * LOKUMI ROBOT - Stage 2: Wi-Fi connectivity check
 *
 * Purpose:
 *   - Connect to the 2.4 GHz Wi-Fi network defined in wifi_secrets.h.
 *   - Print IP / gateway / DNS / RSSI.
 *   - Resolve WIFI_TEST_HOST and open a TCP connection to port 443.
 *
 * Safety / privacy:
 *   - Credentials live only in wifi_secrets.h (local file, never paste in chat).
 *   - Does NOT initialize camera, TFT, I2S, motors, or cloud APIs.
 *   - Does NOT print the Wi-Fi password.
 *
 * Expected output: docs/STAGE2_WIFI.md
 */

#include <WiFi.h>
#include "wifi_secrets.h"

static const char *PLACEHOLDER_SSID = "REPLACE_WITH_YOUR_SSID";
static const char *PLACEHOLDER_PASSWORD = "REPLACE_WITH_YOUR_PASSWORD";

static bool credentialsReady() {
  return strlen(WIFI_SSID) > 0 &&
         strcmp(WIFI_SSID, PLACEHOLDER_SSID) != 0 &&
         strcmp(WIFI_PASSWORD, PLACEHOLDER_PASSWORD) != 0;
}

static const char *wifiStatusName(wl_status_t status) {
  switch (status) {
    case WL_IDLE_STATUS:     return "IDLE";
    case WL_NO_SSID_AVAIL:   return "NO_SSID_AVAIL";
    case WL_SCAN_COMPLETED:  return "SCAN_COMPLETED";
    case WL_CONNECTED:       return "CONNECTED";
    case WL_CONNECT_FAILED:  return "CONNECT_FAILED";
    case WL_CONNECTION_LOST: return "CONNECTION_LOST";
    case WL_DISCONNECTED:    return "DISCONNECTED";
    default:                 return "UNKNOWN";
  }
}

static void printNetworkInfo() {
  Serial.printf("SSID            : %s\n", WiFi.SSID().c_str());
  Serial.printf("IP address      : %s\n", WiFi.localIP().toString().c_str());
  Serial.printf("Subnet mask     : %s\n", WiFi.subnetMask().toString().c_str());
  Serial.printf("Gateway         : %s\n", WiFi.gatewayIP().toString().c_str());
  Serial.printf("DNS             : %s\n", WiFi.dnsIP().toString().c_str());
  Serial.printf("RSSI            : %d dBm\n", (int)WiFi.RSSI());
  Serial.printf("Channel         : %d\n", (int)WiFi.channel());
  Serial.printf("MAC (STA)       : %s\n", WiFi.macAddress().c_str());
}

static void connectivityCheck() {
  IPAddress resolved;
  Serial.printf("DNS lookup %s ... ", WIFI_TEST_HOST);
  if (!WiFi.hostByName(WIFI_TEST_HOST, resolved)) {
    Serial.println("FAILED");
    Serial.println("WIFI_CHECK_FAILED dns");
    return;
  }
  Serial.printf("OK (%s)\n", resolved.toString().c_str());

  WiFiClient client;
  Serial.printf("TCP connect %s:443 ... ", WIFI_TEST_HOST);
  if (client.connect(WIFI_TEST_HOST, 443)) {
    Serial.println("OK");
    client.stop();
    Serial.println("WIFI_OK");
  } else {
    Serial.println("FAILED");
    Serial.println("WIFI_CHECK_FAILED tcp443");
  }
}

void setup() {
  Serial.begin(115200);
  delay(1500);

  Serial.println();
  Serial.println("==============================================");
  Serial.println(" LOKUMI ROBOT / STAGE 2 / WI-FI CHECK");
  Serial.println("==============================================");

  if (!credentialsReady()) {
    Serial.println("WIFI_CREDENTIALS_MISSING");
    Serial.println("Edit firmware/stage2_wifi/wifi_secrets.h,");
    Serial.println("then rebuild and upload.");
    return;
  }

  WiFi.mode(WIFI_STA);
  WiFi.setHostname("lokumi-s3");

  Serial.printf("Connecting to \"%s\" ...\n", WIFI_SSID);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  const uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 30000) {
    delay(500);
    Serial.print('.');
  }
  Serial.println();

  if (WiFi.status() != WL_CONNECTED) {
    Serial.printf("WIFI_CONNECT_FAILED status=%d (%s)\n",
                  (int)WiFi.status(), wifiStatusName(WiFi.status()));
    Serial.println("Hints: 2.4GHz SSID? password correct? WPA2/WPA3 Personal?");
    return;
  }

  Serial.println("WIFI_CONNECTED");
  printNetworkInfo();
  connectivityCheck();
}

void loop() {
  static uint32_t lastPrint = 0;
  const uint32_t now = millis();

  if (now - lastPrint >= 5000) {
    lastPrint = now;
    if (!credentialsReady()) {
      Serial.println("[wifi] waiting for credentials in wifi_secrets.h");
    } else if (WiFi.status() == WL_CONNECTED) {
      Serial.printf("[wifi] IP=%s RSSI=%d dBm heap=%lu bytes\n",
                    WiFi.localIP().toString().c_str(),
                    (int)WiFi.RSSI(),
                    (unsigned long)ESP.getFreeHeap());
    } else {
      Serial.printf("[wifi] disconnected status=%d (%s)\n",
                    (int)WiFi.status(), wifiStatusName(WiFi.status()));
    }
  }
  delay(100);
}
