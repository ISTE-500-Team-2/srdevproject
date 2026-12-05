// The sketch's real tag-snapshot code (extracted by test_firmware.py, from
// bytesToHex through updateTagSnapshot) driving the real SafePn532 over a
// fake I2C bus. Regression for the 1.8 lock-up: a badge with a Type 2 SAK
// that never answers READ made the PN532 clock-stretch through InDataExchange
// until the host aborted the transfer, wedging the PN532 with SCL held low.
// A locked (deployed) reader must never send a badge InDataExchange.
#include <cassert>
#include <cstdio>
#include <string>
#include "Arduino.h"
#include "Wire.h"
#include <ArduinoJson.h>
#include "../status_leds.h"
#include "../safe_pn532.h"

#define ARBOR_ACCESS_CONTROLLER 1
constexpr int portMAX_DELAY = 0;
int mutexStorage = 0;
void *stateMutex = &mutexStorage;
void xSemaphoreTake(void *, int) {}
void xSemaphoreGive(void *) {}

constexpr uint8_t kClassicFirstBlock = 4;
constexpr uint8_t kClassicDataBlockCount = 3;
constexpr uint8_t kType2FirstPage = 4;
constexpr uint8_t kType2LastPage = 15;
constexpr size_t kSafeMemoryBytes = 48;
constexpr size_t kMaxValueBytes = 36;
constexpr unsigned long kFullReadIntervalMs = 1800;
const uint8_t kClassicDefaultKey[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
const uint8_t kRecordMagic[8] = {'N', 'F', 'C', 'W', 'E', 'B', '0', '1'};

#include "tag_struct.inc"

TwoWire bus;
SafePn532 pn532(bus);
char accessSession[9] = "0123abcd";
uint32_t accessScanId = 0;
String accessUid;
arbor::StatusLeds accessLeds;
bool operationHasResult = false, operationOk = true;
String operationMessage;
std::vector<std::string> scans;
void emitAccessJson(const JsonDocument &document) { std::string line; serializeJson(document, line); scans.push_back(line); }
bool unlocked = false;
bool adminUnlocked() { return unlocked; }

#include "snapshot_block.inc"

int main() {
  // Card 0289 as seen on the live reader: 7-byte UID, Type 2 SAK.
  const uint8_t badge[7] = {0x04, 0x53, 0xD2, 0x95, 0x22, 0x02, 0x89};
  bus.stretchMs = 400;  // It makes the PN532 stretch SCL on every READ.
  bus.payload = {0x01}; // ...and never answers it.

  // Locked: seven taps, as at 10:57. Only the UID is used; no tag commands.
  for (int tap = 0; tap < 7; ++tap) {
    tag.present = false;
    updateTagSnapshot(badge, sizeof(badge), arbor::Family::Type2, false);
  }
  assert(bus.frames.empty() && bus.dataExchanges() == 0 && !bus.wedged);
  assert(accessScanId == 7 && scans.size() == 7 && accessUid == "04:53:D2:95:22:02:89");
  assert(tag.present && tag.family == "NTAG / MIFARE Ultralight" && tag.message == "UID read.");
  assert(!tag.writable && tag.rawHex.empty());
  // A Classic badge is not authenticated or read either.
  tag.present = false;
  updateTagSnapshot(badge, 4, arbor::Family::Classic, false);
  assert(bus.frames.empty() && tag.family == "MIFARE Classic / S50");

  // Maintenance/workbench: memory is read. With the full per-transaction
  // timeout the stretch completes, the card's silence is an NFC error, and
  // the PN532 is still usable afterwards.
  unlocked = true;
  tag.present = false;
  updateTagSnapshot(badge, sizeof(badge), arbor::Family::Type2, true);
  assert(bus.dataExchanges() > 0 && !bus.wedged && pn532.transportHealthy);
  assert(tag.message == "UID read, but pages 4–15 could not be read as NTAG/Ultralight memory.");
  bus.stretchMs = 0;
  bus.payload = {1, 1, 0, 4, 0, 4, 1, 2, 3, 4};
  assert(pn532.select(1000));

  puts("PASS locked reader sends a badge no memory commands (card 0289 regression); unlocked reads survive a 400 ms clock stretch");
}
