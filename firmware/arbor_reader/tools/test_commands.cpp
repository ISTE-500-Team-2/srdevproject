// The sketch's real controller code, extracted by test_firmware.py from
// "Hostname and DNS domain" through handleControllerOta: link-key
// provisioning, HMAC signing (protocol 1 and 2), the protocol latch, sealed
// UIDs, signed commands, maintenance, deferred restart and signed OTA. It runs
// with the real ArduinoJson, LED state machine and OTA stream, a portable
// HMAC-SHA256, and a fake ESP-IDF HTTP server and OTA flash.
#include "fake_idf.h"
#include <ArduinoJson.h>
#include "../board_profile.h"
#include "../status_leds.h"
#include "../controller_commands.h"
#include "../link_protocol.h"
#include "../ota_update.h"
#include <mbedtls/md.h>

#define ARBOR_ACCESS_CONTROLLER 1
constexpr char kAppVersion[] = "1.9.0-test";
constexpr char kPreferencesNamespace[] = "fieldnote";
constexpr char kHostnameKey[] = "host";
constexpr char kDomainKey[] = "domain";
constexpr char kProtocolKey[] = "proto";
constexpr char kBootCountKey[] = "boots";
constexpr char kDefaultDomain[] = "device.rit.edu";
constexpr bool kDirectTransport = false;
constexpr bool kNfcDisabledForWiringTest = false;
constexpr int8_t kPn532PowerPin = -1;
#ifndef TEST_RESET_PIN
#define TEST_RESET_PIN 32
#endif
constexpr int8_t kPn532ResetPin = TEST_RESET_PIN;
std::atomic<bool> pn532ResetTestRequested{false};
std::atomic<uint16_t> pn532ResetTestHoldMs{20};
constexpr size_t kMaxControllerBodyBytes = 384;
constexpr uint8_t kAccessRedPin = 25, kAccessYellowPin = 26, kAccessGreenPin = 27;

uint8_t controllerLinkKey[32] = {0};
bool controllerLinkKeyReady = false;
bool protocolV2Latched = false;
uint32_t linkGeneration = 0;
uint32_t controllerNetworkCounter = 0;
bool controllerAcceptedSinceBoot = false;
bool statusLedTaskRunning = true, wifiIndicatorIssue = false, nfcTaskStartFailed = false;
bool controllerSeen = false, controllerReady = false, lastLedSystemIssue = false;
uint32_t controllerLastSeenAt = 0, accessScanId = 0, pn532InitAttempts = 1;
String accessUid;
char accessSession[9] = "ffffffff";
arbor::StatusLeds accessLeds;
arbor::LedOutput lastLedOutput = {true, false, false};
arbor::DeferredRestart pendingRestart;
arbor::MaintenanceWindow maintenance;
arbor::OtaHealth otaHealth(false);
bool otaInProgress = false;
String otaLastResult = "none";
String deviceHostname = "nfc-reader", deviceDomain = "device.rit.edu";
esp_reset_reason_t resetReason = ESP_RST_TASK_WDT;
uint32_t bootCount = 0;
bool crashDumpPresent = true;
String crashTask = "nfc-poll";
uint32_t crashPc = 0x400d1234;
uint32_t crashBoot = 7;
std::atomic<bool> pn532Ready{true};
std::atomic<bool> pn532Recovering{false};
std::atomic<uint32_t> workerHeartbeatAt{0};
void *nfcPollTaskHandle = &stateMutex;
enum class ReaderFault : uint8_t { None, Starting, SdaLow, SclLow, NoResponse, ConfigRejected, TransportLost, HeldInReset,
                                   NoPower, SdaOpen, SclOpen, I2cOpen };
std::atomic<ReaderFault> readerFault{ReaderFault::None};
bool readerOk = true;
bool readerHealthy() { return readerOk; }
struct { String uid; bool present = false; } tag;
enum class WriteState : uint8_t { Idle, Queued, Running, Done, Failed };
struct { WriteState state = WriteState::Idle; } writeJob;

#include "controller_block.inc"
#include "restart_block.inc"

// ---- helpers ----------------------------------------------------------------
uint8_t key[32];
std::string hmac(const std::string &input, const uint8_t *k = key) {
  uint8_t digest[32];
  mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), k, 32,
                  reinterpret_cast<const uint8_t *>(input.data()), input.size(), digest);
  return arbor::toHex(digest, 32);
}
std::string hexKey(const uint8_t *k) { return arbor::toHex(k, 32); }
std::string session() { return accessSession; }
uint32_t counter = 0;

enum class Sign { V1, V2, None, V2WrongPath, V2Forged };
httpd_req_t post(const std::string &body, Sign sign = Sign::V2,
                 const std::string &path = "/api/controller/command") {
  httpd_req_t req;
  req.setBody(body);
  if (sign == Sign::V1) req.headers["x-arbor-signature"] = hmac(body);
  if (sign == Sign::V2) req.headers["x-arbor-signature-v2"] = hmac(arbor::v2RequestInput("POST", path.c_str(), body));
  if (sign == Sign::V2WrongPath) req.headers["x-arbor-signature-v2"] = hmac(arbor::v2RequestInput("POST", "/api/controller/ota", body));
  if (sign == Sign::V2Forged) {
    uint8_t other[32] = {9};
    req.headers["x-arbor-signature-v2"] = hmac(arbor::v2RequestInput("POST", path.c_str(), body), other);
  }
  if (path == "/api/controller/ota") handleControllerOta(&req);
  else handleNetworkController(&req);
  return req;
}
JsonDocument json(const httpd_req_t &req) {
  JsonDocument document;
  assert(!deserializeJson(document, req.body));
  return document;
}
int code(const httpd_req_t &req) { return std::stoi(req.status.substr(0, 3)); }
std::string message(const char *type, const std::string &extra = "") {
  return std::string(R"({"type":")") + type + R"(","session":")" + session() + R"(","counter":)" +
         std::to_string(++counter) + extra + "}";
}
// Every reply is signed for its own path, and with protocol 1 for read-only
// protocol-1 clients (the gateway console), latched or not.
void checkReplySignature(const httpd_req_t &req, const char *path) {
  assert(req.header("X-Arbor-Signature-V2") == hmac(arbor::v2ResponseInput(path, req.body)));
  assert(req.header("X-Arbor-Signature") == hmac(req.body));
}
httpd_req_t getState() {
  httpd_req_t req;
  handleControllerState(&req);
  return req;
}

std::vector<uint8_t> image(uint16_t chip, size_t size) {
  std::vector<uint8_t> bytes(size);
  for (size_t i = 0; i < size; ++i) bytes[i] = static_cast<uint8_t>(i * 13 + 1);
  bytes[0] = 0xE9;
  bytes[12] = static_cast<uint8_t>(chip);
  bytes[13] = static_cast<uint8_t>(chip >> 8);
  return bytes;
}
std::string sha256Hex(const std::vector<uint8_t> &bytes) {
  arbor::Sha256 hash;
  uint8_t out[32];
  hash.start(); hash.update(bytes.data(), bytes.size()); hash.finish(out);
  return arbor::toHex(out, 32);
}
struct OtaRequest {
  std::string board = "big";
  std::string sha;
  uint32_t size = 0;
  int64_t counterValue = -1;
  std::string sessionValue;
  Sign sign = Sign::V2;
  size_t lengthDelta = 0;
};
httpd_req_t otaPost(const std::vector<uint8_t> &bytes, OtaRequest options = {}, size_t fragment = SIZE_MAX,
                    int timeouts = 0) {
  const uint32_t value = options.counterValue >= 0 ? static_cast<uint32_t>(options.counterValue) : ++counter;
  const std::string manifest = std::string(R"({"type":"ota","session":")") +
      (options.sessionValue.empty() ? session() : options.sessionValue) + R"(","counter":)" +
      std::to_string(value) + R"(,"size":)" + std::to_string(options.size ? options.size : bytes.size()) +
      R"(,"board":")" + options.board + R"(","version":"1.9.1","sha256":")" +
      (options.sha.empty() ? sha256Hex(bytes) : options.sha) + "\"}";
  httpd_req_t req;
  req.setBody(manifest + "\n" + std::string(bytes.begin(), bytes.end()));
  req.content_len += options.lengthDelta;
  req.maxRecv = fragment;
  req.timeouts = timeouts;
  if (options.sign == Sign::V2) {
    req.headers["x-arbor-signature-v2"] = hmac(arbor::v2RequestInput("POST", "/api/controller/ota", manifest));
  } else if (options.sign == Sign::V1) {
    req.headers["x-arbor-signature"] = hmac(manifest);
  }
  ota.reset();
  handleControllerOta(&req);
  return req;
}

int main() {
  for (int i = 0; i < 32; ++i) key[i] = static_cast<uint8_t>(i);
  testClock = 5000;

  // No key yet: every controller route refuses, unsigned.
  {
    httpd_req_t state = getState();
    assert(code(state) == 503 && json(state)["error"] == "CONTROLLER_KEY_REQUIRED");
    assert(state.header("X-Arbor-Signature-V2").empty());
  }

  // Identity: board defaults, then a saved hostname; invalid names refused.
  loadDeviceIdentity();
  assert(deviceHostname == "nfc-reader" && deviceDomain == "device.rit.edu" && bootCount == 1);
  loadDeviceIdentity();
  assert(bootCount == 2);
  handleControllerLine(R"({"type":"set_hostname","hostname":"Bad_Name"})");
  assert(Serial.lines.back().find("\"configured\":false") != std::string::npos && !pendingRestart.pending());
  handleControllerLine(R"({"type":"set_hostname","hostname":"nfc-reader-2"})");
  assert(Serial.lines.back().find("\"configured\":true") != std::string::npos);
  assert(Serial.lines.back().find("\"restarting\":true") != std::string::npos && pendingRestart.pending());
  pendingRestart = arbor::DeferredRestart();
  loadDeviceIdentity();
  assert(deviceHostname == "nfc-reader-2" && deviceDomain == "device.rit.edu");
  handleControllerLine(R"({"type":"set_hostname","hostname":"nfc-reader","domain":"lab.example"})");
  loadDeviceIdentity();
  assert(deviceHostname == "nfc-reader" && deviceDomain == "lab.example");
  handleControllerLine(R"({"type":"set_hostname","hostname":"nfc-reader","domain":"device.rit.edu"})");
  loadDeviceIdentity();
  pendingRestart = arbor::DeferredRestart();

  // Provision the link key over USB serial.
  handleControllerLine((R"({"type":"provision_controller_key","key":")" + hexKey(key) + "\"}").c_str());
  assert(Serial.lines.back().find("\"configured\":true") != std::string::npos);
  assert(controllerLinkKeyReady && !protocolV2Latched && session() == "0123abcd");
  handleControllerLine(R"({"type":"hello"})");
  assert(Serial.lines.back().find("\"board\":\"big\"") != std::string::npos);

  // Protocol 1 still works for an existing controller: the state carries the
  // UID in clear and sealed, signed both ways.
  accessScanId = 9;
  accessUid = "04:53:D2:95:22:02:89";
  {
    httpd_req_t state = getState();
    assert(code(state) == 200);
    checkReplySignature(state, "/api/controller/state");
    JsonDocument body = json(state);
    assert(body["uid"] == "04:53:D2:95:22:02:89");
    assert(body["uid_sealed"] == "f1668bda267627b67d9a383e96510e29474b7b84");  // Python vector.
    assert(body["protocol"] == 2 && body["protocol_latched"] == false);
    assert(body["ip"] == "129.21.41.118" && body["device"]["hostname"] == "nfc-reader");
    assert(body["device"]["board"] == "big" && body["device"]["reset_reason"] == "task_watchdog");
    assert(body["device"]["last_crash"]["task"] == "nfc-poll" && body["device"]["last_crash"]["boot"] == 7);
    assert(body["device"]["ota"]["slot"] == "app0");
    assert(body["reader_fault"] == "none" && body["needs_power_cycle"] == false);
    JsonArray commands = body["commands"].as<JsonArray>();
    assert(commands.size() == 4 && commands[2] == "maintenance" && commands[3] == "reset_nfc");
  }
  {
    httpd_req_t reply = post(message("controller_status", R"(,"ready":true)"), Sign::V1);
    assert(code(reply) == 200 && json(reply)["accepted"] == true && !protocolV2Latched);
    checkReplySignature(reply, "/api/controller/command");
    assert(controllerAcceptedSinceBoot);
  }

  // Bad signatures never act and never consume a counter.
  const uint32_t before = controllerNetworkCounter;
  assert(code(post(message("identify"), Sign::None)) == 401);
  assert(code(post(message("identify"), Sign::V2Forged)) == 401);
  assert(code(post(message("identify"), Sign::V2WrongPath)) == 401);
  assert(controllerNetworkCounter == before && !accessLeds.identifying(testClock));
  // A signed reply is not a valid request (protocol 2 binds the direction).
  {
    httpd_req_t state = getState();
    httpd_req_t replayed;
    replayed.setBody(state.body);
    replayed.headers["x-arbor-signature-v2"] = state.header("X-Arbor-Signature-V2");
    handleNetworkController(&replayed);
    assert(code(replayed) == 401);
  }

  // Admin commands and OTA over protocol 2 do not latch: an old controller
  // may still be running on protocol 1.
  assert(json(post(message("identify")))["accepted"] == true && !protocolV2Latched);
  assert(json(post(message("maintenance", R"(,"minutes":0)")))["accepted"] == true && !protocolV2Latched);
  {
    httpd_req_t busy;
    writeJob.state = WriteState::Running;
    const std::string manifest = std::string(R"({"type":"ota","session":")") + session() + R"(","counter":)" +
        std::to_string(++counter) + R"(,"size":100,"board":"big","version":"x","sha256":")" + std::string(64, 'a') + "\"}";
    busy.setBody(manifest + "\n" + std::string(100, 'x'));
    busy.headers["x-arbor-signature-v2"] = hmac(arbor::v2RequestInput("POST", "/api/controller/ota", manifest));
    handleControllerOta(&busy);
    writeJob.state = WriteState::Idle;
    assert(code(busy) == 409 && json(busy)["error"] == "BUSY" && !protocolV2Latched);
  }
  assert(json(post(message("controller_status", R"(,"ready":true)"), Sign::V1))["accepted"] == true);
  delay(10000);  // Let the identify pattern finish.

  // The first fresh protocol-2 heartbeat latches protocol 2, persistently.
  {
    httpd_req_t reply = post(message("controller_status", R"(,"ready":true)"));
    assert(code(reply) == 200 && json(reply)["accepted"] == true);
    assert(protocolV2Latched && nvs.values["proto"] == std::string(1, '\x02'));
    checkReplySignature(reply, "/api/controller/command");
    assert(Serial.saw("CONTROLLER_PROTOCOL=2"));
  }
  // After the latch: protocol 1 is refused, the clear UID is gone.
  assert(code(post(message("controller_status", R"(,"ready":true)"), Sign::V1)) == 401);
  {
    httpd_req_t state = getState();
    checkReplySignature(state, "/api/controller/state");
    JsonDocument body = json(state);
    assert(body["uid"].isNull() && body["uid_sealed"] == "f1668bda267627b67d9a383e96510e29474b7b84");
    assert(body["protocol_latched"] == true);
  }
  // A replayed protocol-2 message is stale.
  {
    const std::string once = message("identify");
    assert(code(post(once)) == 200 && json(post(once))["error"] == "STALE_MESSAGE");
  }
  // Wrong session.
  {
    httpd_req_t reply = post(R"({"type":"identify","session":"ffffffff","counter":)" + std::to_string(++counter) + "}");
    assert(code(reply) == 409);
  }

  // Maintenance window: 1-30 minutes, or 0 to close.
  {
    httpd_req_t reply = post(message("maintenance", R"(,"minutes":10)"));
    assert(json(reply)["accepted"] == true && json(reply)["command"] == "maintenance");
    assert(maintenance.active(testClock) && json(getState())["maintenance_ms"] == 600000);
    assert(json(post(message("maintenance", R"(,"minutes":31)")))["accepted"] == false);
    assert(json(post(message("maintenance", R"(,"minutes":"5")")))["accepted"] == false);
    assert(maintenance.active(testClock));
    assert(json(post(message("maintenance", R"(,"minutes":0)")))["accepted"] == true);
    assert(!maintenance.active(testClock));
  }

  // Identify, decisions and restart behave as in 1.8.1.
  assert(json(post(message("identify")))["accepted"] == true && accessLeds.identifying(testClock));
  delay(10000);
  assert(json(post(message("controller_status", R"(,"ready":true)")))["accepted"] == true);
  accessLeds.beginScan(9, testClock);
  {
    const std::string decision = message("access_decision",
        R"(,"scan_id":9,"decision":"approved","grant_ms":2000,"valid_until_ms":)" + std::to_string(testClock + 2000));
    assert(json(post(decision))["accepted"] == true && accessLeds.tick(testClock + 10, false).green);
  }
  writeJob.state = WriteState::Running;
  assert(json(post(message("restart")))["accepted"] == false && !pendingRestart.pending());
  writeJob.state = WriteState::Done;
  otaInProgress = true;
  assert(json(post(message("restart")))["accepted"] == false && !pendingRestart.pending());
  otaInProgress = false;

  // The reset-pin self-test: queued for the NFC task by a signed command or
  // over USB, refused while a write or an update is running.
  if (kPn532ResetPin < 0) {
    assert(json(post(message("reset_nfc")))["accepted"] == false && !pn532ResetTestRequested);
    handleControllerLine(R"({"type":"test_pn532_reset"})");
    assert(!pn532ResetTestRequested && Serial.saw("PN532_RESET_TEST unavailable=no_reset_pin"));
  }
  if (kPn532ResetPin >= 0) {
  assert(json(post(message("reset_nfc")))["accepted"] == true && pn532ResetTestRequested);
  pn532ResetTestRequested = false;
  writeJob.state = WriteState::Running;
  assert(json(post(message("reset_nfc")))["accepted"] == false && !pn532ResetTestRequested);
  writeJob.state = WriteState::Done;
  otaInProgress = true;
  assert(json(post(message("reset_nfc")))["accepted"] == false && !pn532ResetTestRequested);
  otaInProgress = false;
  handleControllerLine(R"({"type":"test_pn532_reset"})");
  assert(pn532ResetTestRequested && pn532ResetTestHoldMs == 20);
  pn532ResetTestRequested = false;
  handleControllerLine(R"({"type":"test_pn532_reset","hold_ms":3000})");
  assert(pn532ResetTestHoldMs == 3000);
  handleControllerLine(R"({"type":"test_pn532_reset","hold_ms":60000})");
  assert(pn532ResetTestHoldMs == 5000);
  pn532ResetTestRequested = false;
  }

  // Reader fault reporting (this test build has the reset pin wired).
  readerFault = ReaderFault::SclLow;
  pn532Ready = false;
  readerOk = false;
  {
    JsonDocument body = json(getState());
    // Without a reset (or power) pin only a person can clear it.
    assert(body["reader_fault"] == "scl_held_low" && body["reader_ready"] == false);
    assert(body["needs_power_cycle"] == (kPn532ResetPin < 0));
  }
  // Initialized but the NFC task stopped reporting: a stalled worker.
  readerFault = ReaderFault::None;
  pn532Ready = true;
  assert(json(getState())["reader_fault"] == "worker_stalled");
  readerOk = true;
  assert(json(getState())["reader_fault"] == "none");

  // ---- OTA ------------------------------------------------------------------
  const auto good = image(0x0000, 20000);
  // Fragmented delivery with receive timeouts in between still installs.
  {
    httpd_req_t reply = otaPost(good, {}, 700, 2);
    assert(code(reply) == 200);
    checkReplySignature(reply, "/api/controller/ota");
    JsonDocument body = json(reply);
    assert(body["ok"] == true && body["slot"] == "app1" && body["version"] == "1.9.1");
    assert(ota.flash == good && ota.ended && !ota.aborted && ota.boot == &app1Partition);
    assert(otaLastResult == "installed" && !otaInProgress && pendingRestart.pending());
    assert(Serial.saw("OTA_BEGIN version=1.9.1"));
    const uint32_t ackedAt = testClock;
    testClock = ackedAt + arbor::DeferredRestart::kDelayMs;
    serviceRestart();
    assert(restarts == 1);
    pendingRestart = arbor::DeferredRestart();
  }
  // Each of these is refused before anything is activated.
  auto refused = [&](httpd_req_t reply, int status, const char *error) {
    assert(code(reply) == status);
    assert(json(reply)["ok"] == false && json(reply)["error"] == error);
    assert(ota.boot == nullptr && !pendingRestart.pending() && !otaInProgress);
  };
  { OtaRequest o; o.sign = Sign::V1; refused(otaPost(good, o), 401, "INVALID_SIGNATURE"); }
  { OtaRequest o; o.sign = Sign::None; refused(otaPost(good, o), 401, "INVALID_SIGNATURE"); }
  { OtaRequest o; o.board = "mini"; refused(otaPost(good, o), 400, "WRONG_BOARD"); assert(!ota.begun); }
  { OtaRequest o; o.lengthDelta = 1; refused(otaPost(good, o), 400, "SIZE_MISMATCH"); assert(!ota.begun); }
  { OtaRequest o; o.counterValue = 1; refused(otaPost(good, o), 409, "STALE_MESSAGE"); }
  { OtaRequest o; o.sessionValue = "ffffffff"; refused(otaPost(good, o), 409, "STALE_MESSAGE"); }
  { OtaRequest o; o.sha = std::string(64, '0'); refused(otaPost(good, o), 400, "DIGEST_MISMATCH"); assert(ota.aborted && !ota.ended); }
  refused(otaPost(image(0x0005, 20000)), 400, "WRONG_CHIP");
  assert(ota.flash.empty());
  {
    auto truncated = good;
    truncated.resize(good.size() - 100);
    OtaRequest o;
    o.size = good.size();
    o.sha = sha256Hex(good);
    o.lengthDelta = 100;  // Claims the full length; the client stops early.
    refused(otaPost(truncated, o), 400, "BODY_INCOMPLETE");
    assert(ota.aborted);
  }
  {
    httpd_req_t req;
    req.setBody("{\"type\":\"ota\"" + std::string(500, ' '));
    req.headers["x-arbor-signature-v2"] = std::string(64, 'a');
    handleControllerOta(&req);
    assert(code(req) == 400 && json(req)["error"] == "INVALID_MANIFEST");
  }
  writeJob.state = WriteState::Queued;
  refused(otaPost(good), 409, "BUSY");
  writeJob.state = WriteState::Idle;
  otaHealth = arbor::OtaHealth(true);  // The running image is not verified yet.
  refused(otaPost(good), 409, "BUSY");
  otaHealth = arbor::OtaHealth(false);
  ota.reset();
  ota.endOk = false;
  {
    httpd_req_t req;
    const std::string manifest = std::string(R"({"type":"ota","session":")") + session() + R"(","counter":)" +
        std::to_string(++counter) + R"(,"size":)" + std::to_string(good.size()) +
        R"(,"board":"big","version":"1.9.1","sha256":")" + sha256Hex(good) + "\"}";
    req.setBody(manifest + "\n" + std::string(good.begin(), good.end()));
    req.headers["x-arbor-signature-v2"] = hmac(arbor::v2RequestInput("POST", "/api/controller/ota", manifest));
    handleControllerOta(&req);
    assert(code(req) == 400 && json(req)["error"] == "IMAGE_INVALID" && ota.boot == nullptr);
    assert(otaLastResult == "IMAGE_INVALID");
  }

  // A message verified under the previous pairing cannot latch the new one.
  {
    const uint32_t before = currentLinkGeneration();
    handleControllerLine((R"({"type":"provision_controller_key","key":")" + hexKey(key) + "\"}").c_str());
    assert(!protocolV2Latched && currentLinkGeneration() == before + 1);
    latchProtocolV2(before);
    assert(!protocolV2Latched && nvs.values.count("proto") == 0);
    latchProtocolV2(before + 1);
    assert(protocolV2Latched && nvs.values.count("proto") == 1);
  }

  // Re-pairing over USB clears the latch: protocol 1 works again.
  uint8_t newKey[32];
  for (int i = 0; i < 32; ++i) newKey[i] = static_cast<uint8_t>(0xA0 + i);
  handleControllerLine((R"({"type":"provision_controller_key","key":")" + hexKey(newKey) + "\"}").c_str());
  memcpy(key, newKey, 32);
  counter = 0;
  assert(!protocolV2Latched && nvs.values.count("proto") == 0 && !maintenance.active(testClock));
  assert(json(post(message("controller_status", R"(,"ready":true)"), Sign::V1))["accepted"] == true);
  handleControllerLine(R"({"type":"provision_controller_key","key":"zz"})");
  assert(Serial.lines.back().find("\"configured\":false") != std::string::npos);

  puts("PASS controller: key/hostname provisioning, v1->v2 latch, sealed UID, signed commands, maintenance, faults, signed OTA");
}
