/*
 * LOKUMI / Stage 4b: onboard LED + BOOT button test (no wiring needed)
 *
 * Hypothesis (from the same-family board docs, to be verified here):
 *   GPIO2  = plain LED, high level on
 *   GPIO48 = single WS2812 RGB LED (GRB)
 *   GPIO0  = BOOT button, active low
 *
 * Cycle (5 s per phase, repeats):
 *   PHASE 0: GPIO2 plain LED blinks 1 Hz, RGB off
 *   PHASE 1: RGB red
 *   PHASE 2: RGB green
 *   PHASE 3: RGB blue
 *   PHASE 4: RGB white
 *
 * Press BOOT at any time: serial prints BOOT_BUTTON=DOWN / UP.
 * This sketch touches only the onboard LED/button pins; no external module.
 */

#include <Arduino.h>

static const int TEST_PLAIN_LED   = 2;
static const int TEST_RGB_LED     = 48;
static const int TEST_BOOT_BUTTON = 0;

static const uint32_t PHASE_MS = 5000;

static uint32_t cycleStart = 0;
static int lastPhase = -1;
static bool lastBoot = false;

static const char *phaseName(int phase) {
  switch (phase) {
    case 0: return "PLAIN_LED_GPIO2_BLINK";
    case 1: return "WS2812_GPIO48_RED";
    case 2: return "WS2812_GPIO48_GREEN";
    case 3: return "WS2812_GPIO48_BLUE";
    case 4: return "WS2812_GPIO48_WHITE";
    default: return "UNKNOWN";
  }
}

static void applyPhase(int phase) {
  switch (phase) {
    case 1: rgbLedWrite(TEST_RGB_LED, 64, 0, 0); break;
    case 2: rgbLedWrite(TEST_RGB_LED, 0, 64, 0); break;
    case 3: rgbLedWrite(TEST_RGB_LED, 0, 0, 64); break;
    case 4: rgbLedWrite(TEST_RGB_LED, 64, 64, 64); break;
    default: rgbLedWrite(TEST_RGB_LED, 0, 0, 0); break;
  }
}

void setup() {
  Serial.begin(115200);
  delay(1500);
  Serial.println();
  Serial.println("==============================================");
  Serial.println(" LOKUMI ROBOT / STAGE 4b / ONBOARD IO TEST");
  Serial.println("==============================================");
  Serial.println("Hypothesis: GPIO2=plain LED, GPIO48=WS2812, GPIO0=BOOT");
  Serial.println("Watch the board; no external wiring is used.");

  pinMode(TEST_PLAIN_LED, OUTPUT);
  digitalWrite(TEST_PLAIN_LED, LOW);
  rgbLedWrite(TEST_RGB_LED, 0, 0, 0);
  pinMode(TEST_BOOT_BUTTON, INPUT_PULLUP);

  cycleStart = millis();
  lastPhase = -1;
  lastBoot = false;
}

void loop() {
  uint32_t now = millis();
  uint32_t cycleElapsed = now - cycleStart;
  int phase = (cycleElapsed / PHASE_MS) % 5;
  uint32_t phaseElapsed = cycleElapsed % PHASE_MS;

  if (phase != lastPhase) {
    lastPhase = phase;
    applyPhase(phase);
    Serial.printf("PHASE=%d %s\n", phase, phaseName(phase));
    if (phase == 0) {
      Serial.println("EXPECT: a plain LED blinks about once per second");
    } else if (phase == 1) {
      Serial.println("EXPECT: the RGB LED turns red");
    } else if (phase == 2) {
      Serial.println("EXPECT: the RGB LED turns green");
    } else if (phase == 3) {
      Serial.println("EXPECT: the RGB LED turns blue");
    } else if (phase == 4) {
      Serial.println("EXPECT: the RGB LED turns white");
    }
  }

  if (phase == 0) {
    digitalWrite(TEST_PLAIN_LED, (phaseElapsed / 500) % 2 ? HIGH : LOW);
  } else {
    digitalWrite(TEST_PLAIN_LED, LOW);
  }

  bool bootDown = (digitalRead(TEST_BOOT_BUTTON) == LOW);
  if (bootDown != lastBoot) {
    lastBoot = bootDown;
    Serial.printf("BOOT_BUTTON=%s\n", bootDown ? "DOWN" : "UP");
  }

  delay(20);
}
