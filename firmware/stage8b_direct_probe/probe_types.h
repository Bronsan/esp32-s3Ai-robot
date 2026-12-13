#pragma once

#include <stddef.h>
#include <stdint.h>

// Declared in a header so the Arduino prototype generator sees the type
// before it inserts function prototypes at the top of the .ino.
struct CaptureResult {
  bool ok;
  bool speech;
  uint32_t ms;
  uint32_t onsetMs;
  size_t bytes;  // WAV bytes including the 44-byte header
  float peakDb;
};
