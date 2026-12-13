/*
 * LOKUMI ROBOT - Stage 1: chip self-check
 *
 * Purpose:
 *   - Verify the USB-UART upload path and the serial monitor.
 *   - Let the chip report model, revision, flash, PSRAM, MAC, reset reason.
 *
 * Safety:
 *   - Does NOT initialize camera, TFT, I2S, motors, or Wi-Fi.
 *   - Does NOT drive any external module.
 *
 * Expected output: docs/STAGE1_UPLOAD.md
 */

#include <esp_system.h>
#include <esp_mac.h>

static const char *resetReasonName(esp_reset_reason_t reason) {
  switch (reason) {
    case ESP_RST_POWERON:   return "POWERON (power-on/reset button)";
    case ESP_RST_EXT:       return "EXT (external pin reset)";
    case ESP_RST_SW:        return "SW (software reset)";
    case ESP_RST_PANIC:     return "PANIC (software panic)";
    case ESP_RST_INT_WDT:   return "INT_WDT (interrupt watchdog)";
    case ESP_RST_TASK_WDT:  return "TASK_WDT (task watchdog)";
    case ESP_RST_WDT:       return "WDT (other watchdog)";
    case ESP_RST_DEEPSLEEP: return "DEEPSLEEP (deep-sleep wake)";
    case ESP_RST_BROWNOUT:  return "BROWNOUT (brownout reset)";
    case ESP_RST_SDIO:      return "SDIO (SDIO reset)";
    default:                return "UNKNOWN";
  }
}

static void printStaMac() {
  uint8_t mac[6] = {0};
  esp_err_t err = esp_read_mac(mac, ESP_MAC_WIFI_STA);
  if (err == ESP_OK) {
    Serial.printf("%02X:%02X:%02X:%02X:%02X:%02X\n",
                  mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  } else {
    Serial.printf("unavailable (esp_read_mac=0x%X)\n", (unsigned)err);
  }
}

void setup() {
  Serial.begin(115200);
  delay(1500);

  const uint16_t rev = ESP.getChipRevision();

  Serial.println();
  Serial.println("==============================================");
  Serial.println(" LOKUMI ROBOT / STAGE 1 / CHIP SELF-CHECK");
  Serial.println("==============================================");
  Serial.printf("Arduino core    : %s\n", ESP.getCoreVersion());
  Serial.printf("ESP-IDF SDK     : %s\n", ESP.getSdkVersion());
  Serial.printf("Chip model      : %s\n", ESP.getChipModel());
  Serial.printf("Chip revision   : v%u.%u (raw=%u)\n",
                (unsigned)(rev / 100), (unsigned)(rev % 100), (unsigned)rev);
  Serial.printf("CPU cores       : %u @ %lu MHz\n",
                (unsigned)ESP.getChipCores(), (unsigned long)ESP.getCpuFreqMHz());
  Serial.printf("Flash size      : %lu bytes (%lu MB)\n",
                (unsigned long)ESP.getFlashChipSize(),
                (unsigned long)(ESP.getFlashChipSize() / (1024UL * 1024UL)));
  Serial.printf("Flash speed     : %lu Hz\n", (unsigned long)ESP.getFlashChipSpeed());
  Serial.printf("PSRAM found     : %s\n", ESP.getPsramSize() > 0 ? "YES" : "NO");
  Serial.printf("PSRAM size      : %lu bytes (%lu MB)\n",
                (unsigned long)ESP.getPsramSize(),
                (unsigned long)(ESP.getPsramSize() / (1024UL * 1024UL)));
  Serial.printf("Free PSRAM      : %lu bytes\n", (unsigned long)ESP.getFreePsram());
  Serial.printf("Heap total      : %lu bytes\n", (unsigned long)ESP.getHeapSize());
  Serial.printf("Heap free       : %lu bytes\n", (unsigned long)ESP.getFreeHeap());
  Serial.printf("Heap min free   : %lu bytes\n", (unsigned long)ESP.getMinFreeHeap());
  Serial.printf("Max alloc block : %lu bytes\n", (unsigned long)ESP.getMaxAllocHeap());
  Serial.print("Wi-Fi STA MAC   : ");
  printStaMac();
  Serial.printf("Reset reason    : %s (%d)\n",
                resetReasonName(esp_reset_reason()), (int)esp_reset_reason());
  Serial.println("----------------------------------------------");
  Serial.println("SELFCHECK_OK");
  Serial.println("If you can read this, USB-UART upload and the");
  Serial.println("serial monitor are working. No peripheral was");
  Serial.println("initialized or driven.");
  Serial.println("----------------------------------------------");
}

void loop() {
  static uint32_t lastPrint = 0;
  const uint32_t now = millis();
  if (now - lastPrint >= 2000) {
    lastPrint = now;
    Serial.printf("[alive] uptime=%lu ms  freeHeap=%lu bytes\n",
                  (unsigned long)now, (unsigned long)ESP.getFreeHeap());
  }
  delay(50);
}
