// The sketch's real applyControllerMessage (extracted by test_firmware.py)
// with real ArduinoJson and the real access LED state machine: when may a
// controller decision light the LEDs?
#include <atomic>
#include <cassert>
#include <cstdio>
#include <string>
#include "Arduino.h"
#include <ArduinoJson.h>
#include "../status_leds.h"
#include "../controller_commands.h"
#include "../link_protocol.h"

constexpr int portMAX_DELAY = 0;
int stateMutex = 0;
void xSemaphoreTake(int, int) {}
void xSemaphoreGive(int) {}

bool statusLedTaskRunning = true, wifiIndicatorIssue = false, readerOk = true;
bool readerHealthy() { return readerOk; }
bool controllerSeen = false, controllerReady = false;
uint32_t controllerLastSeenAt = 0;
char accessSession[9] = "0123abcd";
arbor::StatusLeds accessLeds;
enum class WriteState : uint8_t { Idle, Queued, Running, Done, Failed };
struct { WriteState state = WriteState::Idle; } writeJob;
bool otaInProgress = false;
constexpr int8_t kPn532ResetPin = 32;
std::atomic<bool> pn532ResetTestRequested{false};
arbor::MaintenanceWindow maintenance;

#include "decision_block.inc"

bool send(const std::string &json) {
  JsonDocument request;
  assert(!deserializeJson(request, json));
  return applyControllerMessage(request);
}
std::string decision(unsigned scan, const char *verdict) {
  return std::string(R"({"type":"access_decision","session":"0123abcd","scan_id":)") +
         std::to_string(scan) + R"(,"decision":")" + verdict + R"("})";
}
const std::string kReady = R"({"type":"controller_status","session":"0123abcd","ready":true})";
const std::string kNotReady = R"({"type":"controller_status","session":"0123abcd","ready":false})";

int main() {
  // Before any heartbeat (fresh boot or re-paired), a waiting tap must not be
  // approved, even with a valid decision for the right scan.
  testClock = 1000;
  accessLeds.beginScan(1, testClock);
  accessLeds.tick(testClock + 20, true);  // No controller yet: a fault.
  delay(100);
  assert(!send(decision(1, "approved")));
  assert(!accessLeds.tick(testClock, false).green);

  // After a heartbeat, the same waiting tap can be decided.
  assert(send(kReady));
  delay(100);
  assert(send(decision(1, "approved")));
  assert(accessLeds.tick(testClock, false).green);

  // A controller that says it is not ready cannot approve.
  delay(3000); accessLeds.tick(testClock, false);
  accessLeds.beginScan(2, testClock);
  assert(send(kNotReady));
  assert(!send(decision(2, "approved")));

  // A stale heartbeat (>= 3 s) cannot approve, and the decision itself does
  // not count as a heartbeat.
  assert(send(kReady));
  delay(3000);
  assert(!send(decision(2, "approved")));
  assert(send(kReady));
  assert(send(decision(2, "approved")));

  // Wrong session, wrong scan, reader or Wi-Fi fault: refused.
  delay(3000); accessLeds.tick(testClock, false);
  accessLeds.beginScan(3, testClock);
  assert(send(kReady));
  assert(!send(R"({"type":"access_decision","session":"ffffffff","scan_id":3,"decision":"approved"})"));
  assert(!send(decision(2, "approved")));
  readerOk = false; assert(!send(decision(3, "approved"))); readerOk = true;
  wifiIndicatorIssue = true; assert(!send(decision(3, "approved"))); wifiIndicatorIssue = false;
  assert(send(decision(3, "denied")));

  // Maintenance commands are not controller messages: serial and the direct
  // transport (which only call applyControllerMessage) cannot run them.
  assert(!send(R"({"type":"identify","session":"0123abcd"})"));
  assert(!send(R"({"type":"restart","session":"0123abcd"})"));
  assert(!accessLeds.identifying(testClock));

  puts("PASS decisions: none before a heartbeat, none when not ready or stale, session/scan/reader/Wi-Fi checks hold; commands are HTTP-only");
}
