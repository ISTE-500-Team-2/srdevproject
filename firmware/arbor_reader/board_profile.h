#pragma once

// One source tree for every ARBOR reader. The board is chosen from the chip
// the sketch is compiled for, so the same build command produces the right
// image for each reader:
//
//   big  - classic ESP32-D0WD DevKitC (fqbn esp32:esp32:esp32)
//   mini - ESP32-C3 SuperMini        (fqbn esp32:esp32:esp32c3)
//
// The two chips use different CPU architectures, so each needs its own image;
// tools/build.py builds both, and OTA refuses an image built for another chip.

#include <stdint.h>
#include <sdkconfig.h>

#ifndef ARBOR_C3_LED_WIRING_TEST
#define ARBOR_C3_LED_WIRING_TEST 0
#endif

// Optional GPIO that switches the PN532's supply (through a P-MOSFET or load
// switch). With it, a PN532 that holds SCL low is power-cycled automatically;
// without it (-1, the default and current wiring) it needs a manual power cycle.
#ifndef ARBOR_PN532_POWER_PIN
#define ARBOR_PN532_POWER_PIN -1
#endif
#ifndef ARBOR_PN532_POWER_ACTIVE_HIGH
#define ARBOR_PN532_POWER_ACTIVE_HIGH 1
#endif
// GPIO wired to the PN532's RSTPDN input (active-low reset). Driven
// open-drain: released it floats on the module's 3.3 V pull-up, pulled low it
// resets the PN532, which releases a held SCL without removing power. Both
// readers passed the self-test on 2026-11-18: big GPIO 19, mini GPIO 4.
// Override with -DARBOR_PN532_RESET_PIN (-1 for a reader without the wire).

namespace arbor {

struct BoardProfile {
  const char *id;            // Reported to the controller; selects OTA images.
  const char *description;
  uint8_t sda;
  uint8_t scl;
  uint8_t red;
  uint8_t yellow;
  uint8_t green;
  int8_t pn532PowerPin;      // -1: not wired.
  int8_t pn532ResetPin;      // -1: not wired.
  const char *defaultHostname;
};

#if CONFIG_IDF_TARGET_ESP32
// GPIO 19. Measured 2026-11-18: with the PN532 on 5 V, releasing reset made
// it restart with a surge that dropped the board off USB and rebooted it. On
// 3.3 V (as on the mini) the self-test passes repeatedly. Keep this PN532 on
// 3V3 while the reset pin is enabled.
#ifndef ARBOR_PN532_RESET_PIN
#define ARBOR_PN532_RESET_PIN 19
#endif
// AITRIP PN532 V3 on I2C; GPIO 17 replaces GPIO 21, which measured LOW here.
constexpr BoardProfile kBoard = {
    "big", "Big reader: ESP32-D0WD DevKitC + PN532", 17, 22, 25, 26, 27,
    ARBOR_PN532_POWER_PIN, ARBOR_PN532_RESET_PIN, "nfc-reader"};
#elif CONFIG_IDF_TARGET_ESP32C3
#ifndef ARBOR_C3_SDA_PIN
#define ARBOR_C3_SDA_PIN 0
#endif
#ifndef ARBOR_C3_SCL_PIN
#define ARBOR_C3_SCL_PIN 1
#endif
#ifndef ARBOR_C3_RED_PIN
#define ARBOR_C3_RED_PIN 7
#endif
#ifndef ARBOR_C3_YELLOW_PIN
#define ARBOR_C3_YELLOW_PIN 6
#endif
#ifndef ARBOR_C3_GREEN_PIN
#define ARBOR_C3_GREEN_PIN 5
#endif
#ifndef ARBOR_PN532_RESET_PIN
#define ARBOR_PN532_RESET_PIN 4
#endif
// Photo-verified C3 assembly: LEDs G5/Y6/R7, NFC on GPIO0 and GPIO1.
constexpr BoardProfile kBoard = {
    "mini", "Mini reader: ESP32-C3 SuperMini + PN532", ARBOR_C3_SDA_PIN,
    ARBOR_C3_SCL_PIN, ARBOR_C3_RED_PIN, ARBOR_C3_YELLOW_PIN, ARBOR_C3_GREEN_PIN,
    ARBOR_PN532_POWER_PIN, ARBOR_PN532_RESET_PIN, "nfc-reader-mini"};

constexpr bool c3PinFree(int pin) {
  // GPIO 2/8/9 are boot straps, 18/19 are USB, 11-17 are flash.
  return pin >= 0 && pin <= 10 && pin != 2 && pin != 8 && pin != 9;
}
static_assert((kBoard.sda == 0 && kBoard.scl == 1) || (kBoard.sda == 1 && kBoard.scl == 0),
              "Use the assembly's photographed GPIO0/GPIO1 NFC pair");
static_assert(c3PinFree(kBoard.red) && c3PinFree(kBoard.yellow) && c3PinFree(kBoard.green) &&
              kBoard.red > 1 && kBoard.yellow > 1 && kBoard.green > 1,
              "LED pin conflicts with C3 NFC, boot straps, flash or USB");
static_assert(kBoard.pn532PowerPin < 0 ||
              (c3PinFree(kBoard.pn532PowerPin) && kBoard.pn532PowerPin > 1),
              "PN532 power pin conflicts with C3 NFC, boot straps, flash or USB");
static_assert(kBoard.pn532ResetPin < 0 ||
              (c3PinFree(kBoard.pn532ResetPin) && kBoard.pn532ResetPin > 1),
              "PN532 reset pin conflicts with C3 NFC, boot straps, flash or USB");
#else
#error "ARBOR reader firmware supports the ESP32 (big) and ESP32-C3 (mini) only"
#endif

static_assert(kBoard.red != kBoard.yellow && kBoard.red != kBoard.green &&
              kBoard.yellow != kBoard.green, "LED pins must be distinct");
static_assert(kBoard.pn532PowerPin != kBoard.red && kBoard.pn532PowerPin != kBoard.yellow &&
              kBoard.pn532PowerPin != kBoard.green && kBoard.pn532PowerPin != kBoard.sda &&
              kBoard.pn532PowerPin != kBoard.scl, "PN532 power pin is already in use");
static_assert(kBoard.pn532ResetPin < 0 ||
              (kBoard.pn532ResetPin != kBoard.red && kBoard.pn532ResetPin != kBoard.yellow &&
               kBoard.pn532ResetPin != kBoard.green && kBoard.pn532ResetPin != kBoard.sda &&
               kBoard.pn532ResetPin != kBoard.scl && kBoard.pn532ResetPin != kBoard.pn532PowerPin),
              "PN532 reset pin is already in use");

}  // namespace arbor
