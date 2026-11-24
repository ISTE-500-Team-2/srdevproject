// Drives the sketch's real NFC task loop, ride-through, fault handling and
// retry backoff (extracted by test_firmware.py) with a scripted reader.
#include <atomic>
#include <cassert>
#include <cstdio>
#include <deque>
#include <vector>
#include "Arduino.h"

constexpr int portMAX_DELAY = 0;
int stateMutex = 0;
void xSemaphoreTake(int, int) {}
void xSemaphoreGive(int) {}
unsigned pdMS_TO_TICKS(unsigned ms) { return ms; }
struct {
  void println(const char *) {}
  template <typename... T> void printf(const char *, T...) {}
} Serial;
typedef int esp_err_t;
constexpr esp_err_t ESP_OK = 0;
int watchdogAdds = 0, watchdogResets = 0;
esp_err_t esp_task_wdt_add(void *) { ++watchdogAdds; return ESP_OK; }
esp_err_t esp_task_wdt_reset() { ++watchdogResets; return ESP_OK; }
enum class ReaderFault : uint8_t { None, Starting, SdaLow, SclLow, NoResponse, ConfigRejected, TransportLost, HeldInReset,
                                   NoPower, SdaOpen, SclOpen, I2cOpen };
std::atomic<ReaderFault> readerFault{ReaderFault::Starting};
std::atomic<bool> pn532ResetTestRequested{false};
unsigned resetTests = 0;
void runPn532ResetTest() { pn532ResetTestRequested = false; ++resetTests; }

constexpr bool kNfcDisabledForWiringTest = false;
constexpr unsigned long kScanIntervalMs = 180;
constexpr uint8_t kReaderFailureLimit = 3;
constexpr unsigned long kPn532RetryDelaysMs[] = {1000, 2000, 3000, 5000};
constexpr unsigned long kPn532RideThroughMs = 5000;
constexpr unsigned long kRecoveryAttemptMs = 250;
constexpr unsigned long kWiringWatchMs = 100;
constexpr unsigned long kPn532PowerUpMs = 100;
std::atomic<bool> pn532Ready{false}, pn532Recovering{false};
std::atomic<uint32_t> workerHeartbeatAt{0}, pn532RecoveringSince{0};
uint8_t readerFailures = 0, pn532RetryStep = 0;
uint32_t pn532RetryDelayMs = kPn532RetryDelaysMs[0], nextPn532AttemptAt = 0;
unsigned long lastPn532AttemptAt = 0, lastPn532DisconnectAt = 0, lastWiringWatchAt = 0;
uint32_t pn532Disconnects = 0, pn532Recoveries = 0;
struct { bool present = false, writable = false; } tag;
struct SafePn532 {
  enum class Failure : uint8_t { None, NoAck, Timeout, BadFrame, SettingsLost };
  bool transportHealthy = true;
  Failure failure = Failure::None;
} pn532;
struct WiringProbe {
  bool ran = false;
  bool sda = false, scl = false, rst = false;
  bool trusted = true;
  unsigned long at = 0;
} wiringProbe;

bool lastOk = true;
void setOperation(bool ok, const String &) { lastOk = ok; }

// Scripted collaborators.
bool initSucceeds = false;
ReaderFault initFailure = ReaderFault::NoResponse;
std::vector<uint32_t> initTimes;
// Health of each successive poll; empty = healthy.
std::deque<SafePn532::Failure> transport;
bool wiresConnected = true;
unsigned polls = 0, failedWrites = 0, probes = 0;
bool writeQueued = false;
void schedulePn532Retry();
bool initializePn532() {
  initTimes.push_back(millis());
  lastPn532AttemptAt = millis();
  pn532Ready = false;
  if (!initSucceeds) {
    readerFault = initFailure;
    schedulePn532Retry(); setOperation(false, "not found"); return false;
  }
  readerFailures = 0; pn532RetryStep = 0; readerFault = ReaderFault::None; pn532Ready = true;
  return true;
}
WiringProbe probePn532Wiring() {
  ++probes;
  WiringProbe probe;
  probe.ran = true; probe.sda = probe.scl = probe.rst = wiresConnected; probe.at = millis();
  return probe;
}
void recordWiringProbe(const WiringProbe &probe, bool) { wiringProbe = probe; }
void pollTag() {
  ++polls;
  tag.present = true; tag.writable = true;
  const auto result = transport.empty() ? SafePn532::Failure::None : transport.front();
  if (!transport.empty()) transport.pop_front();
  pn532.failure = result;
  pn532.transportHealthy = result == SafePn532::Failure::None;
}
bool runQueuedWrite() { return false; }
void failQueuedWrite(const String &) { if (writeQueued) { writeQueued = false; ++failedWrites; } }

struct Stop {};
unsigned remainingIterations = 0;
void vTaskDelay(unsigned ms) { delay(ms); if (--remainingIterations == 0) throw Stop{}; }

#include "recovery_block.inc"

void runFor(unsigned long ms) {
  const unsigned long until = millis() + ms;
  while (millis() < until) {
    remainingIterations = 1;
    try { runNfcPollTask(nullptr); } catch (Stop) {}
  }
}

// What readerHealthy() reports, minus the task checks.
bool reportsReady() {
  return pn532Ready || (pn532Recovering && millis() - pn532RecoveringSince < kPn532RideThroughMs);
}

int main() {
  // 1. A reader that is not answering at start-up is retried after 1, 2, 3,
  //    then every 5 s.
  runFor(60000);
  assert(initTimes.size() == 14);  // 0, 1, 3, 6, then 11 ... 56 s.
  const uint32_t firstGaps[] = {1000, 2000, 3000};
  for (size_t i = 0; i + 1 < initTimes.size(); ++i) {
    const uint32_t gap = initTimes[i + 1] - initTimes[i];
    const uint32_t expected = i < 3 ? firstGaps[i] : 5000;
    assert(gap >= expected && gap < expected + 200);
  }
  assert(!pn532Ready && !lastOk && !reportsReady());

  // 2. A queued write fails at once while the reader is down.
  writeQueued = true; runFor(200);
  assert(failedWrites == 1);

  // 3. It recovers on the next scheduled attempt, which then resets the backoff.
  initSucceeds = true; runFor(5200);
  assert(pn532Ready && pn532RetryStep == 0);
  assert(workerHeartbeatAt.load() + 1000 > millis());

  // 4. Two odd faults in a row are tolerated without touching the PN532.
  using F = SafePn532::Failure;
  transport = {F::Timeout, F::BadFrame, F::None, F::Timeout, F::Timeout, F::None};
  polls = 0; initTimes.clear(); runFor(2000);
  assert(pn532Ready && readerFailures == 0 && polls > 6 && initTimes.empty());

  // 5. A blip: the module stops acknowledging (power lost while moving the
  //    reader). One NACK is enough; it is re-woken at once while the reader
  //    keeps reporting ready and the badge on it stays the same presentation.
  tag.present = true;
  transport = {F::NoAck};
  const uint32_t blipAt = millis();
  remainingIterations = 1;
  try { runNfcPollTask(nullptr); } catch (Stop) {}
  assert(pn532Recovering && !pn532Ready && reportsReady() && tag.present);
  runFor(500);
  assert(initTimes.size() == 1 && initTimes[0] - blipAt < 250);
  assert(pn532Ready && !pn532Recovering && pn532Recoveries == 1 && pn532Disconnects == 0);
  assert(tag.present && reportsReady());

  // 6. A PN532 that restarted (it forgot its scan setting) is re-woken too.
  initTimes.clear(); transport = {F::SettingsLost}; runFor(500);
  assert(initTimes.size() == 1 && pn532Ready && pn532Recoveries == 2);

  // 7. Three ordinary faults in a row also start the ride-through.
  initTimes.clear(); transport = {F::Timeout, F::Timeout, F::Timeout};
  const uint32_t faultsStart = millis();
  runFor(1500);
  assert(initTimes.size() == 1 && pn532Ready && pn532Recoveries == 3);
  assert(initTimes[0] - faultsStart < 3 * 180 + 200);

  // 8. An outage longer than the ride-through: still ready for 5 s, a queued
  //    write waits, then it is a fault and the badge is forgotten.
  initSucceeds = false; initFailure = ReaderFault::NoResponse; initTimes.clear();
  transport = {F::NoAck};
  const uint32_t outageAt = millis();
  runFor(200);
  writeQueued = true;
  while (millis() - outageAt < kPn532RideThroughMs - 100) {
    runFor(100);
    assert(reportsReady() && tag.present && writeQueued);
  }
  // Re-woken at least every 250 ms (plus one scan) while riding through.
  assert(initTimes.size() >= 15);
  runFor(400);
  assert(!pn532Recovering && !reportsReady() && !tag.present && !tag.writable);
  assert(pn532Disconnects == 1 && lastPn532DisconnectAt >= outageAt);
  assert(readerFault.load() == ReaderFault::NoResponse && !lastOk);
  assert(!writeQueued && failedWrites == 2);

  // 9. A transport failure with no more specific cause is reported as such.
  initSucceeds = true; runFor(5200); assert(pn532Ready);
  initSucceeds = false; initFailure = ReaderFault::None;
  transport = {F::NoAck}; runFor(5600);
  assert(readerFault.load() == ReaderFault::TransportLost && pn532Disconnects == 2);

  // 10. With the module unpowered, the wires are watched every 100 ms and
  //     the PN532 is started 100 ms after its pull-ups return, not at the
  //     next 5 s backoff step.
  initFailure = ReaderFault::NoPower; wiresConnected = false;
  runFor(10000);
  assert(readerFault.load() == ReaderFault::NoPower && !pn532Ready);
  probes = 0; initTimes.clear(); runFor(1000);
  assert(probes >= 8);
  initSucceeds = true; wiresConnected = true;
  const uint32_t poweredAt = millis();
  runFor(400);
  assert(pn532Ready && initTimes.size() == 1);
  assert(initTimes[0] - poweredAt <= kWiringWatchMs + kPn532PowerUpMs + 200);

  // 11. An untrusted probe is never used; the backoff still starts it.
  pn532Ready = false; initSucceeds = false; readerFault = ReaderFault::NoPower;
  wiringProbe.trusted = false; probes = 0; runFor(3000);
  assert(probes == 0);
  initSucceeds = true; runFor(5200);
  assert(pn532Ready);

  // 12. A requested reset-pin self-test runs on the NFC task, once.
  pn532ResetTestRequested = true;
  runFor(400);
  assert(resetTests == 1 && !pn532ResetTestRequested);

  // 13. Every pass of the NFC task feeds its watchdog.
  assert(watchdogAdds > 0 && watchdogResets >= watchdogAdds);

  puts("PASS reader faults: backoff capped at 5 s, 5 s ride-through on NACK/restart/3 faults keeps "
       "ready, tap and writes; longer outage is a fault; wire watch restarts within 200 ms");
}
