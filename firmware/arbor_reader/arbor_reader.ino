#include <Arduino.h>
#if !ARBOR_BOARD_OBSIDIAN
#include <Adafruit_PN532.h>
#endif
#include <atomic>
#include <ArduinoJson.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <esp_http_server.h>
#include <esp_core_dump.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <esp_task_wdt.h>
#include <memory>
#include <new>
#include <WiFi.h>
#include <time.h>
// How each reader reaches its controller:
//   big, obsidian - the Pi's wifi_controller calls the reader (/api/controller/*).
//   mini          - the reader polls the Pi's multi-reader TLS gateway
//                   (arbor-reader-network, https://arbor.device.rit.edu:18443/v1/poll),
//                   as its 1.7.1-c3-checkin build did.
#ifndef ARBOR_DIRECT_TRANSPORT
#if CONFIG_IDF_TARGET_ESP32C3 && !ARBOR_BOARD_OBSIDIAN
#define ARBOR_DIRECT_TRANSPORT 1
#else
#define ARBOR_DIRECT_TRANSPORT 0
#endif
#endif
#if ARBOR_DIRECT_TRANSPORT
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include "direct_trust.h"
#endif
#include <Wire.h>
#include <math.h>
#include <mbedtls/md.h>
#include <soc/soc_caps.h>
#include <soc/gpio_reg.h>
#if SOC_TEMP_SENSOR_SUPPORTED
#include <driver/temperature_sensor.h>
#endif
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include "board_profile.h"
#include "web_ui.h"
#include "status_leds.h"
#include "controller_commands.h"
#include "link_protocol.h"
#include "ota_update.h"
#include "safe_pn532.h"
#if ARBOR_BOARD_OBSIDIAN
#include "pn7160_reader.h"
#include "obsidian_policy.h"
#include "obsidian_hw.h"
#endif

#define ARBOR_ACCESS_CONTROLLER (!(CONFIG_IDF_TARGET_ESP32C3 && ARBOR_C3_LED_WIRING_TEST))

// Rollback is enabled in the bootloader. Arduino marks a new image valid at
// boot unless this returns true; the sketch decides instead (OtaHealth).
extern "C" bool verifyRollbackLater() { return true; }

namespace {

constexpr char kAppVersion[] = "1.9.1";
// The NVS namespace keeps its original name so saved Wi-Fi credentials and
// the controller link key survive every upgrade. Do not rename it.
constexpr char kPreferencesNamespace[] = "fieldnote";
constexpr char kWifiCredentialsKey[] = "wifi";
constexpr char kHostnameKey[] = "host";
constexpr char kDomainKey[] = "domain";
constexpr char kProtocolKey[] = "proto";
constexpr char kBootCountKey[] = "boots";
// RIT device names live under device.rit.edu (the Host check accepts <hostname>.<domain>).
constexpr char kDefaultDomain[] = "device.rit.edu";
constexpr uint32_t kWifiCredentialsMagic = 0x464E5746;
constexpr uint8_t kWifiCredentialsVersion = 1;
constexpr uint8_t kAccessRedPin = arbor::kBoard.red;
constexpr uint8_t kAccessYellowPin = arbor::kBoard.yellow;
constexpr uint8_t kAccessGreenPin = arbor::kBoard.green;
constexpr uint8_t kSdaPin = arbor::kBoard.sda;
constexpr uint8_t kSclPin = arbor::kBoard.scl;
constexpr int8_t kPn532PowerPin = arbor::kBoard.pn532PowerPin;
constexpr int8_t kPn532ResetPin = arbor::kBoard.pn532ResetPin;
#if CONFIG_IDF_TARGET_ESP32C3 && ARBOR_C3_LED_WIRING_TEST
constexpr uint8_t kStartupHighPins[] = {5, 6, 7};
constexpr bool kNfcDisabledForWiringTest = true;
#else
constexpr bool kNfcDisabledForWiringTest = false;
#endif
constexpr uint8_t kPn532Address = 0x24;
constexpr uint8_t kUnusedPin = 0xFF;
constexpr uint8_t kClassicFirstBlock = 4;
constexpr uint8_t kClassicDataBlockCount = 3;
constexpr uint8_t kType2FirstPage = 4;
constexpr uint8_t kType2LastPage = 15;
constexpr size_t kSafeMemoryBytes = 48;
constexpr size_t kMaxValueBytes = 36;
constexpr unsigned long kTagPresentWindowMs = 1300;
constexpr unsigned long kFullReadIntervalMs = 1800;
constexpr unsigned long kScanIntervalMs = 180;
// A reader that fails to start is retried after 1, 2, 3, then every 5 s. A
// failed attempt on an idle bus costs well under a second, so a loose wire
// that makes contact again is picked up within 5 s.
constexpr unsigned long kPn532RetryDelaysMs[] = {1000, 2000, 3000, 5000};
// A running PN532 that drops out (its supply blips when the reader is moved,
// a loose wire lets go) is re-woken while the reader keeps reporting ready
// for this long. Only a longer outage is shown as a fault.
constexpr unsigned long kPn532RideThroughMs = 5000;
// While the PN532 is down, re-wake attempts are at least this far apart.
constexpr unsigned long kRecoveryAttemptMs = 250;
// After a wire or power fault, the module's pull-ups are checked this often;
// once they are back, the PN532 gets kPn532PowerUpMs to start before its
// wake-up (waking it mid-start-up can leave it holding the clock).
constexpr unsigned long kWiringWatchMs = 100;
constexpr unsigned long kPn532PowerUpMs = 100;
// Consecutive PN532 transport faults that mark a running reader as down.
constexpr uint8_t kReaderFailureLimit = 3;
// The NFC task's heartbeat; a stalled task stops reporting the reader ready.
constexpr unsigned long kWorkerStallMs = 15000;
constexpr unsigned long kTemperatureSampleIntervalMs = 10000;
constexpr unsigned long kWifiConnectTimeoutMs = 30000;
constexpr uint16_t kTagScanTimeoutMs = 1000;
// Never shorter than the PN532's clock stretch: see safe_pn532.h.
constexpr uint16_t kRuntimeI2cTimeoutMs = SafePn532::kTransactionTimeoutMs;
constexpr uint8_t kPassiveActivationRetries = 0x05;
// HTTP runs on ESP-IDF's server task. It waits on all sockets at once, so an
// idle or slow browser connection can no longer delay the controller's
// heartbeat. A new connection evicts the least recently used idle one.
constexpr uint16_t kHttpMaxSockets = 8;
constexpr uint16_t kHttpRecvTimeoutS = 1;
constexpr uint16_t kHttpSendTimeoutS = 3;
constexpr size_t kMaxWriteBodyBytes = 512;
constexpr size_t kMaxControllerBodyBytes = 384;

const uint8_t kClassicDefaultKey[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
const uint8_t kRecordMagic[8] = {'N', 'F', 'C', 'W', 'E', 'B', '0', '1'};

struct StoredWifiCredentials {
  uint32_t magic = kWifiCredentialsMagic;
  uint8_t version = kWifiCredentialsVersion;
  char ssid[33] = {0};
  char password[65] = {0};
};

#if ARBOR_BOARD_OBSIDIAN
// OBSIDIAN: the PN7160 (NCI) behind SafePn532's interface, so the shared
// scan, write and recovery code below runs unchanged. See pn7160_reader.h.
Pn7160Reader pn532(Wire);
#else
// Adafruit_PN532 performs only the cold-start wake-up proven on this board.
// Every runtime command goes through SafePn532, which validates frames,
// checksums and UID lengths, and tells "no tag" apart from a bus/reader fault.
Adafruit_PN532 pn532Wake(kUnusedPin, kUnusedPin, &Wire);
SafePn532 pn532(Wire);
#endif
httpd_handle_t httpServer = nullptr;
SemaphoreHandle_t stateMutex = nullptr;
TaskHandle_t nfcPollTaskHandle = nullptr;

struct TagSnapshot {
  bool present = false;
  bool writable = false;
  String uid;
  String family;
  String dataKind = "none";
  String data;
  String rawHex;
  String message = "No tag scanned yet.";
  uint8_t uidBytes[10] = {0};
  uint8_t uidLength = 0;
  uint32_t sequence = 0;
  unsigned long lastSeenAt = 0;
  unsigned long lastFullReadAt = 0;
};

TagSnapshot tag;
std::atomic<bool> pn532Ready{false};
// Set while a PN532 that was running is being re-woken (see kPn532RideThroughMs).
std::atomic<bool> pn532Recovering{false};
std::atomic<uint32_t> pn532RecoveringSince{0};
std::atomic<uint32_t> workerHeartbeatAt{0};
uint8_t readerFailures = 0;
uint8_t pn532RetryStep = 0;
uint32_t pn532RetryDelayMs = kPn532RetryDelaysMs[0];
uint32_t nextPn532AttemptAt = 0;

// Ready means initialized (or riding through a short PN532 drop-out), and
// the NFC task is still running its loop.
bool readerHealthy() {
  const bool ridingThrough = pn532Recovering.load() &&
      millis() - pn532RecoveringSince.load() < kPn532RideThroughMs;
  return (pn532Ready.load() || ridingThrough) && nfcPollTaskHandle != nullptr &&
         millis() - workerHeartbeatAt.load() < kWorkerStallMs;
}
uint32_t pn532Version = 0;
bool sdaIdleHigh = false;
bool sclIdleHigh = false;
uint8_t pn532AddressError = 0xFF;
unsigned long lastPn532AttemptAt = 0;
uint32_t pn532InitAttempts = 0;
uint32_t statusRequests = 0;
float chipTemperatureC = NAN;
unsigned long temperatureSampledAt = 0;
bool temperatureSampled = false;
#if SOC_TEMP_SENSOR_SUPPORTED
temperature_sensor_handle_t chipTemperatureSensor = nullptr;
#endif
uint32_t scanAttempts = 0;
uint32_t scanSuccesses = 0;
bool scanInProgress = false;
unsigned long currentScanStartedAt = 0;
unsigned long lastScanAt = 0;
unsigned long lastScanDurationMs = 0;
unsigned long lastScanSuccessAt = 0;
bool operationHasResult = false;
bool operationOk = true;
String operationMessage = "Starting the reader.";

// Tag writes run on the NFC task, which owns the PN532. The HTTP handler only
// validates and queues one job, so a slow write never blocks other requests.
enum class WriteState : uint8_t { Idle, Queued, Running, Done, Failed };
struct WriteJob {
  WriteState state = WriteState::Idle;
  uint32_t id = 0;
  String uid;
  String kind;
  String value;
};
WriteJob writeJob;  // Guarded by stateMutex.
uint32_t writeJobSequence = 0;
bool wifiCredentialsStored = false;
bool wifiConnectedFromStoredCredentials = false;
arbor::StatusLeds accessLeds;
arbor::LedOutput lastLedOutput = {true, false, false};
bool lastLedSystemIssue = false;
bool statusLedTaskRunning = false;
bool wifiIndicatorIssue = false;
bool nfcTaskStartFailed = false;  // Guarded by stateMutex.
bool controllerSeen = false;
bool controllerReady = false;
uint32_t controllerLastSeenAt = 0;
uint32_t accessScanId = 0;
char accessSession[9] = {0};
String accessUid;
uint8_t controllerLinkKey[32] = {0};
bool controllerLinkKeyReady = false;
uint32_t controllerNetworkCounter = 0;
arbor::DeferredRestart pendingRestart;  // Guarded by stateMutex.
constexpr bool kDirectTransport = ARBOR_DIRECT_TRANSPORT;
uint32_t directPolls = 0;
uint32_t directFailures = 0;
uint32_t directLastReplyAt = 0;
uint32_t directLastRttMs = 0;
String directLastReason = "starting";

// Why the PN532 is not ready, for the signed state and the admin page.
// SclLow is the PN532 holding the clock: only a PN532 power cycle clears it.
enum class ReaderFault : uint8_t { None, Starting, SdaLow, SclLow, NoResponse, ConfigRejected, TransportLost, HeldInReset,
                                   NoPower, SdaOpen, SclOpen, I2cOpen
#if ARBOR_BOARD_OBSIDIAN
                                   , UsbLimited
#endif
};
std::atomic<ReaderFault> readerFault{ReaderFault::Starting};
uint32_t pn532PowerCycles = 0;
uint32_t pn532HardResets = 0;
// Times a running reader lost the PN532 (kReaderFailureLimit faults in a row).
uint32_t pn532Disconnects = 0;
unsigned long lastPn532DisconnectAt = 0;
// PN532 drop-outs recovered within kPn532RideThroughMs.
uint32_t pn532Recoveries = 0;
unsigned long lastWiringWatchAt = 0;  // NFC task only.
// Which lines the PN532 module pulls up (see probePn532Wiring). Written by
// the NFC task, read by status handlers under stateMutex.
struct WiringProbe {
  bool ran = false;
  bool sda = false, scl = false, rst = false;  // Pulled up by the module.
  bool trusted = true;  // False once a working PN532 showed no pull-ups.
  unsigned long at = 0;
};
WiringProbe wiringProbe;
#if !ARBOR_BOARD_OBSIDIAN
bool wiringProbeReferenced = false;  // NFC task only.
#endif
// Reset-pin self-test: requested by serial or a signed command, run by the
// NFC task (which owns the bus). Results guarded by stateMutex.
std::atomic<bool> pn532ResetTestRequested{false};
// How long the self-test holds reset low (20 ms default; up to 5 s from serial,
// to tell whether a fault comes from holding reset or from the restart).
std::atomic<uint16_t> pn532ResetTestHoldMs{20};
struct ResetTestResult {
  bool ran = false;
  bool silenced = false;   // The PN532 stopped answering while held in reset.
  bool recovered = false;  // It started up again after release.
  uint32_t at = 0;
} resetTestResult;

// Controller mode (a link key is set): tag details and writes are hidden from
// the unauthenticated admin page unless a signed maintenance command opened
// a window.
arbor::MaintenanceWindow maintenance;  // Guarded by stateMutex.
// Latched once a protocol-2 command verifies; protocol-1 is refused after.
bool protocolV2Latched = false;  // Guarded by stateMutex.
// Bumped by every key provisioning, so a message verified under the previous
// pairing can never latch the new one.
uint32_t linkGeneration = 0;     // Guarded by stateMutex.
String deviceHostname;           // Set in setup(), then read-only.
String deviceDomain;             // Set in setup(), then read-only.
esp_reset_reason_t resetReason = ESP_RST_UNKNOWN;
uint32_t bootCount = 0;
bool crashDumpPresent = false;
String crashTask;
uint32_t crashPc = 0;
uint32_t crashBoot = 0;  // The boot that first found this core dump.
// OTA: an image booted from OTA must prove itself or the reader rolls back.
arbor::OtaHealth otaHealth(false);
bool otaInProgress = false;          // Guarded by stateMutex.
bool controllerAcceptedSinceBoot = false;  // Guarded by stateMutex.
String otaLastResult = "none";       // Guarded by stateMutex.

#if ARBOR_BOARD_OBSIDIAN
// ---- OBSIDIAN power, light bar and buzzer (design report Appendix B) --------
namespace obs = arbor::obsidian;
obs::LedBar ledBar;
obs::Buzzer buzzer;
obs::BuzzerGate buzzerGate;                // NFC task only.
obs::UsbLimitedMonitor usbLimitedMonitor;  // loop() only.
// USB_LIMITED (GPIO6 HIGH): NFC, LEDs, Wi-Fi and buzzer off, CPU at 80 MHz.
std::atomic<bool> usbLimited{false};
std::atomic<bool> buzzerSounding{false};
// The bring-up LED test owns the bar while it runs.
std::atomic<bool> ledTestActive{false};
// A decision's beep, played by the NFC task between polls (0 none, 1 approved, 2 denied).
std::atomic<uint8_t> beepRequest{0};
uint32_t beepsPlayed = 0;  // Guarded by stateMutex.
// USB-serial bring-up commands, run by the NFC task, which owns the field and buzzer.
enum class BringUp : uint8_t { None, LedTest, Beep, SelfTest };
std::atomic<BringUp> bringUpRequest{BringUp::None};
enum class LedTestLoad : uint8_t { None, Field, Buzzer };
struct LedTestRequest {
  uint8_t channels = 20;
  LedTestLoad load = LedTestLoad::None;
  uint16_t holdMs = 3000;
} ledTestRequest;                  // Guarded by stateMutex.
bool selfTestResetBaseline = false;  // Guarded by stateMutex.
// VSYS on GPIO0. Written by loop(), read under stateMutex.
struct VsysReading {
  bool sampled = false;
  uint32_t pinMv = 0;
  uint32_t vsysMv = 0;
  obs::VsysState state = obs::VsysState::Normal;
  uint32_t at = 0;
} vsys;
// Antenna self-test (rule 8): this boot's result and the stored first-boot
// baseline. Written by the NFC task, read under stateMutex.
struct AntennaReport {
  bool ran = false;
  arbor::nci::AntennaBand band = arbor::nci::AntennaBand::Unavailable;
  uint16_t currentDeciMa = 0;
  uint16_t agc = 0;
  uint16_t samplesDeciMa[3] = {0, 0, 0};
  arbor::nci::Txldo txldo = arbor::nci::Txldo::V3_3;
  bool txldoDropped = false;
  bool baselineSet = false;
  uint16_t baselineDeciMa = 0;
  uint16_t baselineAgc = 0;
  uint32_t at = 0;
} antenna;
constexpr char kAntennaBaselineKey[] = "nfcbase";
constexpr char kTxldoDropKey[] = "txldo30";
constexpr uint16_t kLedTestMaxHoldMs = 10000;
constexpr uint16_t kLedTestMaxBuzzerHoldMs = 1000;
constexpr uint32_t kVsysSampleIntervalMs = 1000;

uint8_t currentLedCap() {
  return obs::litChannelCap(usbLimited.load(), pn532.fieldOn(), buzzerSounding.load());
}
// Pn7160Reader hooks. beforeFieldOn runs on the NFC task after the field
// flag is set and before any RF command: the bar is clipped to the field-on
// cap and a beep's 2 ms gap has passed before the field starts.
bool nfcAllowed() { return !usbLimited.load(); }
void beforeFieldOn() {
  while (!buzzerGate.fieldAllowed(micros())) delayMicroseconds(100);
  ledBar.reapply(currentLedCap());
}
// Ends a scan early so a beep or bring-up command waits at most one poll step.
bool scanCancelled() { return beepRequest.load() != 0 || bringUpRequest.load() != BringUp::None; }

float roundedVolts(uint32_t millivolts) { return roundf(millivolts / 10.0f) / 100.0f; }
float deciMaToMa(uint16_t deciMa) { return deciMa / 10.0f; }
const char *txldoName(arbor::nci::Txldo txldo) { return txldo == arbor::nci::Txldo::V3_0 ? "3.0" : "3.3"; }

// Caller holds stateMutex.
void addObsidianDiagnostics(JsonObject device) {
  JsonObject board = device["obsidian"].to<JsonObject>();
  JsonObject power = board["power"].to<JsonObject>();
  const bool limited = usbLimited.load();
  power["usb_limited"] = limited;
  power["fault"] = limited ? "usb_limited"
                 : vsys.sampled && vsys.state == obs::VsysState::Fault ? "vsys_low"
                 : vsys.sampled && vsys.state == obs::VsysState::NoReading ? "vsys_no_reading" : "none";
  if (vsys.sampled) {
    power["vsys_v"] = roundedVolts(vsys.vsysMv);
    power["vsys_state"] = obs::vsysStateName(vsys.state);
    power["vsys_pin_mv"] = vsys.pinMv;
    power["vsys_age_ms"] = millis() - vsys.at;
  }
  power["cpu_mhz"] = getCpuFrequencyMhz();
  JsonObject nfc = board["nfc"].to<JsonObject>();
  nfc["controller"] = "PN7160";
  nfc["txldo_v"] = txldoName(antenna.txldo);
  nfc["txldo_dropped"] = antenna.txldoDropped;
  nfc["field_on"] = pn532.fieldOn();
  if (antenna.ran) {
    JsonObject test = nfc["self_test"].to<JsonObject>();
    test["band"] = arbor::nci::antennaBandName(antenna.band);
    test["current_ma"] = deciMaToMa(antenna.currentDeciMa);
    test["agc"] = antenna.agc;
    JsonArray samples = test["samples_ma"].to<JsonArray>();
    for (const uint16_t sample : antenna.samplesDeciMa) samples.add(deciMaToMa(sample));
    test["at_ms"] = antenna.at;
  }
  if (antenna.baselineSet) {
    JsonObject baseline = nfc["baseline"].to<JsonObject>();
    baseline["current_ma"] = deciMaToMa(antenna.baselineDeciMa);
    baseline["agc"] = antenna.baselineAgc;
  }
  JsonObject bar = board["led_bar"].to<JsonObject>();
  bar["lit_channels"] = ledBar.lit();
  bar["cap"] = currentLedCap();
  bar["off"] = ledBar.isShutdown();
  board["buzzer"]["beeps"] = beepsPlayed;
}

// Loop task. Averages 16 reads of GPIO0; logs a change of band.
void sampleVsys() {
  const uint32_t pinMv = obs::readVsysPinMillivolts();
  const uint32_t vsysMv = obs::vsysMillivolts(pinMv);
  const obs::VsysState state = obs::classifyVsysPin(pinMv);  // 0 mV: a failed read, not 0 V.
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  const bool changed = !vsys.sampled || vsys.state != state;
  vsys.sampled = true;
  vsys.pinMv = pinMv;
  vsys.vsysMv = vsysMv;
  vsys.state = state;
  vsys.at = millis();
  xSemaphoreGive(stateMutex);
  if (changed) {
    Serial.printf("OBSIDIAN_VSYS vsys_v=%.2f state=%s pin_mv=%lu%s\n", roundedVolts(vsysMv),
                  obs::vsysStateName(state), static_cast<unsigned long>(pinMv),
                  state == obs::VsysState::Fault ? " fault=vsys_below_3v90" : "");
  }
}

// Appendix B rule 4. Called from loop() (or setup) when GPIO6 goes HIGH.
// The NFC transport refuses all traffic from here on (nfcAllowed), VEN goes
// low at once, and the NFC task powers the PN7160 down on its next step.
void enterUsbLimited(const char *when) {
  usbLimited = true;
  pn532.powerDown();  // VEN low; safe from this task (see pn7160_reader.h).
  buzzer.toneOff();
  ledBar.shutdown();  // One all-zero frame, then GPIO1 held low.
  if (strcmp(when, "boot") != 0) {
    WiFi.disconnect(true, false);
    WiFi.mode(WIFI_OFF);
  }
  setCpuFrequencyMhz(80);
  Serial.printf("OBSIDIAN_FAULT usb_limited=1 when=%s nfc=off leds=off wifi=off buzzer=off cpu_mhz=%lu\n",
                when, static_cast<unsigned long>(getCpuFrequencyMhz()));
}

// Runs first in setup(): every Obsidian pin to its safe state, then the
// USB_LIMITED check before anything that draws current starts.
void obsidianEarlyInit() {
  buzzer.begin();  // GPIO8 high (strap; C45 makes every falling edge a click).
  pinMode(arbor::obsidian::kNfcVenPin, OUTPUT);
  digitalWrite(arbor::obsidian::kNfcVenPin, LOW);
  // GPIO20 resets as U0RXD; as a plain input it is the PN7160 IRQ only.
  pinMode(arbor::obsidian::kNfcIrqPin, INPUT);
  obs::parkQwiicPins();
  bool samples[5];
  for (bool &sample : samples) {
    sample = obs::readUsbLimitedPin();
    delay(2);
  }
  const bool limited = usbLimitedMonitor.boot(samples, sizeof(samples) / sizeof(samples[0]));
  ledBar.begin();
  if (limited) {
    enterUsbLimited("boot");
  } else {
    ledBar.show(obs::renderStatus({true, false, false}), currentLedCap());
  }
  sampleVsys();
}

// loop(): USB_LIMITED entry and exit, VSYS every second. Leaving USB_LIMITED
// restarts the reader, so the full profile always starts from a clean boot.
void serviceObsidianPower() {
  static uint32_t lastVsysAt = 0;
  const uint32_t now = millis();
  switch (usbLimitedMonitor.update(obs::readUsbLimitedPin(), now)) {
    case obs::UsbLimitedMonitor::Event::Entered:
      enterUsbLimited("runtime");
      break;
    case obs::UsbLimitedMonitor::Event::ExitConfirmed:
      Serial.println("OBSIDIAN_POWER usb_limited=0 restarting=1");
      Serial.flush();
      ESP.restart();
      break;
    default:
      break;
  }
  if (now - lastVsysAt >= kVsysSampleIntervalMs) {
    lastVsysAt = now;
    sampleVsys();
  }
}
#endif  // ARBOR_BOARD_OBSIDIAN

void loadControllerLinkKey() {
  Preferences preferences;
  if (!preferences.begin(kPreferencesNamespace, true)) return;
  controllerLinkKeyReady = preferences.getBytesLength("ctlkey") == sizeof(controllerLinkKey) &&
      preferences.getBytes("ctlkey", controllerLinkKey, sizeof(controllerLinkKey)) == sizeof(controllerLinkKey);
  protocolV2Latched = controllerLinkKeyReady && preferences.isKey(kProtocolKey) &&
                      preferences.getUChar(kProtocolKey, 1) >= 2;
  preferences.end();
}

// Hostname and DNS domain (for the Host check) come from NVS, else the
// board's default. Boot count is kept there too, for the diagnostics.
void loadDeviceIdentity() {
  deviceHostname = arbor::kBoard.defaultHostname;
  deviceDomain = kDefaultDomain;
  Preferences preferences;
  if (!preferences.begin(kPreferencesNamespace, false)) return;
  // isKey first: getString logs an error for a missing key.
  const String hostname = preferences.isKey(kHostnameKey) ? preferences.getString(kHostnameKey, "") : String();
  const String domain = preferences.isKey(kDomainKey) ? preferences.getString(kDomainKey, "") : String();
  bootCount = preferences.getULong(kBootCountKey, 0) + 1;
  preferences.putULong(kBootCountKey, bootCount);
  preferences.end();
  if (arbor::validHostname(hostname)) deviceHostname = hostname;
  if (arbor::validDomain(domain)) deviceDomain = domain;
}

bool saveHostname(const String &hostname, const String &domain) {
  if (!arbor::validHostname(hostname) || !arbor::validDomain(domain)) return false;
  Preferences preferences;
  if (!preferences.begin(kPreferencesNamespace, false)) return false;
  const bool saved = preferences.putString(kHostnameKey, hostname) == hostname.length() &&
                     preferences.putString(kDomainKey, domain) == domain.length();
  preferences.end();
  return saved;
}

bool provisionControllerLinkKey(const String &value) {
  uint8_t key[32];
  if (!arbor::fromHex(value, key, sizeof(key))) return false;
  // NVS and RAM change together under the mutex, so a concurrent latch
  // cannot interleave with the new pairing.
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  Preferences preferences;
  bool saved = false;
  if (preferences.begin(kPreferencesNamespace, false)) {
    saved = preferences.putBytes("ctlkey", key, sizeof(key)) == sizeof(key);
    // A new key starts a new pairing: the controller may speak either
    // protocol again until it proves protocol 2.
    if (saved && preferences.isKey(kProtocolKey)) preferences.remove(kProtocolKey);
    preferences.end();
  }
  if (saved) {
    ++linkGeneration;
    memcpy(controllerLinkKey, key, sizeof(key));
    controllerLinkKeyReady = true;
    controllerNetworkCounter = 0;
    protocolV2Latched = false;
    maintenance.open(0, millis());
    snprintf(accessSession, sizeof(accessSession), "%08lx", static_cast<unsigned long>(esp_random()));
    accessLeds = arbor::StatusLeds();
    accessScanId = 0;
    accessUid = "";
    controllerSeen = false;
    controllerReady = false;
    tag.present = false;
  }
  xSemaphoreGive(stateMutex);
  volatile uint8_t *wipe = key;
  for (size_t i = 0; i < sizeof(key); ++i) wipe[i] = 0;
  return saved;
}

// HMAC-SHA256 of `input` under the link key. HTTP handlers run on their own
// task; copy the key so a concurrent serial provisioning cannot change it
// halfway through the HMAC.
bool controllerMacBytes(const String &input, uint8_t digest[32]) {
  uint8_t key[sizeof(controllerLinkKey)];
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  const bool ready = controllerLinkKeyReady;
  memcpy(key, controllerLinkKey, sizeof(key));
  xSemaphoreGive(stateMutex);
  const auto info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
  const bool hashed = ready && info && mbedtls_md_hmac(info, key, sizeof(key),
      reinterpret_cast<const uint8_t *>(input.c_str()), input.length(), digest) == 0;
  volatile uint8_t *wipe = key;
  for (size_t i = 0; i < sizeof(key); ++i) wipe[i] = 0;
  return hashed;
}

bool controllerMac(const String &input, String &signature) {
  uint8_t digest[32];
  signature = "";
  if (!controllerMacBytes(input, digest)) return false;
  signature = arbor::toHex(digest, sizeof(digest));
  return true;
}

bool controllerSignatureMatches(const String &expected, const String &received) {
  if (received.length() != 64 || expected.length() != 64) return false;
  volatile uint8_t mismatch = 0;
  for (size_t index = 0; index < 64; ++index) mismatch |= expected[index] ^ received[index];
  return mismatch == 0;
}

// Returns the protocol a request is signed with (1 or 2), or 0 if it is not
// validly signed. A protocol-2 header is never downgraded to protocol 1, and
// protocol 1 is refused once protocol 2 is latched.
uint8_t verifyControllerSignature(const char *method, const char *path, const String &body,
                                  const String &v1Signature, const String &v2Signature) {
  String expected;
  if (!v2Signature.isEmpty()) {
    return controllerMac(arbor::v2RequestInput(method, path, body), expected) &&
           controllerSignatureMatches(expected, v2Signature) ? 2 : 0;
  }
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  const bool latched = protocolV2Latched;
  xSemaphoreGive(stateMutex);
  if (latched) return 0;
  return controllerMac(body, expected) && controllerSignatureMatches(expected, v1Signature) ? 1 : 0;
}

uint32_t currentLinkGeneration() {
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  const uint32_t generation = linkGeneration;
  xSemaphoreGive(stateMutex);
  return generation;
}

// Called for a fresh protocol-2 heartbeat (controller_status) from the
// controller. Only the heartbeat latches: maintenance commands and OTA from
// reader_admin.py must not lock out a controller still on protocol 1.
// `generation` is the pairing the message was verified under.
void latchProtocolV2(uint32_t generation) {
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  const bool latch = !protocolV2Latched && generation == linkGeneration;
  if (latch) {
    protocolV2Latched = true;
    Preferences preferences;
    if (preferences.begin(kPreferencesNamespace, false)) {
      preferences.putUChar(kProtocolKey, arbor::kProtocolVersion);
      preferences.end();
    }
  }
  xSemaphoreGive(stateMutex);
  if (latch) Serial.println("CONTROLLER_PROTOCOL=2 latched");
}

// Only the link-key holder can read a sealed UID; see link_protocol.h.
bool sealAccessUid(const char *session, uint32_t scanId, const String &uid, String &sealed) {
  uint8_t keystream[32];
  const bool ok = controllerMacBytes(arbor::uidSealInput(session, scanId), keystream) &&
                  arbor::sealUid(uid, keystream, sealed);
  volatile uint8_t *wipe = keystream;
  for (size_t i = 0; i < sizeof(keystream); ++i) wipe[i] = 0;
  return ok;
}

const char *accessStateName(arbor::AccessState state) {
  switch (state) {
    case arbor::AccessState::Checking: return "checking";
    case arbor::AccessState::Approved: return "approved";
    case arbor::AccessState::Denied: return "denied";
    case arbor::AccessState::Issue: return "issue";
    default: return "locked";
  }
}

void emitAccessJson(const JsonDocument &document) {
  String line;
  serializeJson(document, line);
  line += '\n';
  Serial.write(reinterpret_cast<const uint8_t *>(line.c_str()), line.length());
}

void emitAccessSession() {
  JsonDocument response;
  response["type"] = "reader_session";
  response["session"] = accessSession;
  response["version"] = kAppVersion;
  response["board"] = arbor::kBoard.id;
  response["hostname"] = deviceHostname;
  response["decision_timeout_ms"] = arbor::StatusLeds::kDecisionTimeoutMs;
  response["network_key_configured"] = controllerLinkKeyReady;
  emitAccessJson(response);
}

void runStatusLedTask(void *parameter) {
  (void)parameter;
#if ARBOR_ACCESS_CONTROLLER
  for (;;) {
    const uint32_t now = millis();
    xSemaphoreTake(stateMutex, portMAX_DELAY);
    const bool issue = wifiIndicatorIssue ||
        nfcTaskStartFailed || (pn532InitAttempts > 0 && !readerHealthy()) ||
        (!controllerSeen || !controllerReady || now - controllerLastSeenAt >= 3000);
    const auto output = accessLeds.tick(now, issue);
    lastLedOutput = output;
    lastLedSystemIssue = issue;
    xSemaphoreGive(stateMutex);
#if ARBOR_BOARD_OBSIDIAN
    // The bar enforces the lit-channel cap itself; it stays dark in USB_LIMITED.
    if (!ledTestActive.load()) ledBar.show(obs::renderStatus(output), currentLedCap());
#else
    // Clear the other colors before lighting the selected indicator.
    if (!output.red) digitalWrite(kAccessRedPin, LOW);
    if (!output.yellow) digitalWrite(kAccessYellowPin, LOW);
    if (!output.green) digitalWrite(kAccessGreenPin, LOW);
    if (output.red) digitalWrite(kAccessRedPin, HIGH);
    if (output.yellow) digitalWrite(kAccessYellowPin, HIGH);
    if (output.green) digitalWrite(kAccessGreenPin, HIGH);
#endif
    // Safety-critical indicator updates must never wait for USB debug output.
    vTaskDelay(pdMS_TO_TICKS(20));
  }
#else
  vTaskDelete(nullptr);
#endif
}

bool applyControllerMessage(const JsonDocument &request) {
  const String type = request["type"] | "";
  const String session = request["session"] | "";
  if (session != accessSession) return false;
  const uint32_t now = millis();
  if (type == "controller_status" && request["ready"].is<bool>()) {
    xSemaphoreTake(stateMutex, portMAX_DELAY);
    const bool wasUnavailable = !controllerReady ||
        now - controllerLastSeenAt >= 3000;
    controllerSeen = true;
    controllerReady = request["ready"].as<bool>();
    controllerLastSeenAt = now;
    if (wasUnavailable && controllerReady) accessLeds.clearIssue();
    xSemaphoreGive(stateMutex);
    return true;
  }
  if (type != "access_decision" || !request["scan_id"].is<uint32_t>()) return false;
  const String decision = request["decision"] | "";
  if (decision != "approved" && decision != "denied") return false;
  if (!request["grant_ms"].isNull() && !request["grant_ms"].is<uint32_t>()) return false;
  uint32_t grantMs = request["grant_ms"] | arbor::StatusLeds::kResultDurationMs;
  if (decision == "approved" && !request["valid_until_ms"].isNull()) {
    if (!request["valid_until_ms"].is<uint32_t>()) return false;
    const int32_t remaining = static_cast<int32_t>(request["valid_until_ms"].as<uint32_t>() - now);
    if (remaining <= 0) return false;
    grantMs = min(grantMs, static_cast<uint32_t>(remaining));
  }
  const uint32_t scanId = request["scan_id"].as<uint32_t>();
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  // A decision needs a fresh "ready" heartbeat from the controller. Without
  // one (fresh boot, re-pairing) a waiting tap stays pending; a decision
  // cannot stand in for a missing or stale heartbeat.
  const bool accepted = statusLedTaskRunning && !wifiIndicatorIssue && readerHealthy() &&
      controllerSeen && controllerReady && now - controllerLastSeenAt < 3000 &&
      accessLeds.decide(scanId, decision == "approved", now, grantMs);
  if (accepted) {
    controllerSeen = true;
    controllerReady = true;
    controllerLastSeenAt = now;
  }
  xSemaphoreGive(stateMutex);
#if ARBOR_BOARD_OBSIDIAN
  // The NFC task beeps between polls, with the field off (Appendix B rule 2).
  if (accepted) beepRequest = decision == "approved" ? 1 : 2;
#endif
  return accepted;
}

// Signed maintenance commands. Only the HTTP handler calls this, after the
// signature, session and counter checks; serial and the direct transport
// cannot identify or restart the reader. A restart is only accepted here; the
// handler schedules it once the ack has been sent.
bool applyControllerCommand(const JsonDocument &request) {
  const String type = request["type"] | "";
  const String session = request["session"] | "";
  if (session != accessSession) return false;
  const uint32_t now = millis();
  bool accepted = false;
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  switch (arbor::parseControllerCommand(type.c_str())) {
    case arbor::ControllerCommand::Identify:
      // The pattern overlays the idle/fault display only; access state and
      // any waiting tap are untouched.
      accepted = statusLedTaskRunning;
      if (accepted) accessLeds.identify(now);
      break;
    case arbor::ControllerCommand::Restart:
      // Never cut a tag write or an update short.
      accepted = !otaInProgress && writeJob.state != WriteState::Queued &&
                 writeJob.state != WriteState::Running;
      break;
    case arbor::ControllerCommand::Maintenance:
      accepted = request["minutes"].is<uint32_t>() &&
                 maintenance.open(request["minutes"].as<uint32_t>(), now);
      break;
    case arbor::ControllerCommand::ResetNfc:
      // Never in the middle of a tag write or an update.
      accepted = kPn532ResetPin >= 0 && !otaInProgress &&
                 writeJob.state != WriteState::Queued && writeJob.state != WriteState::Running;
      if (accepted) pn532ResetTestRequested = true;
      break;
    default:
      break;
  }
  xSemaphoreGive(stateMutex);
  return accepted;
}

#if ARBOR_BOARD_OBSIDIAN
// USB-only bring-up commands (design report section 7.3, steps 7, 8, 9 and 12).
// Each prints one OBSIDIAN_<name> result=pass|fail line. The power reading
// runs here; the others run on the NFC task, which owns the field and buzzer.
bool handleObsidianLine(const String &type, const JsonDocument &request) {
  if (type == "obsidian_power") {
    sampleVsys();
    xSemaphoreTake(stateMutex, portMAX_DELAY);
    const VsysReading reading = vsys;
    xSemaphoreGive(stateMutex);
    const bool limited = usbLimited.load();
    const bool pass = !limited && reading.state == obs::VsysState::Normal;
    Serial.printf("OBSIDIAN_POWER result=%s vsys_v=%.2f vsys_state=%s pin_mv=%lu usb_limited=%u\n",
                  pass ? "pass" : "fail", roundedVolts(reading.vsysMv), obs::vsysStateName(reading.state),
                  static_cast<unsigned long>(reading.pinMv), limited ? 1U : 0U);
    return true;
  }
  BringUp command = BringUp::None;
  if (type == "obsidian_led_test") {
    const uint32_t channels = request["channels"] | 20U;
    const String load = request["load"] | "none";
    const uint32_t hold = request["hold_ms"] | 3000U;
    if ((load != "none" && load != "field" && load != "buzzer") || channels > 30) {
      Serial.println("OBSIDIAN_LED_TEST result=fail reason=bad_request channels=0..30 load=none|field|buzzer");
      return true;
    }
    xSemaphoreTake(stateMutex, portMAX_DELAY);
    ledTestRequest.channels = static_cast<uint8_t>(channels);
    ledTestRequest.load = load == "field" ? LedTestLoad::Field
                        : load == "buzzer" ? LedTestLoad::Buzzer : LedTestLoad::None;
    ledTestRequest.holdMs = static_cast<uint16_t>(hold < 100 ? 100 : hold > kLedTestMaxHoldMs ? kLedTestMaxHoldMs : hold);
    xSemaphoreGive(stateMutex);
    command = BringUp::LedTest;
  } else if (type == "obsidian_beep") {
    command = BringUp::Beep;
  } else if (type == "obsidian_selftest") {
    xSemaphoreTake(stateMutex, portMAX_DELAY);
    selfTestResetBaseline = request["reset_baseline"] | false;
    xSemaphoreGive(stateMutex);
    command = BringUp::SelfTest;
  } else {
    return false;
  }
  if (nfcPollTaskHandle == nullptr) {
    Serial.printf("OBSIDIAN_%s result=fail reason=nfc_task_missing\n",
                  command == BringUp::LedTest ? "LED_TEST" : command == BringUp::Beep ? "BEEP" : "SELFTEST");
    return true;
  }
  bringUpRequest = command;
  return true;
}
#endif

void handleControllerLine(const char *line) {
  JsonDocument request;
  if (deserializeJson(request, line)) return;
  const String type = request["type"] | "";
  if (type == "hello") {
    emitAccessSession();
    return;
  }
  if (type == "provision_controller_key") {
    const String key = request["key"] | "";
    JsonDocument response;
    response["type"] = "controller_key_configured";
    response["configured"] = provisionControllerLinkKey(key);
    emitAccessJson(response);
    return;
  }
  if (type == "test_pn532_reset") {
    // USB only. The NFC task runs it and prints PN532_RESET_TEST.
    const uint32_t hold = request["hold_ms"] | 20U;
    pn532ResetTestHoldMs = static_cast<uint16_t>(hold < 20 ? 20 : hold > 5000 ? 5000 : hold);
    if (kPn532ResetPin >= 0) pn532ResetTestRequested = true;
    else Serial.println("PN532_RESET_TEST unavailable=no_reset_pin");
    return;
  }
#if ARBOR_BOARD_OBSIDIAN
  if (handleObsidianLine(type, request)) return;
#endif
  if (type == "set_hostname") {
    // USB only. The DHCP hostname registers in campus DNS as
    // <hostname>.<domain>; give every reader on one network its own name.
    const String hostname = request["hostname"] | "";
    const String domain = request["domain"] | deviceDomain.c_str();
    const bool saved = saveHostname(hostname, domain);
    JsonDocument response;
    response["type"] = "hostname_configured";
    response["configured"] = saved;
    response["hostname"] = hostname;
    response["domain"] = domain;
    // DHCP and mDNS pick the name up when the reader joins Wi-Fi: restart into it.
    response["restarting"] = saved;
    emitAccessJson(response);
    if (saved) {
      xSemaphoreTake(stateMutex, portMAX_DELAY);
      pendingRestart.schedule(millis());
      xSemaphoreGive(stateMutex);
    }
    return;
  }
  const bool accepted = applyControllerMessage(request);
  if (type != "access_decision") return;
  JsonDocument response;
  response["type"] = "decision_ack";
  response["session"] = accessSession;
  response["scan_id"] = request["scan_id"];
  response["accepted"] = accepted;
  emitAccessJson(response);
}

const char *httpStatusLine(int code) {
  switch (code) {
    case 200: return "200 OK";
    case 202: return "202 Accepted";
    case 304: return "304 Not Modified";
    case 400: return "400 Bad Request";
    case 401: return "401 Unauthorized";
    case 403: return "403 Forbidden";
    case 404: return "404 Not Found";
    case 409: return "409 Conflict";
    case 413: return "413 Payload Too Large";
    case 415: return "415 Unsupported Media Type";
    case 503: return "503 Service Unavailable";
    default: return "500 Internal Server Error";
  }
}

// Every reply closes its connection, as 1.7.1's server did. esp_http_server
// otherwise keeps sockets open even when the client sends "Connection: close",
// so clients that read until the server hangs up (measured: 15 s+ wait for a
// 40 ms reply) would stall. The close runs after the handler returns.
esp_err_t sendResponse(httpd_req_t *req, int code, const char *type,
                       const char *body, size_t length) {
  httpd_resp_set_status(req, httpStatusLine(code));
  if (type != nullptr) httpd_resp_set_type(req, type);
  httpd_resp_set_hdr(req, "Connection", "close");
  const esp_err_t sent = httpd_resp_send(req, body, length);
  httpd_sess_trigger_close(req->handle, httpd_req_to_sockfd(req));
  return sent;
}

String requestHeader(httpd_req_t *req, const char *name) {
  const size_t length = httpd_req_get_hdr_value_len(req, name);
  if (length == 0) return String();
  std::unique_ptr<char[]> value(new (std::nothrow) char[length + 1]);
  if (!value || httpd_req_get_hdr_value_str(req, name, value.get(), length + 1) != ESP_OK) {
    return String();
  }
  return String(value.get());
}

// Reads a complete body of at most `limit` bytes. Each receive waits at most
// kHttpRecvTimeoutS, so a stalled client is dropped instead of waited on.
bool readRequestBody(httpd_req_t *req, size_t limit, String &body) {
  body = "";
  if (req->content_len == 0 || req->content_len > limit) return false;
  std::unique_ptr<char[]> buffer(new (std::nothrow) char[req->content_len + 1]);
  if (!buffer) return false;
  size_t received = 0;
  uint8_t timeouts = 0;
  while (received < req->content_len) {
    const int count = httpd_req_recv(req, buffer.get() + received, req->content_len - received);
    if (count == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 3) continue;
    if (count <= 0) return false;
    received += static_cast<size_t>(count);
  }
  buffer[received] = '\0';
  body = String(buffer.get(), received);
  return body.length() == received;
}

constexpr char kControllerStatePath[] = "/api/controller/state";
constexpr char kControllerCommandPath[] = "/api/controller/command";
constexpr char kControllerOtaPath[] = "/api/controller/ota";

// Signs a reply for `path`, with both protocols. The latch governs requests
// only: read-only protocol-1 clients (the gateway console) keep verifying
// replies, and a protocol-1 signed reply cannot be replayed as a request to a
// latched reader, which refuses protocol-1 requests.
esp_err_t sendControllerResponse(httpd_req_t *req, const char *path, int code,
                                 const JsonDocument &document) {
  String body;
  serializeJson(document, body);
  String v1;  // Both must outlive httpd_resp_send.
  String v2;
  if (controllerMac(arbor::v2ResponseInput(path, body), v2)) {
    httpd_resp_set_hdr(req, arbor::kSignatureV2Header, v2.c_str());
  }
  if (controllerMac(body, v1)) {
    httpd_resp_set_hdr(req, arbor::kSignatureV1Header, v1.c_str());
  }
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return sendResponse(req, code, "application/json", body.c_str(), body.length());
}

const char *readerFaultName(ReaderFault fault) {
  switch (fault) {
    case ReaderFault::None: return "none";
    case ReaderFault::Starting: return "starting";
    case ReaderFault::SdaLow: return "sda_held_low";
    case ReaderFault::SclLow: return "scl_held_low";
    case ReaderFault::NoResponse: return "no_response";
    case ReaderFault::ConfigRejected: return "config_rejected";
    case ReaderFault::TransportLost: return "transport_lost";
    case ReaderFault::HeldInReset: return "held_in_reset";
    case ReaderFault::NoPower: return "no_power";
    case ReaderFault::SdaOpen: return "sda_open";
    case ReaderFault::SclOpen: return "scl_open";
    case ReaderFault::I2cOpen: return "i2c_open";
#if ARBOR_BOARD_OBSIDIAN
    case ReaderFault::UsbLimited: return "usb_limited";
#endif
  }
  return "unknown";
}

// The reader's own diagnosis, including a stalled NFC task.
const char *currentReaderFault() {
  if (pn532Recovering.load() && readerHealthy()) return "recovering";
  if (pn532Ready.load() && nfcPollTaskHandle != nullptr && !readerHealthy()) return "worker_stalled";
  if (nfcPollTaskHandle == nullptr && !kNfcDisabledForWiringTest) return "worker_missing";
  return readerFaultName(readerFault.load());
}

// Only a hardware reset or power cycle of the PN532 clears a held clock
// line, and this reader cannot do either itself unless a pin is wired.
bool readerNeedsPowerCycle() {
  return !pn532Recovering.load() && readerFault.load() == ReaderFault::SclLow &&
         kPn532PowerPin < 0 && kPn532ResetPin < 0;
}

const char *resetReasonName(esp_reset_reason_t reason) {
  switch (reason) {
    case ESP_RST_POWERON: return "power_on";
    case ESP_RST_EXT: return "external_pin";
    case ESP_RST_SW: return "software";
    case ESP_RST_PANIC: return "crash";
    case ESP_RST_INT_WDT: return "interrupt_watchdog";
    case ESP_RST_TASK_WDT: return "task_watchdog";
    case ESP_RST_WDT: return "other_watchdog";
    case ESP_RST_DEEPSLEEP: return "deep_sleep";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_SDIO: return "sdio";
    case ESP_RST_USB: return "usb";  // C3: opening the USB serial port.
    case ESP_RST_JTAG: return "jtag";
    case ESP_RST_EFUSE: return "efuse_error";
    case ESP_RST_PWR_GLITCH: return "power_glitch";
    case ESP_RST_CPU_LOCKUP: return "cpu_lockup";
    default: return "unknown";
  }
}

// Diagnostics shared by the signed state and the admin status.
void addDeviceDiagnostics(JsonObject device) {
  device["board"] = arbor::kBoard.id;
  device["chip"] = ESP.getChipModel();
  device["hostname"] = deviceHostname;
  device["domain"] = deviceDomain;
  device["reset_reason"] = resetReasonName(resetReason);
  device["boot_count"] = bootCount;
  if (crashDumpPresent) {
    JsonObject crash = device["last_crash"].to<JsonObject>();
    crash["task"] = crashTask;
    crash["pc"] = crashPc;
    crash["boot"] = crashBoot;
  }
  const esp_partition_t *running = esp_ota_get_running_partition();
  JsonObject ota = device["ota"].to<JsonObject>();
  ota["slot"] = running != nullptr ? running->label : "unknown";
  ota["pending_verify"] = otaHealth.pending();
  ota["in_progress"] = otaInProgress;
  ota["last_result"] = otaLastResult;
#if ARBOR_BOARD_OBSIDIAN
  addObsidianDiagnostics(device);
#endif
}

esp_err_t handleControllerState(httpd_req_t *req) {
  JsonDocument response;
  if (!controllerLinkKeyReady) {
    response["error"] = "CONTROLLER_KEY_REQUIRED";
    return sendControllerResponse(req, kControllerStatePath, 503, response);
  }
  const uint32_t now = millis();
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  const String session = accessSession;
  const uint32_t scanId = accessScanId;
  const String uid = accessUid;
  const bool latched = protocolV2Latched;
  response["type"] = "reader_state";
  response["version"] = kAppVersion;
  response["session"] = session;
  response["scan_id"] = scanId;
  response["pending"] = accessLeds.state() == arbor::AccessState::Checking;
  response["reader_ready"] = readerHealthy();
  response["state"] = lastLedSystemIssue ? "issue" : accessStateName(accessLeds.state());
  response["last_counter"] = controllerNetworkCounter;
  response["uptime_ms"] = now;
  response["maintenance_ms"] = maintenance.remainingMs(now);
  addDeviceDiagnostics(response["device"].to<JsonObject>());
  xSemaphoreGive(stateMutex);
  // The UID is sealed for the link-key holder. Protocol-1 controllers get it
  // in clear until a protocol-2 controller latches the reader.
  String sealed;
  if (!uid.isEmpty() && sealAccessUid(session.c_str(), scanId, uid, sealed)) {
    response["uid_sealed"] = sealed;
  }
  if (!latched) response["uid"] = uid;
  response["protocol"] = arbor::kProtocolVersion;
  response["protocol_latched"] = latched;
  response["reader_fault"] = currentReaderFault();
  response["needs_power_cycle"] = readerNeedsPowerCycle();
  JsonArray commands = response["commands"].to<JsonArray>();
  for (const char *name : arbor::kControllerCommandNames) commands.add(name);
  // Signed with the rest, so the gateway can report link health it can trust,
  // and find the reader again by name after DHCP moves it.
  if (WiFi.status() == WL_CONNECTED) {
    response["wifi_rssi"] = WiFi.RSSI();
    response["ip"] = WiFi.localIP().toString();
  }
  return sendControllerResponse(req, kControllerStatePath, 200, response);
}

esp_err_t handleNetworkController(httpd_req_t *req) {
  JsonDocument response;
  if (kDirectTransport) {
    response["error"] = "OUTBOUND_CONTROLLER_ACTIVE";
    return sendControllerResponse(req, kControllerCommandPath, 409, response);
  }
  if (!controllerLinkKeyReady) {
    response["error"] = "CONTROLLER_KEY_REQUIRED";
    return sendControllerResponse(req, kControllerCommandPath, 503, response);
  }
  String body;
  uint8_t protocol = 0;
  const uint32_t generation = currentLinkGeneration();
  if (readRequestBody(req, kMaxControllerBodyBytes, body)) {
    protocol = verifyControllerSignature("POST", kControllerCommandPath, body,
                                         requestHeader(req, arbor::kSignatureV1Header),
                                         requestHeader(req, arbor::kSignatureV2Header));
  }
  if (protocol == 0) {
    response["error"] = "INVALID_SIGNATURE";
    return sendControllerResponse(req, kControllerCommandPath, 401, response);
  }
  JsonDocument request;
  if (deserializeJson(request, body) || !request["counter"].is<uint32_t>()) {
    response["error"] = "INVALID_MESSAGE";
    return sendControllerResponse(req, kControllerCommandPath, 400, response);
  }
  const String type = request["type"] | "";
  const auto command = arbor::parseControllerCommand(type.c_str());
  if (type != "access_decision" && type != "controller_status" &&
      command == arbor::ControllerCommand::None) {
    response["error"] = "INVALID_MESSAGE";
    return sendControllerResponse(req, kControllerCommandPath, 400, response);
  }
  if (type == "access_decision" && request["decision"] == "approved" &&
      !request["valid_until_ms"].is<uint32_t>()) {
    response["error"] = "EXPIRY_REQUIRED";
    return sendControllerResponse(req, kControllerCommandPath, 400, response);
  }
  const String session = request["session"] | "";
  const uint32_t counter = request["counter"].as<uint32_t>();
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  const bool fresh = session == accessSession && counter > controllerNetworkCounter;
  if (fresh) {
    controllerNetworkCounter = counter;
    controllerAcceptedSinceBoot = true;
  }
  xSemaphoreGive(stateMutex);
  if (!fresh) {
    response["error"] = "STALE_MESSAGE";
    return sendControllerResponse(req, kControllerCommandPath, 409, response);
  }
  if (protocol == 2 && type == "controller_status") latchProtocolV2(generation);
  const bool accepted = command == arbor::ControllerCommand::None
      ? applyControllerMessage(request) : applyControllerCommand(request);
  response["type"] = "controller_ack";
  response["session"] = session;
  response["accepted"] = accepted;
  response["counter"] = counter;
  if (command != arbor::ControllerCommand::None) response["command"] = type;
  const esp_err_t sent = sendControllerResponse(req, kControllerCommandPath, 200, response);
  if (accepted && command == arbor::ControllerCommand::Restart) {
    // httpd_resp_send has returned, so the ack is on the socket. loop()
    // restarts kDelayMs from now, after the server has closed the connection.
    xSemaphoreTake(stateMutex, portMAX_DELAY);
    pendingRestart.schedule(millis());
    xSemaphoreGive(stateMutex);
  }
  return sent;
}

// ESP-IDF OTA calls behind the interface arbor::OtaStream expects.
struct EspOtaSink {
  explicit EspOtaSink(const esp_partition_t *target) : partition(target) {}
  bool begin(uint32_t) {
    // Sequential writes erase each sector just before writing it, instead of
    // stalling for seconds erasing the whole slot up front.
    return esp_ota_begin(partition, OTA_WITH_SEQUENTIAL_WRITES, &handle) == ESP_OK;
  }
  bool write(const uint8_t *data, size_t length) {
    return esp_ota_write(handle, data, length) == ESP_OK;
  }
  bool end() { return esp_ota_end(handle) == ESP_OK; }
  void abort() { esp_ota_abort(handle); }
  const esp_partition_t *partition;
  esp_ota_handle_t handle = 0;
};

void finishOta(const char *result) {
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  otaInProgress = false;
  otaLastResult = result;
  xSemaphoreGive(stateMutex);
  Serial.printf("OTA_RESULT %s\n", result);
}

esp_err_t otaError(httpd_req_t *req, int code, const char *error, const String &session = "",
                   uint32_t counter = 0) {
  JsonDocument response;
  response["type"] = "ota_ack";
  response["ok"] = false;
  response["error"] = error;
  if (!session.isEmpty()) {
    response["session"] = session;
    response["counter"] = counter;
  }
  return sendControllerResponse(req, kControllerOtaPath, code, response);
}

// See ota_update.h for the format. Only protocol 2 can update the reader.
esp_err_t handleControllerOta(httpd_req_t *req) {
  if (!controllerLinkKeyReady) return otaError(req, 503, "CONTROLLER_KEY_REQUIRED");
  constexpr size_t kChunk = 4096;
  std::unique_ptr<uint8_t[]> buffer(new (std::nothrow) uint8_t[kChunk]);
  if (!buffer) return otaError(req, 503, "OUT_OF_MEMORY");
  const String v2 = requestHeader(req, arbor::kSignatureV2Header);
  if (v2.isEmpty()) return otaError(req, 401, "INVALID_SIGNATURE");

  // The manifest is the first line; anything read after it is image data.
  size_t buffered = 0;
  int newline = -1;
  uint8_t timeouts = 0;
  const size_t manifestWindow = min(req->content_len, arbor::kOtaManifestMaxBytes + 1);
  while (newline < 0 && buffered < manifestWindow) {
    const int count = httpd_req_recv(req, reinterpret_cast<char *>(buffer.get()) + buffered,
                                     manifestWindow - buffered);
    if (count == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 3) continue;
    if (count <= 0) return otaError(req, 400, "BODY_INCOMPLETE");
    for (size_t index = buffered; index < buffered + count; ++index) {
      if (buffer[index] == '\n') {
        newline = static_cast<int>(index);
        break;
      }
    }
    buffered += count;
  }
  if (newline <= 0) return otaError(req, 400, "INVALID_MANIFEST");
  const String manifestText(reinterpret_cast<const char *>(buffer.get()), newline);
  if (verifyControllerSignature("POST", kControllerOtaPath, manifestText, "", v2) != 2) {
    return otaError(req, 401, "INVALID_SIGNATURE");
  }
  arbor::OtaManifest manifest;
  const char *manifestError = nullptr;
  if (!arbor::parseOtaManifest(manifestText, manifest, manifestError)) {
    return otaError(req, 400, manifestError);
  }
  if (manifest.board != arbor::kBoard.id) {
    return otaError(req, 400, "WRONG_BOARD", manifest.session, manifest.counter);
  }
  if (req->content_len != static_cast<size_t>(newline) + 1 + manifest.size) {
    return otaError(req, 400, "SIZE_MISMATCH", manifest.session, manifest.counter);
  }

  xSemaphoreTake(stateMutex, portMAX_DELAY);
  const bool fresh = manifest.session == accessSession &&
                     manifest.counter > controllerNetworkCounter;
  if (fresh) controllerNetworkCounter = manifest.counter;
  const bool busy = otaInProgress || otaHealth.pending() ||
                    writeJob.state == WriteState::Queued || writeJob.state == WriteState::Running;
  if (fresh && !busy) otaInProgress = true;
  xSemaphoreGive(stateMutex);
  if (!fresh) return otaError(req, 409, "STALE_MESSAGE");
  if (busy) return otaError(req, 409, "BUSY", manifest.session, manifest.counter);

  const esp_partition_t *target = esp_ota_get_next_update_partition(nullptr);
  if (target == nullptr) {
    finishOta("NO_OTA_SLOT");
    return otaError(req, 500, "NO_OTA_SLOT", manifest.session, manifest.counter);
  }
  Serial.printf("OTA_BEGIN version=%s size=%lu slot=%s\n", manifest.version.c_str(),
                static_cast<unsigned long>(manifest.size), target->label);
  EspOtaSink sink(target);
  bool ok = false;
  {
    arbor::OtaStream<EspOtaSink> stream(sink, CONFIG_IDF_FIRMWARE_CHIP_ID, target->size);
#if ARBOR_BOARD_OBSIDIAN
    // Mini images share the C3 chip id: only an image carrying this board's
    // marker may be activated.
    arbor::ImageMarker boardMarker(arbor::kImageBoardMarker);
#endif
    ok = stream.begin(manifest.size, manifest.sha256);
    const size_t leftover = buffered - newline - 1;
    if (ok && leftover > 0) ok = stream.write(buffer.get() + newline + 1, leftover);
#if ARBOR_BOARD_OBSIDIAN
    if (ok && leftover > 0) boardMarker.update(buffer.get() + newline + 1, leftover);
#endif
    timeouts = 0;
    while (ok && stream.received() < manifest.size) {
      const size_t want = min(kChunk, static_cast<size_t>(manifest.size - stream.received()));
      const int count = httpd_req_recv(req, reinterpret_cast<char *>(buffer.get()), want);
      if (count == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 5) continue;
      if (count <= 0) {
        ok = false;
        break;
      }
      timeouts = 0;
      ok = stream.write(buffer.get(), count);
#if ARBOR_BOARD_OBSIDIAN
      if (ok) boardMarker.update(buffer.get(), count);
#endif
    }
#if ARBOR_BOARD_OBSIDIAN
    const bool wrongBoard = ok && !boardMarker.found();
    if (wrongBoard) ok = false;  // Never finished: the stream aborts the slot.
#endif
    if (ok) ok = stream.finish();
    const char *error = ok ? nullptr : (stream.error() != nullptr ? stream.error() : "BODY_INCOMPLETE");
#if ARBOR_BOARD_OBSIDIAN
    if (wrongBoard) error = "WRONG_BOARD";
#endif
    if (ok && esp_ota_set_boot_partition(target) != ESP_OK) {
      ok = false;
      error = "SET_BOOT_FAILED";
    }
    if (!ok) {
      finishOta(error);
      return otaError(req, 400, error, manifest.session, manifest.counter);
    }
  }
  finishOta("installed");
  JsonDocument response;
  response["type"] = "ota_ack";
  response["ok"] = true;
  response["session"] = manifest.session;
  response["counter"] = manifest.counter;
  response["version"] = manifest.version;
  response["slot"] = target->label;
  const esp_err_t sent = sendControllerResponse(req, kControllerOtaPath, 200, response);
  // Restart into the new image once the ack is out. It must then prove
  // itself within OtaHealth::kDeadlineMs or the reader rolls back.
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  pendingRestart.schedule(millis());
  xSemaphoreGive(stateMutex);
  return sent;
}

void handleSerialLine(const char *line);
void rejectOverlongSerialLine();

// Non-blocking line reader for controller JSON and Wi-Fi provisioning.
void pollSerial() {
  static char line[192];
  static size_t used = 0;
  static bool overflow = false;
  for (uint16_t count = 0; count < 256 && Serial.available(); ++count) {
    const char ch = static_cast<char>(Serial.read());
    if (ch == '\n') {
      line[used] = '\0';
      if (overflow) rejectOverlongSerialLine();
      else handleSerialLine(line);
      memset(line, 0, sizeof(line));  // The line may have held a Wi-Fi password.
      used = 0;
      overflow = false;
    } else if (ch != '\r') {
      if (used + 1 < sizeof(line) && !overflow) line[used++] = ch;
      else overflow = true;
    }
  }
}

String bytesToString(const uint8_t *bytes, size_t length) {
  String result;
  result.reserve(length);
  for (size_t index = 0; index < length; ++index) {
    if (bytes[index] != 0) {
      result += static_cast<char>(bytes[index]);
    }
  }
  return result;
}

String bytesToHex(const uint8_t *bytes, size_t length, size_t lineWidth = 0) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  String result;
  result.reserve(length * 3 + 8);
  for (size_t index = 0; index < length; ++index) {
    if (index > 0) {
      result += (lineWidth > 0 && index % lineWidth == 0) ? '\n' : ' ';
    }
    result += kHex[(bytes[index] >> 4) & 0x0F];
    result += kHex[bytes[index] & 0x0F];
  }
  return result;
}

String uidToString(const uint8_t *uid, uint8_t uidLength) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  String result;
  result.reserve(uidLength * 3);
  for (uint8_t index = 0; index < uidLength; ++index) {
    if (index > 0) {
      result += ':';
    }
    result += kHex[(uid[index] >> 4) & 0x0F];
    result += kHex[uid[index] & 0x0F];
  }
  return result;
}

uint16_t crc16Ccitt(const uint8_t *data, size_t length) {
  uint16_t crc = 0xFFFF;
  for (size_t index = 0; index < length; ++index) {
    crc ^= static_cast<uint16_t>(data[index]) << 8;
    for (uint8_t bit = 0; bit < 8; ++bit) {
      crc = (crc & 0x8000) ? static_cast<uint16_t>((crc << 1) ^ 0x1021)
                           : static_cast<uint16_t>(crc << 1);
    }
  }
  return crc;
}

String uriPrefix(uint8_t code) {
  switch (code) {
    case 0x01:
      return "http://www.";
    case 0x02:
      return "https://www.";
    case 0x03:
      return "http://";
    case 0x04:
      return "https://";
    case 0x05:
      return "tel:";
    case 0x06:
      return "mailto:";
    default:
      return "";
  }
}

bool parseNdefMessage(const uint8_t *message, size_t length, String &kind,
                      String &value) {
  if (length < 5) {
    return false;
  }

  const uint8_t header = message[0];
  const bool shortRecord = (header & 0x10) != 0;
  const bool hasId = (header & 0x08) != 0;
  if (!shortRecord) {
    return false;
  }

  const uint8_t typeLength = message[1];
  const uint8_t payloadLength = message[2];
  size_t offset = 3;
  uint8_t idLength = 0;
  if (hasId) {
    if (offset >= length) {
      return false;
    }
    idLength = message[offset++];
  }

  if (offset + typeLength + idLength + payloadLength > length || typeLength != 1) {
    return false;
  }

  const uint8_t type = message[offset];
  offset += typeLength + idLength;
  const uint8_t *payload = message + offset;

  if (type == 'U' && payloadLength >= 1) {
    kind = "url";
    value = uriPrefix(payload[0]);
    value += bytesToString(payload + 1, payloadLength - 1);
    return true;
  }

  if (type == 'T' && payloadLength >= 3) {
    const uint8_t status = payload[0];
    const uint8_t languageLength = status & 0x3F;
    if ((status & 0x80) != 0 || 1 + languageLength > payloadLength) {
      return false;
    }
    kind = "text";
    value = bytesToString(payload + 1 + languageLength,
                          payloadLength - 1 - languageLength);
    return true;
  }

  return false;
}

bool parseNdefTlv(const uint8_t *memory, size_t length, String &kind,
                  String &value) {
  size_t offset = 0;
  while (offset < length) {
    const uint8_t type = memory[offset++];
    if (type == 0x00) {
      continue;
    }
    if (type == 0xFE || offset >= length) {
      return false;
    }

    size_t valueLength = memory[offset++];
    if (valueLength == 0xFF) {
      if (offset + 2 > length) {
        return false;
      }
      valueLength = (static_cast<size_t>(memory[offset]) << 8) | memory[offset + 1];
      offset += 2;
    }
    if (offset + valueLength > length) {
      return false;
    }
    if (type == 0x03) {
      return parseNdefMessage(memory + offset, valueLength, kind, value);
    }
    offset += valueLength;
  }
  return false;
}

bool parseReaderRecord(const uint8_t *memory, String &kind, String &value) {
  if (memcmp(memory, kRecordMagic, sizeof(kRecordMagic)) != 0) {
    return false;
  }
  const uint8_t valueLength = memory[9];
  if (valueLength > kMaxValueBytes) {
    return false;
  }
  const uint16_t expectedCrc = static_cast<uint16_t>(memory[46]) |
                               (static_cast<uint16_t>(memory[47]) << 8);
  if (crc16Ccitt(memory, 46) != expectedCrc) {
    return false;
  }
  kind = memory[8] == 2 ? "url" : "text";
  value = bytesToString(memory + 10, valueLength);
  return true;
}

void setOperation(bool ok, const String &message) {
  if (stateMutex != nullptr) {
    xSemaphoreTake(stateMutex, portMAX_DELAY);
  }
  operationHasResult = true;
  operationOk = ok;
  operationMessage = message;
  if (stateMutex != nullptr) {
    xSemaphoreGive(stateMutex);
  }
}

bool authenticateClassic(const uint8_t *uid, uint8_t uidLength) {
  return pn532.authenticate(uid, uidLength, kClassicFirstBlock, kClassicDefaultKey);
}

bool readClassicMemory(const uint8_t *uid, uint8_t uidLength,
                       uint8_t memory[kSafeMemoryBytes]) {
  if ((uidLength != 4 && uidLength != 7) || !authenticateClassic(uid, uidLength)) {
    return false;
  }
  for (uint8_t index = 0; index < kClassicDataBlockCount; ++index) {
    if (!pn532.readBlock(kClassicFirstBlock + index, memory + (index * 16))) {
      return false;
    }
  }
  return true;
}

bool readType2Memory(uint8_t memory[kSafeMemoryBytes]) {
  size_t offset = 0;
  for (uint8_t page = kType2FirstPage; page <= kType2LastPage; ++page) {
    if (!pn532.readPage(page, memory + offset)) {
      return false;
    }
    offset += 4;
  }
  return true;
}

// Write eligibility, from 1.5.0. Classic: the sector trailer must grant key A
// write access (access condition 000). NTAG/Ultralight: a valid writable NFC
// Forum capability container, no static/dynamic locks over pages 4-15, AUTH0
// above page 15 on a known model, and an NDEF TLV at page 4 (layouts with
// control TLVs first are left alone).
bool adminUnlocked();

bool classicCanWrite() {
  uint8_t trailer[16] = {};
  return pn532.readBlock(7, trailer) && arbor::classicWritableWithKeyA(trailer);
}

bool type2CanWrite(const uint8_t memory[kSafeMemoryBytes]) {
  uint8_t locks[4], cc[4], version[8], config[4];
  size_t offset = 0;
  if (!pn532.readPage(2, locks) || !pn532.readPage(3, cc) ||
      !arbor::validCapabilityContainer(cc) ||
      !arbor::ndefOffset(memory, kSafeMemoryBytes, offset) || offset != 0 ||
      !pn532.tagVersion(version)) {
    return false;
  }
  const uint8_t page = arbor::configurationPage(version);
  return page != 0 && pn532.readPage(page, config) && arbor::type2Writable(locks, cc, config[3]);
}

void updateTagSnapshot(const uint8_t *uid, uint8_t uidLength, arbor::Family family,
                       bool forceRead) {
  const String currentUid = uidToString(uid, uidLength);
  const unsigned long observedAt = millis();

  xSemaphoreTake(stateMutex, portMAX_DELAY);
  const bool changedTag = currentUid != tag.uid;
  const bool newPresentation = changedTag || !tag.present;
  uint32_t scanId = 0;
#if ARBOR_ACCESS_CONTROLLER
  if (newPresentation) {
    scanId = ++accessScanId;
    accessUid = currentUid;
    accessLeds.beginScan(scanId, observedAt);
  }
#endif
  const bool cached = !changedTag && !forceRead &&
      observedAt - tag.lastFullReadAt < kFullReadIntervalMs;
  xSemaphoreGive(stateMutex);
#if ARBOR_ACCESS_CONTROLLER
  if (newPresentation) {
    JsonDocument event;
    event["type"] = "access_scan";
    event["session"] = accessSession;
    event["scan_id"] = scanId;
    event["uid"] = currentUid;
    emitAccessJson(event);
  }
#endif
  if (cached) {
    xSemaphoreTake(stateMutex, portMAX_DELAY);
    tag.present = true;
    tag.lastSeenAt = observedAt;
    xSemaphoreGive(stateMutex);
    return;
  }

  TagSnapshot next;
  next.present = true;
  next.lastSeenAt = observedAt;

  next.uid = currentUid;
  next.uidLength = uidLength;
  memcpy(next.uidBytes, uid, uidLength);
  next.writable = false;
  next.family = "ISO 14443A";
  next.dataKind = "none";
  next.data = "";
  next.rawHex = "";
  next.message = "UID read; no supported user-memory record was found.";

  uint8_t memory[kSafeMemoryBytes] = {0};
  String parsedKind;
  String parsedValue;
  // A deployed (locked) reader never talks to a badge beyond the UID that
  // InListPassiveTarget already returned: the controller uses only the UID,
  // and the admin page would hide the contents anyway. Reading memory sent
  // InDataExchange to cards that report a Type 2 SAK but never answer READ,
  // which is how one badge wedged the 1.8 reader's PN532 on every tap.
  // Memory reads and write checks run only in workbench or maintenance mode.
  const bool readMemory = adminUnlocked();

  // The card type comes from its SAK byte, not its UID length.
  if (!readMemory) {
    next.family = family == arbor::Family::Classic ? "MIFARE Classic / S50"
                : family == arbor::Family::Type2 ? "NTAG / MIFARE Ultralight" : "ISO 14443A";
    next.message = "UID read.";
  } else if (family == arbor::Family::Classic) {
    next.family = "MIFARE Classic / S50";
    if (readClassicMemory(uid, uidLength, memory)) {
      next.writable = classicCanWrite();
      next.rawHex = bytesToHex(memory, sizeof(memory), 16);
      if (parseReaderRecord(memory, parsedKind, parsedValue)) {
        next.dataKind = parsedKind;
        next.data = parsedValue;
        next.message = "Reader record read and checksum verified.";
      } else if (parseNdefTlv(memory, sizeof(memory), parsedKind, parsedValue)) {
        next.dataKind = parsedKind;
        next.data = parsedValue;
        next.message = "NDEF record read from the first user sector.";
      } else {
        next.message = next.writable
            ? "Default-key user blocks are readable and ready for a reader record."
            : "Default-key user blocks are readable; writing is not available.";
      }
    } else {
      next.message =
          "UID read, but the first user sector did not accept the factory-default key.";
    }
  } else if (family == arbor::Family::Type2) {
    next.family = "NTAG / MIFARE Ultralight";
    if (readType2Memory(memory)) {
      next.writable = type2CanWrite(memory);
      next.rawHex = bytesToHex(memory, sizeof(memory), 16);
      if (parseNdefTlv(memory, sizeof(memory), parsedKind, parsedValue)) {
        next.dataKind = parsedKind;
        next.data = parsedValue;
        next.message = "NFC Forum NDEF record read.";
      } else {
        next.message = next.writable
            ? "Safe user pages are readable; no short text or URL NDEF record was found."
            : "Safe user pages are readable; writing is not available.";
      }
    } else {
      next.message =
          "UID read, but pages 4–15 could not be read as NTAG/Ultralight memory.";
    }
  } else {
    next.message = "UID read; this card type has no supported user memory.";
  }

  next.lastSeenAt = millis();
  next.lastFullReadAt = next.lastSeenAt;
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  next.sequence = tag.sequence + 1;
  tag = next;
  xSemaphoreGive(stateMutex);
}

// uid must hold 10 bytes. On success pn532.identity holds the UID, SAK and ATQA.
bool selectTag(uint8_t *uid, uint8_t *uidLength, uint16_t timeout = 250) {
  *uidLength = 0;
  if (!pn532.select(timeout)) return false;
  *uidLength = pn532.identity.length;
  memcpy(uid, pn532.identity.uid, *uidLength);
  return true;
}

void pollTag() {
  if (!pn532Ready) {
    return;
  }

  uint8_t uid[10] = {0};
  uint8_t uidLength = 0;
  const unsigned long scanStartedAt = millis();

  xSemaphoreTake(stateMutex, portMAX_DELAY);
  ++scanAttempts;
  scanInProgress = true;
  currentScanStartedAt = scanStartedAt;
  xSemaphoreGive(stateMutex);

  const bool found = selectTag(uid, &uidLength, kTagScanTimeoutMs);
  const unsigned long scanFinishedAt = millis();

  xSemaphoreTake(stateMutex, portMAX_DELAY);
  scanInProgress = false;
  lastScanAt = scanFinishedAt;
  lastScanDurationMs = scanFinishedAt - scanStartedAt;
  if (found) {
    ++scanSuccesses;
    lastScanSuccessAt = scanFinishedAt;
  }
  xSemaphoreGive(stateMutex);

  if (found) {
    updateTagSnapshot(uid, uidLength, arbor::family(pn532.identity), false);
  } else {
    xSemaphoreTake(stateMutex, portMAX_DELAY);
    if (tag.present && millis() - tag.lastSeenAt > kTagPresentWindowMs) {
      tag.present = false;
    }
    xSemaphoreGive(stateMutex);
  }
}

bool runQueuedWrite();
void failQueuedWrite(const String &message);
void runPn532ResetTest();
bool initializePn532();
#if ARBOR_BOARD_OBSIDIAN
void serviceObsidianNfcTask();
#endif

// kReaderFailureLimit consecutive transport faults, an address NACK (the
// module is gone) or a scan showing that the PN532 restarted end normal
// scanning at once. The reader then rides through: the NFC task re-wakes the
// PN532 while the reader still reports ready for up to kPn532RideThroughMs,
// so the LEDs stay put, a waiting tap keeps its decision, a queued write
// waits, and a badge still on the reader is not reported a second time. Only
// a longer outage becomes a fault. "No tag" and tag-level errors are not
// faults.
WiringProbe probePn532Wiring();
void recordWiringProbe(const WiringProbe &probe, bool pn532Answering);

void startRideThrough(const char *cause) {
  readerFailures = 0;
  pn532RetryStep = 0;
  pn532RecoveringSince = millis();
  pn532Recovering = true;  // Before clearing ready, so health never dips.
  pn532Ready = false;
  Serial.printf("PN532_LOST cause=%s ride_through_ms=%lu\n", cause, kPn532RideThroughMs);
}

void finishRideThrough() {
  pn532Recovering = false;
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  ++pn532Recoveries;
  xSemaphoreGive(stateMutex);
  Serial.printf("PN532_RECOVERED after_ms=%lu\n",
                static_cast<unsigned long>(millis() - pn532RecoveringSince.load()));
}

// The outage outlasted the ride-through: from here it is a reader fault.
void endRideThrough() {
  pn532Recovering = false;
  const ReaderFault cause = readerFault.load();
  if (cause == ReaderFault::None || cause == ReaderFault::Starting) {
    readerFault = ReaderFault::TransportLost;
    setOperation(false, "PN532 communication failed; reinitializing the reader.");
  }
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  ++pn532Disconnects;
  lastPn532DisconnectAt = millis();
  tag.present = false;
  tag.writable = false;
  xSemaphoreGive(stateMutex);
  Serial.println("PN532_OUTAGE reader_down");
}

bool isWiringFault(ReaderFault fault) {
  return fault == ReaderFault::NoPower || fault == ReaderFault::SdaOpen ||
         fault == ReaderFault::SclOpen || fault == ReaderFault::I2cOpen;
}

// Is a (re)start attempt due? After a wire or power fault the module's
// pull-ups are watched, so the PN532 is started as soon as they are back
// rather than at the next backoff step. The backoff still applies, so a
// wrong probe can only delay a start, never prevent it.
bool pn532AttemptDue(bool recovering) {
  const uint32_t now = millis();
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  const bool trusted = wiringProbe.trusted;
  xSemaphoreGive(stateMutex);
  if (isWiringFault(readerFault.load()) && trusted) {
    if (now - lastWiringWatchAt >= kWiringWatchMs) {
      lastWiringWatchAt = now;
      const WiringProbe probe = probePn532Wiring();
      recordWiringProbe(probe, false);
      if (probe.sda && probe.scl) {
        delay(kPn532PowerUpMs);
        return true;
      }
    }
    return static_cast<int32_t>(millis() - nextPn532AttemptAt) >= 0;
  }
  if (recovering) return now - lastPn532AttemptAt >= kRecoveryAttemptMs;
  return static_cast<int32_t>(now - nextPn532AttemptAt) >= 0;
}

// The only task that talks to the PN532: start-up, scans and writes.
// It is on the task watchdog: if it ever stops looping for
// kTaskWatchdogTimeoutMs, the chip restarts (and reports task_watchdog).
void runNfcPollTask(void *parameter) {
  (void)parameter;
  const bool watched = esp_task_wdt_add(nullptr) == ESP_OK;
  if (!watched) Serial.println("NFC_TASK_WATCHDOG_UNAVAILABLE");
  for (;;) {
    if (watched) esp_task_wdt_reset();
    workerHeartbeatAt = millis();
#if ARBOR_BOARD_OBSIDIAN
    serviceObsidianNfcTask();  // Beeps and bring-up commands, between polls.
#endif
    if (pn532ResetTestRequested.load() && !kNfcDisabledForWiringTest) {
      runPn532ResetTest();
    } else if (pn532Recovering.load()) {
      if (millis() - pn532RecoveringSince.load() >= kPn532RideThroughMs) {
        endRideThrough();
      } else if (!kNfcDisabledForWiringTest && pn532AttemptDue(true) && initializePn532()) {
        finishRideThrough();
      }
    } else if (!pn532Ready) {
      failQueuedWrite("The NFC reader is not ready; the tag was not written.");
      if (!kNfcDisabledForWiringTest && pn532AttemptDue(false)) initializePn532();
    } else {
      if (!runQueuedWrite()) pollTag();
      if (pn532.transportHealthy) {
        readerFailures = 0;
      } else if (pn532.failure == SafePn532::Failure::NoAck) {
        startRideThrough("no_ack");
      } else if (pn532.failure == SafePn532::Failure::SettingsLost) {
        startRideThrough("pn532_restarted");
      } else if (++readerFailures >= kReaderFailureLimit) {
        startRideThrough("faults");
      }
    }
    vTaskDelay(pdMS_TO_TICKS(pn532Ready ? kScanIntervalMs : pn532Recovering ? 20 : 100));
  }
}

bool writeClassicBlocks(const uint8_t memory[kSafeMemoryBytes]) {
  for (uint8_t index = 0; index < kClassicDataBlockCount; ++index) {
    if (!pn532.writeBlock(kClassicFirstBlock + index, memory + (index * 16))) {
      return false;
    }
  }
  return true;
}

bool restoreClassic(const uint8_t *uid, uint8_t uidLength,
                    const uint8_t backup[kSafeMemoryBytes]) {
  uint8_t verified[kSafeMemoryBytes] = {0};
  return authenticateClassic(uid, uidLength) && writeClassicBlocks(backup) &&
         readClassicMemory(uid, uidLength, verified) &&
         memcmp(backup, verified, kSafeMemoryBytes) == 0;
}

bool buildReaderRecord(const String &kind, const String &value,
                          uint8_t memory[kSafeMemoryBytes]) {
  const size_t valueLength = value.length();
  if (valueLength == 0 || valueLength > kMaxValueBytes) {
    return false;
  }
  memset(memory, 0, kSafeMemoryBytes);
  memcpy(memory, kRecordMagic, sizeof(kRecordMagic));
  memory[8] = kind == "url" ? 2 : 1;
  memory[9] = static_cast<uint8_t>(valueLength);
  memcpy(memory + 10, value.c_str(), valueLength);
  const uint16_t crc = crc16Ccitt(memory, 46);
  memory[46] = crc & 0xFF;
  memory[47] = (crc >> 8) & 0xFF;
  return true;
}

bool writeClassicRecord(const uint8_t *uid, uint8_t uidLength,
                        const String &kind, const String &value,
                        uint8_t verified[kSafeMemoryBytes], String &error) {
  uint8_t backup[kSafeMemoryBytes] = {0};
  uint8_t target[kSafeMemoryBytes] = {0};
  if (!readClassicMemory(uid, uidLength, backup) || !classicCanWrite()) {
    error = "The MIFARE user sector is not writable with its factory-default key.";
    return false;
  }
  if (!buildReaderRecord(kind, value, target)) {
    error = "The record does not fit in the safe MIFARE user blocks.";
    return false;
  }
  if (!writeClassicBlocks(target) ||
      !readClassicMemory(uid, uidLength, verified) ||
      memcmp(target, verified, kSafeMemoryBytes) != 0) {
    const bool restored = restoreClassic(uid, uidLength, backup);
    error = restored ? "Write verification failed; the original user blocks were restored."
                     : "Write verification failed and the tag was removed before rollback completed.";
    return false;
  }
  return true;
}

void chooseUriPrefix(const String &value, uint8_t &prefix, String &body) {
  String lower = value;
  lower.toLowerCase();
  if (lower.startsWith("https://www.")) {
    prefix = 0x02;
    body = value.substring(12);
  } else if (lower.startsWith("http://www.")) {
    prefix = 0x01;
    body = value.substring(11);
  } else if (lower.startsWith("https://")) {
    prefix = 0x04;
    body = value.substring(8);
  } else if (lower.startsWith("http://")) {
    prefix = 0x03;
    body = value.substring(7);
  } else {
    prefix = 0x00;
    body = value;
  }
}

bool buildType2Ndef(const String &kind, const String &value,
                    uint8_t memory[kSafeMemoryBytes]) {
  memset(memory, 0, kSafeMemoryBytes);
  size_t offset = 0;
  memory[offset++] = 0x03;
  const size_t tlvLengthOffset = offset++;
  const size_t messageStart = offset;
  memory[offset++] = 0xD1;
  memory[offset++] = 0x01;

  if (kind == "url") {
    uint8_t prefix = 0;
    String body;
    chooseUriPrefix(value, prefix, body);
    const size_t payloadLength = 1 + body.length();
    if (offset + 2 + payloadLength + 1 > kSafeMemoryBytes || payloadLength > 255) {
      return false;
    }
    memory[offset++] = static_cast<uint8_t>(payloadLength);
    memory[offset++] = 'U';
    memory[offset++] = prefix;
    memcpy(memory + offset, body.c_str(), body.length());
    offset += body.length();
  } else {
    const size_t payloadLength = 3 + value.length();
    if (offset + 2 + payloadLength + 1 > kSafeMemoryBytes || payloadLength > 255) {
      return false;
    }
    memory[offset++] = static_cast<uint8_t>(payloadLength);
    memory[offset++] = 'T';
    memory[offset++] = 0x02;
    memory[offset++] = 'e';
    memory[offset++] = 'n';
    memcpy(memory + offset, value.c_str(), value.length());
    offset += value.length();
  }

  memory[tlvLengthOffset] = static_cast<uint8_t>(offset - messageStart);
  memory[offset++] = 0xFE;
  return offset <= kSafeMemoryBytes;
}

bool writeType2Pages(const uint8_t memory[kSafeMemoryBytes], bool safeCommit) {
  uint8_t emptyFirstPage[4] = {0x03, 0x00, 0x00, 0x00};
  if (safeCommit && !pn532.writePage(kType2FirstPage, emptyFirstPage)) {
    return false;
  }
  for (uint8_t page = kType2FirstPage + 1; page <= kType2LastPage; ++page) {
    const size_t offset = static_cast<size_t>(page - kType2FirstPage) * 4;
    if (!pn532.writePage(page, memory + offset)) {
      return false;
    }
  }
  return pn532.writePage(kType2FirstPage, memory);
}

bool restoreType2(const uint8_t backup[kSafeMemoryBytes]) {
  uint8_t verified[kSafeMemoryBytes] = {0};
  return writeType2Pages(backup, false) && readType2Memory(verified) &&
         memcmp(backup, verified, kSafeMemoryBytes) == 0;
}

bool writeType2Record(const String &kind, const String &value,
                      uint8_t verified[kSafeMemoryBytes], String &error) {
  uint8_t backup[kSafeMemoryBytes] = {0};
  uint8_t target[kSafeMemoryBytes] = {0};
  if (!readType2Memory(backup)) {
    error = "The NTAG/Ultralight safe user pages could not be read.";
    return false;
  }
  if (!type2CanWrite(backup)) {
    error = "The tag is not verified as unlocked, unprotected and NDEF-formatted.";
    return false;
  }
  if (!buildType2Ndef(kind, value, target)) {
    error = "The NDEF record does not fit in pages 4–15.";
    return false;
  }
  if (!writeType2Pages(target, true) || !readType2Memory(verified) ||
      memcmp(target, verified, kSafeMemoryBytes) != 0) {
    const bool restored = restoreType2(backup);
    error = restored ? "Write verification failed; the original safe pages were restored."
                     : "Write verification failed and the tag was removed before rollback completed.";
    return false;
  }
  return true;
}

const char *writeStateName(WriteState state) {
  switch (state) {
    case WriteState::Queued: return "queued";
    case WriteState::Running: return "running";
    case WriteState::Done: return "done";
    case WriteState::Failed: return "failed";
    default: return "idle";
  }
}

void finishWrite(uint32_t id, bool ok, const String &message) {
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  if (writeJob.id == id) {
    writeJob.state = ok ? WriteState::Done : WriteState::Failed;
    writeJob.value = "";
  }
  operationHasResult = true;
  operationOk = ok;
  operationMessage = message;
  xSemaphoreGive(stateMutex);
}

void failQueuedWrite(const String &message) {
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  const bool queued = writeJob.state == WriteState::Queued;
  const uint32_t id = writeJob.id;
  xSemaphoreGive(stateMutex);
  if (queued) finishWrite(id, false, message);
}

// Runs one queued write on the NFC task. Returns false when nothing was queued.
bool runQueuedWrite() {
  WriteJob job;
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  if (writeJob.state == WriteState::Queued) {
    writeJob.state = WriteState::Running;
    job = writeJob;
    operationMessage = "Writing; keep the tag in place.";
  }
  xSemaphoreGive(stateMutex);
  if (job.state != WriteState::Running) return false;

  uint8_t freshUid[10] = {0};
  uint8_t freshUidLength = 0;
  if (!selectTag(freshUid, &freshUidLength, kTagScanTimeoutMs) ||
      uidToString(freshUid, freshUidLength) != job.uid) {
    xSemaphoreTake(stateMutex, portMAX_DELAY);
    tag.present = false;
    xSemaphoreGive(stateMutex);
    finishWrite(job.id, false, "The confirmed tag moved or a different tag is on the antenna.");
    return true;
  }

  uint8_t verified[kSafeMemoryBytes] = {0};
  String writeError;
  const arbor::Family family = arbor::family(pn532.identity);
  if (family == arbor::Family::Unknown) {
    finishWrite(job.id, false, "This card type cannot be written. Use a MIFARE Classic or NTAG tag.");
    return true;
  }
  const bool classic = family == arbor::Family::Classic;
  const bool success = classic
      ? writeClassicRecord(freshUid, freshUidLength, job.kind, job.value, verified, writeError)
      : writeType2Record(job.kind, job.value, verified, writeError);
  if (!success) {
    finishWrite(job.id, false, writeError);
    return true;
  }

  xSemaphoreTake(stateMutex, portMAX_DELAY);
  tag.present = true;
  tag.writable = true;
  tag.uid = job.uid;
  tag.uidLength = freshUidLength;
  memcpy(tag.uidBytes, freshUid, freshUidLength);
  tag.family = classic ? "MIFARE Classic / S50" : "NTAG / MIFARE Ultralight";
  tag.dataKind = job.kind;
  tag.data = job.value;
  tag.rawHex = bytesToHex(verified, sizeof(verified), 16);
  tag.message = classic
                    ? "Record written and read back successfully."
                    : "NFC Forum NDEF record written and read back successfully.";
  tag.lastSeenAt = millis();
  tag.lastFullReadAt = millis();
  ++tag.sequence;
  xSemaphoreGive(stateMutex);
  finishWrite(job.id, true, "Tag written and verified against UID " + job.uid + ".");
  return true;
}

esp_err_t sendJson(httpd_req_t *req, int statusCode, JsonDocument &document) {
  String body;
  body.reserve(measureJson(document));
  serializeJson(document, body);
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
  return sendResponse(req, statusCode, "application/json; charset=utf-8", body.c_str(), body.length());
}

esp_err_t sendError(httpd_req_t *req, int statusCode, const String &message) {
  JsonDocument document;
  document["ok"] = false;
  document["message"] = message;
  return sendJson(req, statusCode, document);
}

String pn532FirmwareString() {
  if (!pn532Ready) {
    return "unavailable";
  }
#if ARBOR_BOARD_OBSIDIAN
  // PN7160 CORE_RESET_NTF firmware bytes, as NXP writes them (e.g. 12.50.05).
  char text[12];
  snprintf(text, sizeof(text), "%02X.%02X.%02X", static_cast<unsigned>((pn532Version >> 16) & 0xFF),
           static_cast<unsigned>((pn532Version >> 8) & 0xFF), static_cast<unsigned>(pn532Version & 0xFF));
  return String(text);
#else
  const uint8_t major = (pn532Version >> 16) & 0xFF;
  const uint8_t minor = (pn532Version >> 8) & 0xFF;
  return String(major) + "." + String(minor);
#endif
}

void updateChipTemperature() {
  const unsigned long now = millis();
  if (temperatureSampled &&
      now - temperatureSampledAt < kTemperatureSampleIntervalMs) {
    return;
  }
  temperatureSampledAt = now;
  temperatureSampled = true;
  chipTemperatureC = NAN;
#if SOC_TEMP_SENSOR_SUPPORTED
  if (chipTemperatureSensor == nullptr) {
    temperature_sensor_config_t config =
        TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
    if (temperature_sensor_install(&config, &chipTemperatureSensor) != ESP_OK) {
      chipTemperatureSensor = nullptr;
      return;
    }
  }
  // Read only on demand, then turn the sensor off between cached samples.
  if (temperature_sensor_enable(chipTemperatureSensor) == ESP_OK) {
    float value = NAN;
    if (temperature_sensor_get_celsius(chipTemperatureSensor, &value) == ESP_OK &&
        isfinite(value)) {
      chipTemperatureC = roundf(value * 10.0f) / 10.0f;
    }
    temperature_sensor_disable(chipTemperatureSensor);
  }
#endif
  // The original ESP32 has no calibrated sensor: temperatureRead() returned
  // ~80 °C at room temperature on this board, so it stays unavailable (null).
}


#if ARBOR_DIRECT_TRANSPORT
void directUnavailable(const char *reason) {
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  controllerReady = false;
  directLastReason = reason;
  ++directFailures;
  xSemaphoreGive(stateMutex);
}

void runDirectGatewayTask(void *parameter) {
  (void)parameter;
  uint32_t counter = 0;
  uint32_t nextPollAt = 0;
  uint32_t lastScan = 0;
  // Maintain the verified TLS session; don't repeat a handshake for every heartbeat.
  WiFiClientSecure tls;
  tls.setCACert(kDirectGatewayCa);
  tls.setHandshakeTimeout(3);
  HTTPClient http;
  http.setConnectTimeout(1200);
  http.setTimeout(2300);
  http.setReuse(true);
  if (!http.begin(tls, kDirectGatewayUrl)) {
    directUnavailable("https_setup_failed");
    vTaskDelete(nullptr);
    return;
  }
  const char *headers[] = {"X-Arbor-Signature"};
  http.collectHeaders(headers, 1);
  for (;;) {
    const uint32_t now = millis();
    xSemaphoreTake(stateMutex, portMAX_DELAY);
    const bool pending = accessLeds.state() == arbor::AccessState::Checking;
    const uint32_t currentScan = accessScanId;
    xSemaphoreGive(stateMutex);
    if (now < nextPollAt && !(pending && currentScan != lastScan)) {
      vTaskDelay(pdMS_TO_TICKS(20));
      continue;
    }
    nextPollAt = now + 650;
    if (WiFi.status() != WL_CONNECTED || !controllerLinkKeyReady || time(nullptr) < 1700000000) {
      directUnavailable("waiting_wifi_key_or_clock");
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }
    if (counter == 0xffffffff) {
      directUnavailable("counter_exhausted_reboot_required");
      vTaskDelay(pdMS_TO_TICKS(1000));
      continue;
    }
    JsonDocument request;
    uint8_t randomBytes[16];
    esp_fill_random(randomBytes, sizeof(randomBytes));
    char nonce[33];
    for (size_t i = 0; i < sizeof(randomBytes); ++i) snprintf(nonce + i*2, 3, "%02x", randomBytes[i]);
    const uint32_t started = millis();
    xSemaphoreTake(stateMutex, portMAX_DELAY);
    const String session = accessSession;
    request["type"] = "reader_poll";
    request["session"] = session;
    request["nonce"] = nonce;
    request["counter"] = ++counter;
    request["scan_id"] = accessScanId;
    lastScan = accessScanId;
    const bool waiting = accessLeds.state() == arbor::AccessState::Checking;
    request["pending"] = waiting;
    request["reader_ready"] = readerHealthy();
    request["uid"] = waiting ? accessUid : "";
    request["uptime_ms"] = started;
    ++directPolls;
    xSemaphoreGive(stateMutex);
    String body, signature;
    serializeJson(request, body);
    if (!controllerMac(String("reader-poll\n") + body, signature)) {
      directUnavailable("request_mac_failed");
      continue;
    }
    http.addHeader("Content-Type", "application/json");
    http.addHeader("X-Arbor-Signature", signature);
    const int code = http.POST(body);
    String replyBody;
    String replySignature;
    if (code == 200 && http.getSize() > 0 && http.getSize() <= 2048) {
      replyBody = http.getString();
      replySignature = http.header("X-Arbor-Signature");
    }
    const uint32_t elapsed = millis() - started;
    String expected;
    JsonDocument reply;
    const bool valid = code == 200 && replyBody.length() > 0 && replyBody.length() <= 2048 &&
        controllerMac(String("gateway-reply\n") + replyBody, expected) &&
        controllerSignatureMatches(expected, replySignature) &&
        !deserializeJson(reply, replyBody) &&
        String(reply["type"] | "") == "gateway_reply" &&
        String(reply["session"] | "") == session && String(reply["nonce"] | "") == nonce &&
        reply["counter"].is<uint32_t>() && reply["counter"].as<uint32_t>() == counter &&
        reply["ready"].is<bool>() && elapsed < 3000;
    if (!valid) {
      tls.stop();
      directUnavailable("https_or_reply_invalid");
      vTaskDelay(pdMS_TO_TICKS(300));
      continue;
    }
    xSemaphoreTake(stateMutex, portMAX_DELAY);
    directLastReplyAt = millis();
    // A verified gateway reply proves Wi-Fi, TLS and the link key: the same
    // proof OtaHealth needs as a signed command over HTTP.
    controllerAcceptedSinceBoot = true;
    directLastRttMs = elapsed;
    directLastReason = String(reply["reason"] | "unknown");
    xSemaphoreGive(stateMutex);
    JsonDocument status;
    status["type"] = "controller_status";
    status["session"] = session;
    status["ready"] = reply["ready"].as<bool>();
    applyControllerMessage(status);
    if (reply["ready"].as<bool>() && reply["command"].is<JsonObject>()) {
      JsonDocument command;
      command.set(reply["command"]);
      command["session"] = session;
      // Bind to THIS scan and conservatively remove the full network round trip.
      bool commandValid = command["scan_id"].is<uint32_t>() &&
          command["scan_id"].as<uint32_t>() == request["scan_id"].as<uint32_t>();
      if (String(command["decision"] | "") == "approved") {
        const uint32_t grant = command["grant_ms"] | 0U;
        if (grant == 0 || grant > 2000 || grant <= elapsed + 50) commandValid = false;
        else {
          const uint32_t remaining = grant - elapsed - 50;
          command["grant_ms"] = remaining;
          command["valid_until_ms"] = millis() + remaining;
        }
      }
      if (commandValid) {
        const bool accepted = applyControllerMessage(command);
        Serial.printf("DIRECT_DECISION scan=%lu accepted=%s\n", static_cast<unsigned long>(lastScan), accepted ? "true" : "false");
      }
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}
#endif  // ARBOR_DIRECT_TRANSPORT

// Browser-facing routes answer only to this reader's own names (DNS
// rebinding defence); see arbor::hostAllowed.
bool adminHostAllowed(httpd_req_t *req) {
  const String ip = WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : String();
  return arbor::hostAllowed(requestHeader(req, "Host"), deviceHostname, ip, deviceDomain);
}

// With a link key the reader is a deployed access reader: the open admin
// page shows no badge UIDs or tag contents and cannot write, unless the
// controller opened a maintenance window. Without a key it is a workbench.
bool adminUnlocked() {
  if (!controllerLinkKeyReady) return true;
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  const bool open = maintenance.active(millis());
  xSemaphoreGive(stateMutex);
  return open;
}

esp_err_t rejectHost(httpd_req_t *req) {
  return sendResponse(req, 403, "text/plain; charset=utf-8", "Unknown host\n", 13);
}

void addWifiDiagnostics(JsonDocument &document);  // Defined with the Wi-Fi state below.

esp_err_t handleStatus(httpd_req_t *req) {
  if (!adminHostAllowed(req)) return rejectHost(req);
  ++statusRequests;
  const bool unlocked = adminUnlocked();
  updateChipTemperature();
  JsonDocument document;
  document["app"] = "ARBOR reader";
  document["version"] = kAppVersion;
  document["uptime_ms"] = millis();
  document["ip"] = WiFi.localIP().toString();
  document["wifi_rssi"] = WiFi.RSSI();
  addWifiDiagnostics(document);
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  JsonObject direct = document["direct_gateway"].to<JsonObject>();
  direct["enabled"] = kDirectTransport;
#if ARBOR_DIRECT_TRANSPORT
  direct["endpoint"] = kDirectGatewayUrl;
#endif
  direct["polls"] = directPolls;
  direct["failures"] = directFailures;
  direct["last_reply_age_ms"] = directLastReplyAt ? millis() - directLastReplyAt : 0xffffffff;
  direct["last_rtt_ms"] = directLastRttMs;
  direct["reason"] = directLastReason;
  direct["clock_ready"] = time(nullptr) >= 1700000000;
  xSemaphoreGive(stateMutex);
  document["admin"]["locked"] = !unlocked;
  document["admin"]["controller_mode"] = controllerLinkKeyReady;
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  document["admin"]["maintenance_ms"] = maintenance.remainingMs(millis());
  addDeviceDiagnostics(document["device"].to<JsonObject>());
  xSemaphoreGive(stateMutex);
  document["wifi_persisted"] = wifiCredentialsStored;
  document["wifi_source"] =
      wifiConnectedFromStoredCredentials ? "stored" : "provisioned";

  JsonObject system = document["system"].to<JsonObject>();
  system["chip"] = ESP.getChipModel();
  system["cpu_mhz"] = ESP.getCpuFreqMHz();
  system["free_heap_bytes"] = ESP.getFreeHeap();
  system["min_free_heap_bytes"] = ESP.getMinFreeHeap();
  system["status_requests"] = statusRequests;
  if (isfinite(chipTemperatureC)) {
    system["temperature_c"] = chipTemperatureC;
  } else {
    system["temperature_c"] = nullptr;
  }
  system["temperature_age_ms"] = millis() - temperatureSampledAt;
  system["temperature_sample_interval_ms"] = kTemperatureSampleIntervalMs;

  JsonObject reader = document["pn532"].to<JsonObject>();
#if ARBOR_BOARD_OBSIDIAN
  reader["controller"] = "PN7160";  // The key stays "pn532" for the admin page.
#endif
  reader["ready"] = readerHealthy();
  reader["fault"] = currentReaderFault();
  reader["needs_power_cycle"] = readerNeedsPowerCycle();
  reader["power_switch"] = kPn532PowerPin >= 0;
  reader["power_cycles"] = pn532PowerCycles;
  reader["reset_pin"] = kPn532ResetPin >= 0;
  reader["reset_gpio"] = kPn532ResetPin;
  if (kPn532ResetPin >= 0) reader["reset_line_high"] = digitalRead(kPn532ResetPin) == HIGH;
  reader["hard_resets"] = pn532HardResets;
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  reader["recovering"] = pn532Recovering.load();
  reader["recoveries"] = pn532Recoveries;
  reader["disconnects"] = pn532Disconnects;
  reader["last_disconnect_ms"] = lastPn532DisconnectAt;
  if (wiringProbe.ran) {
    JsonObject wiring = reader["wiring"].to<JsonObject>();
    wiring["sda_pullup"] = wiringProbe.sda;
    wiring["scl_pullup"] = wiringProbe.scl;
    if (kPn532ResetPin >= 0) wiring["rst_pullup"] = wiringProbe.rst;
    wiring["trusted"] = wiringProbe.trusted;
    wiring["at_ms"] = wiringProbe.at;
  }
  if (resetTestResult.ran) {
    JsonObject test = reader["reset_test"].to<JsonObject>();
    test["silenced"] = resetTestResult.silenced;
    test["recovered"] = resetTestResult.recovered;
    test["passed"] = resetTestResult.silenced && resetTestResult.recovered;
    test["at_ms"] = resetTestResult.at;
  }
  xSemaphoreGive(stateMutex);
  reader["firmware"] = pn532FirmwareString();
  reader["address_ack"] = pn532AddressError == 0;
  reader["address_error"] = pn532AddressError;
  reader["sda_pin"] = kSdaPin;
  reader["scl_pin"] = kSclPin;
  reader["retry_interval_ms"] = pn532RetryDelayMs;
  reader["init_attempts"] = pn532InitAttempts;
  reader["worker_age_ms"] = millis() - workerHeartbeatAt.load();
  reader["sda_idle_high"] = sdaIdleHigh;
  reader["scl_idle_high"] = sclIdleHigh;

  xSemaphoreTake(stateMutex, portMAX_DELAY);
#if ARBOR_ACCESS_CONTROLLER
  JsonObject leds = document["leds"].to<JsonObject>();
  leds["mode"] = "controller";
#if ARBOR_BOARD_OBSIDIAN
  leds["bar_pin"] = arbor::obsidian::kLedDataPin;
  leds["lit_channels"] = ledBar.lit();
  leds["cap"] = currentLedCap();
#else
  leds["red_pin"] = kAccessRedPin;
  leds["yellow_pin"] = kAccessYellowPin;
  leds["green_pin"] = kAccessGreenPin;
#endif
  leds["state"] = lastLedSystemIssue ? "issue" : accessStateName(accessLeds.state());
  leds["red"] = lastLedOutput.red;
  leds["yellow"] = lastLedOutput.yellow;
  leds["green"] = lastLedOutput.green;
  leds["controller_seen"] = controllerSeen;
  leds["controller_ready"] = controllerReady;
  leds["controller_reply_age_ms"] = controllerSeen ? millis() - controllerLastSeenAt : 0xffffffff;
  leds["scan_id"] = accessScanId;
  leds["identifying"] = accessLeds.identifying(millis());
#if !ARBOR_BOARD_OBSIDIAN
  JsonObject levels = leds["pin_levels"].to<JsonObject>();
  levels["red"] = digitalRead(kAccessRedPin) == HIGH;
  levels["yellow"] = digitalRead(kAccessYellowPin) == HIGH;
  levels["green"] = digitalRead(kAccessGreenPin) == HIGH;
#endif
#endif
  JsonObject scan = reader["scan"].to<JsonObject>();
  scan["attempts"] = scanAttempts;
  scan["successes"] = scanSuccesses;
  scan["in_progress"] = scanInProgress;
  scan["current_started_ms"] = currentScanStartedAt;
  scan["last_attempt_ms"] = lastScanAt;
  scan["last_duration_ms"] = lastScanDurationMs;
  scan["last_success_ms"] = lastScanSuccessAt;
  scan["activation_retries"] = kPassiveActivationRetries;
  scan["i2c_timeout_ms"] = kRuntimeI2cTimeoutMs;

  JsonObject tagObject = document["tag"].to<JsonObject>();
  // Locked: presence and type only. A badge UID is an access credential.
  const bool showTag = tag.present && unlocked;
  tagObject["present"] = tag.present;
  tagObject["writable"] = showTag && tag.writable;
  tagObject["uid"] = showTag ? tag.uid : "";
  tagObject["family"] = tag.present ? tag.family : "";
  tagObject["data_kind"] = showTag ? tag.dataKind : "none";
  tagObject["data"] = showTag ? tag.data : "";
  tagObject["raw_hex"] = showTag ? tag.rawHex : "";
  tagObject["message"] = unlocked ? tag.message : String("Tag details are hidden on a deployed reader.");
  tagObject["sequence"] = tag.sequence;

  JsonObject operation = document["operation"].to<JsonObject>();
  if (operationHasResult) {
    operation["ok"] = operationOk;
  } else {
    operation["ok"] = nullptr;
  }
  // Write results name the tag's UID.
  operation["message"] = unlocked ? operationMessage : String(operationOk ? "OK" : "Failed");
  operation["write_id"] = writeJob.id;
  operation["write_state"] = writeStateName(writeJob.state);
  xSemaphoreGive(stateMutex);
  return sendJson(req, 200, document);
}

// Validates and queues a write, then returns 202 at once. The NFC task performs
// it between scans and reports the result through /api/status `operation`.
esp_err_t handleWrite(httpd_req_t *req) {
  if (!adminHostAllowed(req)) return rejectHost(req);
  if (!arbor::originAllowed(requestHeader(req, "Origin"), requestHeader(req, "Host"))) {
    return sendError(req, 403, "Cross-site write refused.");
  }
  if (!adminUnlocked()) {
    return sendError(req, 403, "Writing is locked on a deployed reader. Open a maintenance window from the gateway.");
  }
  if (otaInProgress) {
    return sendError(req, 409, "The reader is updating. Retry after it restarts.");
  }
  if (!requestHeader(req, "Content-Type").startsWith("application/json")) {
    return sendError(req, 415, "Send the write request as application/json.");
  }
  if (req->content_len > kMaxWriteBodyBytes) {
    return sendError(req, 413, "The write request is too large.");
  }
  String body;
  if (!readRequestBody(req, kMaxWriteBodyBytes, body)) {
    return sendError(req, 400, "The write request body did not arrive.");
  }

  JsonDocument request;
  const DeserializationError parseError = deserializeJson(request, body);
  if (parseError) {
    return sendError(req, 400, "The write request is not valid JSON.");
  }

  const String expectedUid = request["uid"] | "";
  const String kind = request["kind"] | "";
  String value = request["value"] | "";
  const bool confirmed = request["confirm"] | false;

  if (!confirmed || expectedUid.isEmpty()) {
    return sendError(req, 400, "The exact tag UID and explicit confirmation are required.");
  }
  if (kind != "text" && kind != "url") {
    return sendError(req, 400, "Record type must be text or URL.");
  }
  if (kind == "url") {
    value.trim();
    String lower = value;
    lower.toLowerCase();
    if (!lower.startsWith("http://") && !lower.startsWith("https://")) {
      return sendError(req, 400, "A URL must start with http:// or https://.");
    }
  }
  if (value.isEmpty() || value.length() > kMaxValueBytes) {
    return sendError(req, 400, "Content must be between 1 and 36 UTF-8 bytes.");
  }
  if (!readerHealthy()) {
    return sendError(req, 503, "The NFC reader is not ready. Retry once it reports ready.");
  }

  xSemaphoreTake(stateMutex, portMAX_DELAY);
  if (writeJob.state == WriteState::Queued || writeJob.state == WriteState::Running) {
    xSemaphoreGive(stateMutex);
    return sendError(req, 409, "Another write is still in progress. Wait for its result.");
  }
  const bool tagMatches =
      tag.present && tag.writable && expectedUid == tag.uid &&
      millis() - tag.lastSeenAt <= kTagPresentWindowMs;
  if (!tagMatches) {
    xSemaphoreGive(stateMutex);
    return sendError(req, 409, "The writable tag is no longer in the field. Scan it again and retry.");
  }
  writeJob.state = WriteState::Queued;
  writeJob.id = ++writeJobSequence;
  writeJob.uid = expectedUid;
  writeJob.kind = kind;
  writeJob.value = value;
  const uint32_t id = writeJob.id;
  operationHasResult = false;
  operationMessage = "Write queued; keep the tag in place.";
  xSemaphoreGive(stateMutex);

  JsonDocument response;
  response["ok"] = true;
  response["accepted"] = true;
  response["write_id"] = id;
  response["uid"] = expectedUid;
  response["message"] = "Write queued; keep the tag in place.";
  return sendJson(req, 202, response);
}

bool acceptsGzip(String encodings) {
  encodings.toLowerCase();
  while (!encodings.isEmpty()) {
    const int comma = encodings.indexOf(',');
    String item = comma < 0 ? encodings : encodings.substring(0, comma);
    encodings = comma < 0 ? "" : encodings.substring(comma + 1);
    item.trim();
    const int semicolon = item.indexOf(';');
    String name = semicolon < 0 ? item : item.substring(0, semicolon);
    name.trim();
    if (name != "gzip") continue;
    const int quality = item.indexOf("q=", semicolon < 0 ? 0 : semicolon);
    return quality < 0 || item.substring(quality + 2).toFloat() > 0;
  }
  return false;
}

esp_err_t handleRoot(httpd_req_t *req) {
  if (!adminHostAllowed(req)) return rejectHost(req);
  httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
  httpd_resp_set_hdr(req, "ETag", kWebUiEtag);
  httpd_resp_set_hdr(req, "Vary", "Accept-Encoding");
  httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
  if (requestHeader(req, "If-None-Match") == kWebUiEtag) {
    return sendResponse(req, 304, nullptr, nullptr, 0);
  }
  if (acceptsGzip(requestHeader(req, "Accept-Encoding"))) {
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    return sendResponse(req, 200, "text/html; charset=utf-8",
                        reinterpret_cast<const char *>(kWebUiGzip), sizeof(kWebUiGzip));
  }
  return sendResponse(req, 200, "text/html; charset=utf-8", kWebUi, strlen(kWebUi));
}

esp_err_t handleHealth(httpd_req_t *req) {
  const bool healthy = readerHealthy();
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  const char *body = healthy ? "ok\n" : "pn532 unavailable\n";
  return sendResponse(req, healthy ? 200 : 503, "text/plain; charset=utf-8", body, strlen(body));
}

esp_err_t handleNotFound(httpd_req_t *req, httpd_err_code_t error) {
  (void)error;
  return sendResponse(req, 404, "text/plain; charset=utf-8", "Not found\n", 10);
}

bool registerRoute(const char *uri, httpd_method_t method, esp_err_t (*handler)(httpd_req_t *)) {
  httpd_uri_t route = {};
  route.uri = uri;
  route.method = method;
  route.handler = handler;
  return httpd_register_uri_handler(httpServer, &route) == ESP_OK;
}

bool startWebServer() {
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.server_port = 80;
  // Keep HTTP off the NFC core on the dual-core ESP32. The C3 has one core;
  // pinning to core 1 there would fail the FreeRTOS core assertion.
  config.core_id = portNUM_PROCESSORS > 1 ? 1 : tskNO_AFFINITY;
  config.stack_size = 8192;
  config.max_open_sockets = kHttpMaxSockets;
  config.lru_purge_enable = true;
  config.recv_wait_timeout = kHttpRecvTimeoutS;
  config.send_wait_timeout = kHttpSendTimeoutS;
  config.max_uri_handlers = 8;
  if (httpd_start(&httpServer, &config) != ESP_OK) {
    httpServer = nullptr;
    Serial.println("HTTP_SERVER_FAILED");
    return false;
  }
  bool registered = registerRoute("/", HTTP_GET, handleRoot) &&
      registerRoute("/api/status", HTTP_GET, handleStatus) &&
      registerRoute("/api/write", HTTP_POST, handleWrite) &&
      registerRoute("/health", HTTP_GET, handleHealth);
#if ARBOR_ACCESS_CONTROLLER
  registered = registered &&
      registerRoute(kControllerStatePath, HTTP_GET, handleControllerState) &&
      registerRoute(kControllerCommandPath, HTTP_POST, handleNetworkController) &&
      registerRoute(kControllerOtaPath, HTTP_POST, handleControllerOta);
#endif
  registered = registered &&
      httpd_register_err_handler(httpServer, HTTPD_404_NOT_FOUND, handleNotFound) == ESP_OK;
  if (!registered) Serial.println("HTTP_ROUTE_REGISTRATION_FAILED");
  return registered;
}

#if !ARBOR_BOARD_OBSIDIAN
void inspectI2cBus() {
  // Match the PN532's proven cold-start path: start I²C only after the
  // module's power-on delay, then let Adafruit_PN532 perform the first bus
  // transaction. Driving recovery clocks while the chip is still waking can
  // leave this board stretching SCL indefinitely.
  // A prior timed-out transaction can leave the ESP I2C peripheral driving low.
  // Detach it on retry. Only release (never push HIGH against) an external slave.
  if (pn532InitAttempts > 1) {
    Wire.end();
    pinMode(kSdaPin, INPUT_PULLUP);
    pinMode(kSclPin, INPUT_PULLUP);
    delay(100);
    if (digitalRead(kSclPin) == HIGH && digitalRead(kSdaPin) == LOW) {
      pinMode(kSclPin, OUTPUT_OPEN_DRAIN);
      digitalWrite(kSclPin, HIGH);
      for (uint8_t i = 0; i < 9 && digitalRead(kSdaPin) == LOW; ++i) {
        digitalWrite(kSclPin, LOW); delayMicroseconds(10);
        digitalWrite(kSclPin, HIGH);
        const uint32_t waitAt = millis();
        while (digitalRead(kSclPin) == LOW && millis() - waitAt < 100) delay(1);
        if (digitalRead(kSclPin) == LOW) break;
        delayMicroseconds(10);
      }
      // Generate STOP only when the slave has actually released SCL.
      if (digitalRead(kSclPin) == HIGH) {
        pinMode(kSdaPin, OUTPUT_OPEN_DRAIN); digitalWrite(kSdaPin, LOW);
        delayMicroseconds(10); digitalWrite(kSdaPin, HIGH);
      }
      pinMode(kSdaPin, INPUT_PULLUP); pinMode(kSclPin, INPUT_PULLUP);
    }
  }
  Wire.begin(kSdaPin, kSclPin, 100000);
  Wire.setTimeOut(2000);
  delay(5);
  sdaIdleHigh = digitalRead(kSdaPin) == HIGH;
  sclIdleHigh = digitalRead(kSclPin) == HIGH;
  // Do not issue an address-only probe here. The PN532 is asleep after a
  // power cycle and uses clock stretching while SAMConfig wakes it. A generic
  // scanner transaction can leave this module waiting on the bus before the
  // library has a chance to perform its supported wake-up sequence.
  pn532AddressError = 0xFF;
}

bool consumePn532ConfigResponse() {
  // Adafruit_PN532::setPassiveActivationRetries() waits until the PN532 has
  // produced its RFConfiguration response but does not consume that frame.
  // Read the complete I2C status byte plus the 9-byte D5 33 response before
  // issuing InListPassiveTarget, otherwise the first scan can wait forever on
  // the stale configuration response.
  uint8_t frame[10] = {0};
  const size_t received =
      Wire.requestFrom(kPn532Address, sizeof(frame), true);
  if (received != sizeof(frame)) {
    while (Wire.available()) {
      Wire.read();
    }
    return false;
  }
  for (size_t index = 0; index < sizeof(frame); ++index) {
    frame[index] = static_cast<uint8_t>(Wire.read());
  }

  const bool headerValid =
      frame[0] == PN532_I2C_READY && frame[1] == PN532_PREAMBLE &&
      frame[2] == PN532_STARTCODE1 && frame[3] == PN532_STARTCODE2 &&
      frame[4] == 0x02 && static_cast<uint8_t>(frame[4] + frame[5]) == 0 &&
      frame[6] == PN532_PN532TOHOST &&
      frame[7] == PN532_COMMAND_RFCONFIGURATION + 1;
  const bool checksumValid =
      static_cast<uint8_t>(frame[6] + frame[7] + frame[8]) == 0;
  return headerValid && checksumValid && frame[9] == PN532_POSTAMBLE;
}
#endif  // !ARBOR_BOARD_OBSIDIAN

// The NFC task is on the task watchdog; start-up feeds it between steps.
// Harmless (an error return) from a task that is not subscribed.
void feedWatchdog() { esp_task_wdt_reset(); }

#if !ARBOR_BOARD_OBSIDIAN
// Clears a PN532 that holds SCL or SDA low, which bus recovery cannot do and
// an ESP32 restart does not either: a hardware reset if the reset pin is
// wired (tried first), else a power cycle. False if neither pin is wired.
bool resetPn532() {
  if (kPn532ResetPin < 0) return false;
  pinMode(kPn532ResetPin, OUTPUT_OPEN_DRAIN);
  digitalWrite(kPn532ResetPin, LOW);
  delay(50);
  digitalWrite(kPn532ResetPin, HIGH);  // Released: the module's pull-up.
  delay(50);
  ++pn532HardResets;
  Serial.printf("PN532_RESET count=%lu\n", static_cast<unsigned long>(pn532HardResets));
  return true;
}
#endif  // !ARBOR_BOARD_OBSIDIAN

// Does the PN532 module pull this line up? Its pull-ups (to its own 3.3 V)
// outweigh the ESP32's ~45 kOhm internal pull-down; a loose or broken wire,
// or a module without power, lets the pull-down take the line LOW. Wire's
// own internal pull-ups hide both, which is why an open wire otherwise looks
// exactly like a silent PN532.
bool linePulledUp(uint8_t pin) {
  pinMode(pin, INPUT_PULLDOWN);
  delay(2);
  bool high = true;
  for (uint8_t sample = 0; sample < 3 && high; ++sample) {
    high = digitalRead(pin) == HIGH;
    delayMicroseconds(50);
  }
  return high;
}

// Probes SDA, SCL and (if wired) the reset line on an idle bus, then puts
// every pin back as it was. Runs on the NFC task only. A line that is pulled
// up never moves, so the probe cannot clock or start anything on the bus.
WiringProbe probePn532Wiring() {
  Wire.end();
  WiringProbe probe;
  probe.ran = true;
  probe.sda = linePulledUp(kSdaPin);
  probe.scl = linePulledUp(kSclPin);
  probe.rst = kPn532ResetPin >= 0 && linePulledUp(kPn532ResetPin);
  pinMode(kSdaPin, INPUT_PULLUP);
  pinMode(kSclPin, INPUT_PULLUP);
  if (kPn532ResetPin >= 0) {
    pinMode(kPn532ResetPin, OUTPUT_OPEN_DRAIN);
    digitalWrite(kPn532ResetPin, HIGH);  // Released.
  }
  Wire.begin(kSdaPin, kSclPin, 100000);
  Wire.setTimeOut(2000);
  probe.at = millis();
  return probe;
}

// Stores a probe. One taken while the PN532 is answering is the reference:
// if it shows SDA or SCL without a pull-up, this module has none, and a
// floating line can no longer be blamed on a wire.
void recordWiringProbe(const WiringProbe &probe, bool pn532Answering) {
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  const bool trusted = wiringProbe.trusted && (!pn532Answering || (probe.sda && probe.scl));
  const bool changed = !wiringProbe.ran || wiringProbe.sda != probe.sda ||
                       wiringProbe.scl != probe.scl || wiringProbe.rst != probe.rst;
  wiringProbe = probe;
  wiringProbe.trusted = trusted;
  xSemaphoreGive(stateMutex);
  if (changed) {
    Serial.printf("PN532_WIRING sda_pullup=%u scl_pullup=%u rst_pullup=%u\n", probe.sda,
                  probe.scl, probe.rst);
  }
  if (!trusted) Serial.println("PN532_WIRING untrusted=module_without_pullups");
}

// Proves the reset wire end to end: while RSTPDN is held low the PN532 must
// stop answering (if it still answers, the wire is not on RSTPDN), and after
// release it must start up again. Runs on the NFC task only.
bool initializePn532();
void runPn532ResetTest() {
  pn532ResetTestRequested = false;
  if (kPn532ResetPin < 0) return;
  const uint16_t hold = pn532ResetTestHoldMs.load();
  pn532ResetTestHoldMs = 20;
  // Each step is flushed before the next one, so if a step browns out the
  // board the last line received names it.
  Serial.printf("PN532_RESET_TEST start gpio=%d hold_ms=%u\n", kPn532ResetPin, hold);
  Serial.flush();
  pinMode(kPn532ResetPin, OUTPUT_OPEN_DRAIN);
  digitalWrite(kPn532ResetPin, LOW);
  Serial.println("PN532_RESET_TEST step=asserted");
  Serial.flush();
  delay(hold);
  feedWatchdog();
  // A real command, not an address probe: safe if the wire is wrong and the
  // PN532 is awake. In reset it cannot acknowledge, so this fails at once.
  const bool silenced = pn532.getFirmwareVersion() == 0;
  Serial.printf("PN532_RESET_TEST step=held silenced=%u\n", silenced);
  Serial.flush();
  digitalWrite(kPn532ResetPin, HIGH);
  Serial.println("PN532_RESET_TEST step=released");
  Serial.flush();
  delay(50);
  Serial.println("PN532_RESET_TEST step=restarting");
  Serial.flush();
  ++pn532HardResets;
  feedWatchdog();
  pn532Ready = false;
  readerFault = ReaderFault::Starting;
  pn532RetryStep = 0;
  const bool recovered = initializePn532();
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  resetTestResult.ran = true;
  resetTestResult.silenced = silenced;
  resetTestResult.recovered = recovered;
  resetTestResult.at = millis();
  xSemaphoreGive(stateMutex);
  Serial.printf("PN532_RESET_TEST silenced=%u recovered=%u result=%s\n", silenced, recovered,
                silenced && recovered ? "pass" : !silenced ? "fail_wire_not_on_rstpdn" : "fail_no_restart");
}

#if !ARBOR_BOARD_OBSIDIAN
bool powerCyclePn532() {
  if (kPn532PowerPin < 0) return false;
  constexpr uint8_t kOn = ARBOR_PN532_POWER_ACTIVE_HIGH ? HIGH : LOW;
  constexpr uint8_t kOff = ARBOR_PN532_POWER_ACTIVE_HIGH ? LOW : HIGH;
  Wire.end();
  // Float the bus so the unpowered module is not fed through its pull-ups.
  pinMode(kSdaPin, INPUT);
  pinMode(kSclPin, INPUT);
  digitalWrite(kPn532PowerPin, kOff);
  feedWatchdog();
  delay(1000);
  digitalWrite(kPn532PowerPin, kOn);
  delay(100);
  ++pn532PowerCycles;
  Serial.printf("PN532_POWER_CYCLED count=%lu\n", static_cast<unsigned long>(pn532PowerCycles));
  return true;
}
#endif  // !ARBOR_BOARD_OBSIDIAN

void schedulePn532Retry() {
  constexpr size_t kSteps = sizeof(kPn532RetryDelaysMs) / sizeof(kPn532RetryDelaysMs[0]);
  pn532RetryDelayMs = kPn532RetryDelaysMs[pn532RetryStep];
  nextPn532AttemptAt = millis() + pn532RetryDelayMs;
  if (pn532RetryStep + 1 < kSteps) ++pn532RetryStep;
}

// Runs on the NFC task only.
#if !ARBOR_BOARD_OBSIDIAN
bool initializePn532() {
  feedWatchdog();
  lastPn532AttemptAt = millis();
  ++pn532InitAttempts;
  pn532Ready = false;
  pn532.scanBounded = false;
  Serial.printf("PN532_INIT bus=I2C sda=%u scl=%u\n", kSdaPin, kSclPin);
  inspectI2cBus();
  feedWatchdog();
  if (!sdaIdleHigh || !sclIdleHigh) {
    // Confirm with a second sample before treating the bus as held.
    delay(100);
    sdaIdleHigh = digitalRead(kSdaPin) == HIGH;
    sclIdleHigh = digitalRead(kSclPin) == HIGH;
  }
  Serial.printf("PN532_BUS sda_idle=%u scl_idle=%u\n", sdaIdleHigh,
                sclIdleHigh);
  // A held line cannot carry the wake-up: measured on the big reader, running
  // it anyway blocked the NFC task for ~50 s per attempt (every transfer runs
  // into the 2 s wake timeout). Go straight to the fault and recovery.
  const bool busHeld = !sdaIdleHigh || !sclIdleHigh;
  const bool began = !busHeld && pn532Wake.begin();
  feedWatchdog();
  Serial.printf("PN532_BEGIN result=%u\n", began);
  pn532Version = began ? pn532Wake.getFirmwareVersion() : 0;
  feedWatchdog();
  Serial.printf("PN532_VERSION raw=0x%08lX\n", pn532Version);
  const bool configured = pn532Version != 0 && pn532Wake.SAMConfig();
  feedWatchdog();
  pn532AddressError = configured ? 0 : 0xFF;
  if (!configured) {
    // Diagnostic only after the normal wake-up failed, never before it, and
    // never on a held bus (it would only wait out the timeout).
    if (!busHeld) {
      Wire.beginTransmission(kPn532Address);
      pn532AddressError = Wire.endTransmission(true);
    }
    Serial.printf("PN532_ADDRESS_DIAGNOSTIC result=%u sda=%u scl=%u\n", pn532AddressError, kSdaPin, kSclPin);
    Serial.printf(
        "PN532_NOT_FOUND address=0x%02X address_probe=skipped sda_idle=%u "
        "scl_idle=%u\n",
        kPn532Address, sdaIdleHigh, sclIdleHigh);
    // An idle bus that nobody answers on: find out which wire is off.
    WiringProbe probe;
    if (!busHeld) {
      probe = probePn532Wiring();
      recordWiringProbe(probe, false);
      feedWatchdog();
    }
    xSemaphoreTake(stateMutex, portMAX_DELAY);
    const bool probeTrusted = wiringProbe.trusted;
    xSemaphoreGive(stateMutex);
    const bool useProbe = probe.ran && probeTrusted;
    // Without power the module's reset pull-up is gone too; without a reset
    // wire, two floating I2C lines cannot tell power from wires.
    const bool modulePowered = kPn532ResetPin >= 0 && probe.rst;
    // A wired reset line that reads LOW while released holds the PN532 in
    // reset: it cannot answer, though the bus looks idle.
    const bool heldInReset = kPn532ResetPin >= 0 && digitalRead(kPn532ResetPin) == LOW;
    readerFault = !sdaIdleHigh ? ReaderFault::SdaLow
                : !sclIdleHigh ? ReaderFault::SclLow
                : useProbe && !probe.sda && !probe.scl
                    ? (modulePowered ? ReaderFault::I2cOpen : ReaderFault::NoPower)
                : useProbe && !probe.sda ? ReaderFault::SdaOpen
                : useProbe && !probe.scl ? ReaderFault::SclOpen
                : heldInReset ? ReaderFault::HeldInReset : ReaderFault::NoResponse;
    String failure;
    if (readerFault.load() == ReaderFault::NoPower) {
      failure = kPn532ResetPin >= 0
          ? "The PN532 has no power: SDA, SCL and its reset line all float. Check its "
            "VCC (3V3) and GND wires."
          : "SDA and SCL both float: the PN532 has no power or both I²C wires are off. "
            "Check VCC (3V3), GND, SDA and SCL.";
    } else if (readerFault.load() == ReaderFault::I2cOpen) {
      failure = String("The PN532 has power, but SDA (GPIO ") + kSdaPin + ") and SCL (GPIO " +
                kSclPin + ") both float. Check both I²C wires.";
    } else if (readerFault.load() == ReaderFault::SdaOpen) {
      failure = String("SDA (GPIO ") + kSdaPin + ") floats: its wire to the PN532 is loose or broken.";
    } else if (readerFault.load() == ReaderFault::SclOpen) {
      failure = String("SCL (GPIO ") + kSclPin + ") floats: its wire to the PN532 is loose or broken.";
    } else if (!sdaIdleHigh) {
      failure =
          String("I²C SDA (GPIO ") + kSdaPin +
          ") is held LOW. Check the PN532's VCC (3V3) and the SDA wire to GPIO " +
          kSdaPin + ".";
    } else if (!sclIdleHigh) {
      failure =
          String("I²C SCL (GPIO ") + kSclPin +
          ") remains LOW after initialization. The PN532 may still be busy after a host reset; power-cycle both boards together. No wire change is implied.";
    } else if (heldInReset) {
      failure = String("The PN532 reset line (GPIO ") + static_cast<int>(kPn532ResetPin) +
                ") reads LOW, which holds the PN532 in reset. Check the reset wire and "
                "the module's pull-up on RSTPDN.";
    } else {
      failure =
          "The I²C lines are idle, but the PN532 does not answer at 0x24. Check its "
          "3V3 and GND, the SDA/SCL wires, and S1 ON / S2 OFF.";
    }
    const bool busFault = readerFault.load() == ReaderFault::SdaLow ||
                          readerFault.load() == ReaderFault::SclLow;
    // Every wire is in place but the PN532 is silent: a supply dip can leave
    // it hung without holding the bus. A reset costs 100 ms.
    // At most one such reset per 5 s: each restart draws a surge.
    static unsigned long lastSilentResetAt = 0;
    static bool silentResetDone = false;
    const bool silent = readerFault.load() == ReaderFault::NoResponse && useProbe &&
        (!silentResetDone || millis() - lastSilentResetAt >= 5000);
    if (silent) {
      silentResetDone = true;
      lastSilentResetAt = millis();
    }
    if ((busFault || silent) && resetPn532()) {
      failure += " The reader reset the PN532; retrying.";
    } else if (busFault && powerCyclePn532()) {
      failure += " The reader switched the PN532 off and on; retrying.";
    } else if (readerFault.load() == ReaderFault::SclLow) {
      failure += " This reader cannot reset the PN532 itself: unplug the reader for 5 s.";
    }
    schedulePn532Retry();
    setOperation(false, failure);
    return false;
  }
  if (!pn532Wake.setPassiveActivationRetries(kPassiveActivationRetries) ||
      !consumePn532ConfigResponse()) {
    Serial.println("PN532_RETRY_CONFIG_RESPONSE_FAILED");
    readerFault = ReaderFault::ConfigRejected;
    schedulePn532Retry();
    setOperation(false, "The PN532 initialized but rejected its bounded scan setting; "
                        "power-cycle the reader.");
    return false;
  }
  // While the PN532 answers, check that the probe can see its pull-ups, once.
  bool needReference;
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  needReference = wiringProbe.trusted && !wiringProbeReferenced;
  xSemaphoreGive(stateMutex);
  if (needReference) {
    recordWiringProbe(probePn532Wiring(), true);
    wiringProbeReferenced = true;
    feedWatchdog();
  }
  // Initialization keeps the proven 2-second wake-up allowance. Once the
  // configuration response is drained, use a bounded runtime bus timeout so
  // the library's ready-poll loop cannot multiply a single slow transaction
  // into a minutes-long scan.
  Wire.setTimeOut(kRuntimeI2cTimeoutMs);
  readerFailures = 0;
  pn532RetryStep = 0;
  pn532RetryDelayMs = kPn532RetryDelaysMs[0];
  readerFault = ReaderFault::None;
  pn532.scanBounded = true;
  pn532Ready = true;
  Serial.printf("PN532_READY chip=0x%02X firmware=%u.%u\n",
                static_cast<unsigned int>((pn532Version >> 24) & 0xFF),
                static_cast<unsigned int>((pn532Version >> 16) & 0xFF),
                static_cast<unsigned int>((pn532Version >> 8) & 0xFF));
  Serial.printf("PN532_SCAN retries=%u i2c_timeout_ms=%u host_timeout_ms=%u\n",
                kPassiveActivationRetries, kRuntimeI2cTimeoutMs,
                kTagScanTimeoutMs);
  setOperation(true, "Reader is polling for a nearby tag.");
  return true;
}
#endif  // !ARBOR_BOARD_OBSIDIAN

#if ARBOR_BOARD_OBSIDIAN
// ---- OBSIDIAN: PN7160 start-up, self-test, beeps and bring-up commands ------
// All of this runs on the NFC task, the only task that talks to the PN7160 or
// switches the RF field and the buzzer, so "never beep with the field on" is
// a sequence on one task rather than a lock between tasks.

bool storedTxldoDrop() {
  Preferences preferences;
  if (!preferences.begin(kPreferencesNamespace, true)) return false;
  const bool dropped = preferences.isKey(kTxldoDropKey) && preferences.getUChar(kTxldoDropKey, 0) == 1;
  preferences.end();
  return dropped;
}

void clearAntennaRecords() {
  Preferences preferences;
  if (!preferences.begin(kPreferencesNamespace, false)) return;
  if (preferences.isKey(kAntennaBaselineKey)) preferences.remove(kAntennaBaselineKey);
  if (preferences.isKey(kTxldoDropKey)) preferences.remove(kTxldoDropKey);
  preferences.end();
}

void printSelfTest() {
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  const AntennaReport report = antenna;
  xSemaphoreGive(stateMutex);
  Serial.printf("OBSIDIAN_SELFTEST result=%s current_ma=%.1f agc=%u band=%s txldo_v=%s "
                "samples_ma=%.1f,%.1f,%.1f baseline_ma=%.1f baseline_agc=%u\n",
                report.band == arbor::nci::AntennaBand::Ok ? "pass" : "fail",
                deciMaToMa(report.currentDeciMa), report.agc, arbor::nci::antennaBandName(report.band),
                txldoName(report.txldo), deciMaToMa(report.samplesDeciMa[0]),
                deciMaToMa(report.samplesDeciMa[1]), deciMaToMa(report.samplesDeciMa[2]),
                deciMaToMa(report.baselineDeciMa), report.baselineAgc);
}

// Appendix B rule 8 and section 5.6: three readings, median, band. The first
// result is stored as the board's baseline. A borderline or overload reading
// drops TXLDO to 3.0 V (kept in NVS, so begin() writes 3.0 V from then on)
// and measures again. False only if the PN7160 stopped answering.
bool runAntennaSelfTest() {
  feedWatchdog();
  uint16_t currents[3] = {0, 0, 0};
  uint16_t agcs[3] = {0, 0, 0};
  bool measured = true;
  for (uint8_t sample = 0; sample < 3 && measured; ++sample) {
    arbor::nci::AntennaSample reading{};
    measured = pn532.measureAntenna(reading);
    currents[sample] = reading.currentDeciMa;
    agcs[sample] = reading.agc;
  }
  if (!measured && !pn532.transportHealthy) return false;
  const uint16_t current = measured ? arbor::nci::median3(currents[0], currents[1], currents[2]) : 0;
  const uint16_t agc = measured ? arbor::nci::median3(agcs[0], agcs[1], agcs[2]) : 0;
  const arbor::nci::AntennaBand band =
      measured ? arbor::nci::classifyAntenna(current) : arbor::nci::AntennaBand::Unavailable;

  bool baselineSet = false;
  uint16_t baselineDeciMa = 0, baselineAgc = 0;
  Preferences preferences;
  if (preferences.begin(kPreferencesNamespace, false)) {
    uint8_t stored[4] = {0, 0, 0, 0};
    if (preferences.getBytesLength(kAntennaBaselineKey) == sizeof(stored) &&
        preferences.getBytes(kAntennaBaselineKey, stored, sizeof(stored)) == sizeof(stored)) {
      baselineSet = true;
    } else if (measured) {
      stored[0] = current & 0xFF; stored[1] = current >> 8;
      stored[2] = agc & 0xFF; stored[3] = agc >> 8;
      baselineSet = preferences.putBytes(kAntennaBaselineKey, stored, sizeof(stored)) == sizeof(stored);
    }
    baselineDeciMa = static_cast<uint16_t>(stored[0] | (stored[1] << 8));
    baselineAgc = static_cast<uint16_t>(stored[2] | (stored[3] << 8));
    preferences.end();
  }
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  antenna.ran = true;
  antenna.band = band;
  antenna.currentDeciMa = current;
  antenna.agc = agc;
  memcpy(antenna.samplesDeciMa, currents, sizeof(currents));
  antenna.txldo = pn532.txldo();
  antenna.txldoDropped = antenna.txldo == arbor::nci::Txldo::V3_0;
  antenna.baselineSet = baselineSet;
  antenna.baselineDeciMa = baselineDeciMa;
  antenna.baselineAgc = baselineAgc;
  antenna.at = millis();
  xSemaphoreGive(stateMutex);
  printSelfTest();

  if (arbor::nci::antennaNeedsTxldoDrop(band) && pn532.txldo() == arbor::nci::Txldo::V3_3) {
    Preferences drop;
    if (drop.begin(kPreferencesNamespace, false)) {
      drop.putUChar(kTxldoDropKey, 1);
      drop.end();
    }
    Serial.printf("OBSIDIAN_TXLDO drop=3.0 reason=%s\n", arbor::nci::antennaBandName(band));
    feedWatchdog();
    if (!pn532.begin(arbor::nci::Txldo::V3_0)) return false;
    return runAntennaSelfTest();  // Now at 3.0 V, so this cannot recurse again.
  }
  return true;
}

// Appendix B rule 8 at every start: VEN cycle, CORE_RESET/CORE_INIT,
// PMU_CFG (CFG2, TXLDO) with readback, DPC off, then the antenna self-test,
// all before the first discovery.
bool initializePn532() {
  feedWatchdog();
  lastPn532AttemptAt = millis();
  ++pn532InitAttempts;
  pn532Ready = false;
  pn532.scanBounded = false;
  if (usbLimited.load()) {
    pn532.powerDown();
    readerFault = ReaderFault::UsbLimited;
    schedulePn532Retry();
    setOperation(false, "USB_LIMITED: the USB source is not qualified (under 1.5 A), so NFC, the "
                        "light bar and Wi-Fi stay off. Use a 1.5 A or 3 A USB-C source.");
    return false;
  }
  Serial.printf("PN7160_INIT bus=I2C sda=%u scl=%u irq=%u ven=%u\n", kSdaPin, kSclPin,
                arbor::obsidian::kNfcIrqPin, arbor::obsidian::kNfcVenPin);
  const bool busIdle = pn532.powerUp();
  sdaIdleHigh = pn532.sdaIdleHigh;
  sclIdleHigh = pn532.sclIdleHigh;
  feedWatchdog();
  Serial.printf("PN7160_BUS sda_idle=%u scl_idle=%u\n", sdaIdleHigh, sclIdleHigh);
  if (!busIdle) {
    // Held low while VEN is low: nothing on the board should do that.
    pn532.powerDown();
    readerFault = !sdaIdleHigh ? ReaderFault::SdaLow : ReaderFault::SclLow;
    schedulePn532Retry();
    setOperation(false, String("The NFC I²C ") + (!sdaIdleHigh ? "SDA (GPIO 4)" : "SCL (GPIO 5)") +
                            " line is held LOW with the PN7160 switched off.");
    return false;
  }
  const arbor::nci::Txldo txldo = storedTxldoDrop() ? arbor::nci::Txldo::V3_0 : arbor::nci::Txldo::V3_3;
  const bool began = pn532.begin(txldo);
  feedWatchdog();
  const arbor::nci::Error error = pn532.lastError();
  pn532AddressError = began ? 0 : error == arbor::nci::Error::Transport ? 2 : 0;
  if (!began || !runAntennaSelfTest()) {
    const arbor::nci::Error cause = pn532.lastError();
    pn532.powerDown();
    readerFault = cause == arbor::nci::Error::Transport || cause == arbor::nci::Error::Timeout ||
                          cause == arbor::nci::Error::PowerLost
                      ? ReaderFault::NoResponse : ReaderFault::ConfigRejected;
    Serial.printf("PN7160_NOT_READY error=%s\n", arbor::nci::errorName(cause));
    schedulePn532Retry();
    setOperation(false, readerFault.load() == ReaderFault::NoResponse
        ? String("The PN7160 does not answer at 0x28 (") + arbor::nci::errorName(cause) + ")."
        : String("The PN7160 refused its start-up configuration (") + arbor::nci::errorName(cause) + ").");
    return false;
  }
  pn532Version = pn532.getFirmwareVersion();
  readerFailures = 0;
  pn532RetryStep = 0;
  pn532RetryDelayMs = kPn532RetryDelaysMs[0];
  readerFault = ReaderFault::None;
  pn532.scanBounded = true;
  pn532Ready = true;
  Serial.printf("PN7160_READY model=0x%02X firmware=%s txldo_v=%s\n",
                static_cast<unsigned>((pn532Version >> 24) & 0xFF), pn532FirmwareString().c_str(),
                txldoName(pn532.txldo()));
  setOperation(true, "Reader is polling for a nearby tag.");
  return true;
}

// Waits until the buzzer gate lets the field on again (rule 2's 2 ms gap).
void waitBuzzerGap() {
  while (!buzzerGate.fieldAllowed(micros())) delayMicroseconds(100);
}

// Rule 2: stop the poll, beep, and keep the field off for 2 ms after.
// Refused in USB_LIMITED (rule 4) and whenever the field cannot be confirmed off.
const char *playBeep(const obs::BeepPattern &pattern) {
  if (usbLimited.load()) return "usb_limited";
  if (pn532.fieldOn()) pn532.idle();
  if (pn532.fieldOn()) return "field_on";
  for (uint8_t tone = 0; tone < pattern.tones; ++tone) {
    if (!buzzerGate.startBeep(micros(), pn532.fieldOn(), usbLimited.load())) return "refused";
    buzzerSounding = true;
    ledBar.reapply(currentLedCap());  // Buzzer cap before the buzzer draws current.
    const bool started = buzzer.toneOn();
    const uint32_t startedAt = millis();
    while (started && millis() - startedAt < pattern.onMs && !usbLimited.load()) delay(2);
    buzzer.toneOff();
    buzzerGate.stopBeep(micros());
    buzzerSounding = false;
    if (!started) return "ledc_failed";
    if (usbLimited.load()) return "usb_limited";
    if (tone + 1 < pattern.tones) delay(pattern.offMs);
  }
  waitBuzzerGap();
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  ++beepsPlayed;
  xSemaphoreGive(stateMutex);
  return nullptr;
}

// Bring-up step 8: light `channels` channels while the chosen load runs, so
// the cap in force is that load's (20 field, 27 buzzer, 30 none).
void runLedTest() {
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  const LedTestRequest request = ledTestRequest;
  xSemaphoreGive(stateMutex);
  const char *loadName = request.load == LedTestLoad::Field ? "field"
                       : request.load == LedTestLoad::Buzzer ? "buzzer" : "none";
  const bool field = request.load == LedTestLoad::Field;
  const bool buzz = request.load == LedTestLoad::Buzzer;
  const uint8_t cap = obs::litChannelCap(usbLimited.load(), field, buzz);
  const uint16_t hold = buzz && request.holdMs > kLedTestMaxBuzzerHoldMs ? kLedTestMaxBuzzerHoldMs
                                                                       : request.holdMs;
  const char *reason = nullptr;
  if (usbLimited.load()) reason = "usb_limited";
  else if (field && !pn532Ready.load()) reason = "nfc_not_ready";
  if (reason == nullptr && pn532.fieldOn()) pn532.idle();
  if (reason == nullptr && pn532.fieldOn()) reason = "field_on";
  uint8_t lit = 0;
  if (reason == nullptr) {
    ledTestActive = true;
    ledBar.show(obs::testPattern(request.channels), cap);  // Clipped to the load's cap first.
    lit = ledBar.lit();
    if (field) {
      if (!pn532.holdField(hold) && !pn532.transportHealthy) reason = "field_failed";
      if (pn532.fieldOn()) pn532.idle();
    } else if (buzz) {
      if (!buzzerGate.startBeep(micros(), pn532.fieldOn(), usbLimited.load())) {
        reason = "buzzer_refused";
      } else {
        buzzerSounding = true;
        if (!buzzer.toneOn()) reason = "ledc_failed";
        const uint32_t startedAt = millis();
        while (reason == nullptr && millis() - startedAt < hold && !usbLimited.load()) delay(2);
        buzzer.toneOff();
        buzzerGate.stopBeep(micros());
        buzzerSounding = false;
        waitBuzzerGap();
      }
    } else {
      for (uint32_t startedAt = millis(); millis() - startedAt < hold && !usbLimited.load();) delay(10);
    }
    if (reason == nullptr && usbLimited.load()) reason = "usb_limited";
    ledTestActive = false;  // The status task redraws on its next tick.
  }
  Serial.printf("OBSIDIAN_LED_TEST result=%s load=%s cap=%u requested=%u lit=%u hold_ms=%u%s%s\n",
                reason == nullptr ? "pass" : "fail", loadName, cap, request.channels, lit, hold,
                reason == nullptr ? "" : " reason=", reason == nullptr ? "" : reason);
}

void runSelfTestCommand() {
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  const bool reset = selfTestResetBaseline;
  selfTestResetBaseline = false;
  xSemaphoreGive(stateMutex);
  if (usbLimited.load() || !pn532Ready.load()) {
    Serial.printf("OBSIDIAN_SELFTEST result=fail reason=%s\n", usbLimited.load() ? "usb_limited" : "nfc_not_ready");
    return;
  }
  if (reset) {
    // After a C34/C35 change: forget the baseline and the 3.0 V drop, then
    // start again from TXLDO 3.3 V like a first boot.
    clearAntennaRecords();
    Serial.println("OBSIDIAN_SELFTEST baseline=cleared txldo=3.3");
    if (!initializePn532()) Serial.println("OBSIDIAN_SELFTEST result=fail reason=nfc_restart_failed");
    return;  // initializePn532 printed the new result.
  }
  if (pn532.fieldOn()) pn532.idle();
  if (!runAntennaSelfTest()) Serial.println("OBSIDIAN_SELFTEST result=fail reason=pn7160_stopped_answering");
}

void serviceObsidianNfcTask() {
  const uint8_t beep = beepRequest.exchange(0);
  if (beep != 0) {
    const char *refused = playBeep(beep == 1 ? obs::kApprovedBeep : obs::kDeniedBeep);
    if (refused != nullptr) Serial.printf("OBSIDIAN_BEEP_SKIPPED reason=%s\n", refused);
  }
  switch (bringUpRequest.exchange(BringUp::None)) {
    case BringUp::LedTest:
      runLedTest();
      break;
    case BringUp::Beep: {
      const char *refused = playBeep(obs::kTestBeep);
      Serial.printf("OBSIDIAN_BEEP result=%s hz=%u duty_pct=50 ms=%u%s%s\n", refused == nullptr ? "pass" : "fail",
                    static_cast<unsigned>(obs::kBuzzerHz), static_cast<unsigned>(obs::kTestBeep.onMs),
                    refused == nullptr ? "" : " reason=", refused == nullptr ? "" : refused);
      break;
    }
    case BringUp::SelfTest:
      runSelfTestCommand();
      break;
    default:
      break;
  }
}
#endif  // ARBOR_BOARD_OBSIDIAN

void wipeString(String &value) {
  for (size_t index = 0; index < value.length(); ++index) {
    value.setCharAt(index, '\0');
  }
  value = "";
}

void wipeStoredWifiCredentials(StoredWifiCredentials &credentials) {
  volatile uint8_t *bytes =
      reinterpret_cast<volatile uint8_t *>(&credentials);
  for (size_t index = 0; index < sizeof(credentials); ++index) {
    bytes[index] = 0;
  }
}

bool loadWifiCredentials(String &ssid, String &password) {
  Preferences preferences;
  // Opening read-write creates the namespace on a first boot without storing
  // credentials; the validated record is still written only after connection.
  if (!preferences.begin(kPreferencesNamespace, false)) {
    Serial.println("WIFI_STORAGE_OPEN_FAILED");
    return false;
  }

  StoredWifiCredentials stored;
  const size_t storedLength =
      preferences.getBytesLength(kWifiCredentialsKey);
  const size_t bytesRead =
      storedLength == sizeof(stored)
          ? preferences.getBytes(kWifiCredentialsKey, &stored, sizeof(stored))
          : 0;
  preferences.end();

  const bool valid =
      bytesRead == sizeof(stored) &&
      stored.magic == kWifiCredentialsMagic &&
      stored.version == kWifiCredentialsVersion && stored.ssid[0] != '\0' &&
      stored.ssid[sizeof(stored.ssid) - 1] == '\0' &&
      stored.password[sizeof(stored.password) - 1] == '\0';
  if (valid) {
    ssid = stored.ssid;
    password = stored.password;
  }
  wipeStoredWifiCredentials(stored);
  wifiCredentialsStored = valid;
  return valid;
}

bool saveWifiCredentials(const String &ssid, const String &password) {
  if (ssid.isEmpty() || ssid.length() > 32 || password.length() > 64) {
    Serial.println("WIFI_STORAGE_INPUT_INVALID");
    return false;
  }

  StoredWifiCredentials stored;
  ssid.toCharArray(stored.ssid, sizeof(stored.ssid));
  password.toCharArray(stored.password, sizeof(stored.password));

  Preferences preferences;
  if (!preferences.begin(kPreferencesNamespace, false)) {
    wipeStoredWifiCredentials(stored);
    Serial.println("WIFI_STORAGE_OPEN_FAILED");
    return false;
  }
  const size_t bytesWritten =
      preferences.putBytes(kWifiCredentialsKey, &stored, sizeof(stored));
  preferences.end();
  wipeStoredWifiCredentials(stored);

  wifiCredentialsStored = bytesWritten == sizeof(StoredWifiCredentials);
  Serial.println(wifiCredentialsStored ? "WIFI_CREDENTIALS_SAVED"
                                       : "WIFI_CREDENTIALS_SAVE_FAILED");
  return wifiCredentialsStored;
}

// The task watchdog covers the NFC task and loop(). The default 5 s is too
// short for a PN532 wake-up with bus recovery (each start-up step may take
// many 2 s clock-stretch timeouts, and the NFC task feeds the watchdog
// between steps); a task stuck for 60 s restarts the chip, and the next boot
// reports reset_reason "task_watchdog".
constexpr uint32_t kTaskWatchdogTimeoutMs = 60000;

void configureWatchdog() {
  esp_task_wdt_config_t config = {};
  config.timeout_ms = kTaskWatchdogTimeoutMs;
#if CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU0
  config.idle_core_mask = 1 << 0;
#else
  config.idle_core_mask = 0;
#endif
  config.trigger_panic = true;
  const esp_err_t result = esp_task_wdt_status(nullptr) == ESP_ERR_INVALID_STATE
      ? esp_task_wdt_init(&config) : esp_task_wdt_reconfigure(&config);
  if (result != ESP_OK) Serial.printf("WATCHDOG_CONFIG_FAILED err=%d\n", static_cast<int>(result));
}

// A crash writes a core dump to flash, which stays there until the next
// crash. Report which task and where, and the boot that first saw it, so an
// old crash is not mistaken for a new one.
void readCrashSummary() {
#if CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH && CONFIG_ESP_COREDUMP_DATA_FORMAT_ELF
  if (esp_core_dump_image_check() != ESP_OK) return;
  std::unique_ptr<esp_core_dump_summary_t> summary(new (std::nothrow) esp_core_dump_summary_t());
  if (!summary || esp_core_dump_get_summary(summary.get()) != ESP_OK) return;
  summary->exc_task[sizeof(summary->exc_task) - 1] = '\0';
  crashDumpPresent = true;
  crashTask = summary->exc_task;
  crashPc = summary->exc_pc;
  char signature[40];
  snprintf(signature, sizeof(signature), "%s@%08lx", crashTask.c_str(), static_cast<unsigned long>(crashPc));
  Preferences preferences;
  if (preferences.begin(kPreferencesNamespace, false)) {
    const String known = preferences.isKey("crash") ? preferences.getString("crash", "") : String();
    if (known == signature && preferences.isKey("crashboot")) {
      crashBoot = preferences.getULong("crashboot", bootCount);
    } else {
      crashBoot = bootCount;
      preferences.putString("crash", signature);
      preferences.putULong("crashboot", crashBoot);
    }
    preferences.end();
  }
  Serial.printf("LAST_CRASH task=%s pc=0x%08lx boot=%lu\n", crashTask.c_str(),
                static_cast<unsigned long>(crashPc), static_cast<unsigned long>(crashBoot));
#endif
}

// ---- Wi-Fi and serial provisioning ------------------------------------------
// Nothing here blocks. The reader, LEDs and web server start without Wi-Fi;
// saved credentials are retried in the background, and serial provisioning is
// an explicit command (or the first-boot prompt), never a blocking read.
enum class WifiPhase : uint8_t { Idle, Releasing, Connecting, Connected };
enum class SerialPhase : uint8_t { Controller, Ssid, Password };
constexpr char kWifiProvisionCommand[] = "ARBOR WIFI";
constexpr unsigned long kWifiRetryIntervalMs = 30000;
constexpr unsigned long kWifiReleaseTimeoutMs = 2000;
constexpr unsigned long kSerialProvisionTimeoutMs = 60000;

WifiPhase wifiPhase = WifiPhase::Idle;
String wifiAttemptSsid;
String wifiAttemptPassword;
bool wifiAttemptProvisioned = false;
uint32_t wifiPhaseStartedAt = 0;
uint32_t wifiLastAttemptAt = 0;
// Every station disconnect event (including failed reconnect attempts) and
// the 802.11 reason of the last one, so a reader that keeps dropping off a
// weak access point shows it in /api/status instead of only on serial.
std::atomic<uint32_t> wifiDisconnects{0};
std::atomic<uint16_t> wifiLastDisconnectReason{0};
bool mdnsStarted = false;
SerialPhase serialPhase = SerialPhase::Controller;
uint32_t serialPhaseStartedAt = 0;
String provisionSsid;

void setWifiIssue(bool issue) {
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  wifiIndicatorIssue = issue;
  xSemaphoreGive(stateMutex);
}

void clearWifiAttempt() {
  wipeString(wifiAttemptSsid);
  wipeString(wifiAttemptPassword);
  wifiAttemptProvisioned = false;
}

bool startWifiAttempt(const String &ssid, const String &password, bool provisioned) {
  if (ssid.isEmpty() || ssid.length() > 32 || password.length() > 64) {
    Serial.println("WIFI_INPUT_INVALID");
    return false;
  }
  clearWifiAttempt();
  wifiAttemptSsid = ssid;
  wifiAttemptPassword = password;
  wifiAttemptProvisioned = provisioned;
  wifiLastAttemptAt = millis();
  wifiPhaseStartedAt = wifiLastAttemptAt;
  // Release the current association first, so a stale WL_CONNECTED from the
  // previous network cannot validate new credentials.
  WiFi.disconnect(false, false);
  wifiPhase = WifiPhase::Releasing;
  Serial.println(provisioned ? "WIFI_CONNECTING" : "WIFI_STORED_CONNECTING");
  return true;
}

bool startStoredWifiAttempt() {
  String ssid;
  String password;
  wifiLastAttemptAt = millis();  // Also paces retries when nothing is stored.
  const bool started =
      loadWifiCredentials(ssid, password) && startWifiAttempt(ssid, password, false);
  wipeString(password);
  wipeString(ssid);
  return started;
}

void reportWifiConnected(bool fromAttempt) {
  if (fromAttempt) {
    // A storage error must not discard a working connection.
    if (wifiAttemptProvisioned) saveWifiCredentials(wifiAttemptSsid, wifiAttemptPassword);
    wifiConnectedFromStoredCredentials = !wifiAttemptProvisioned;
    Serial.println(wifiAttemptProvisioned ? "WIFI_CONNECTED" : "WIFI_STORED_CONNECTED");
  } else {
    Serial.println("WIFI_RECONNECTED");
  }
  clearWifiAttempt();
  wifiPhase = WifiPhase::Connected;
  setWifiIssue(false);
  Serial.print("IP=");
  Serial.println(WiFi.localIP());
  if (!mdnsStarted) {
    mdnsStarted = MDNS.begin(deviceHostname.c_str());
    if (mdnsStarted) {
      MDNS.addService("http", "tcp", 80);
      Serial.printf("MDNS=%s.local\n", deviceHostname.c_str());
      Serial.printf("DNS=%s.%s\n", deviceHostname.c_str(), deviceDomain.c_str());
    } else {
      Serial.println("MDNS_FAILED");
    }
  }
  Serial.println("NFC_WEB_READY");
}

// Runs on the Wi-Fi event task.
void onWifiDisconnected(arduino_event_id_t, arduino_event_info_t info) {
  wifiDisconnects.fetch_add(1);
  wifiLastDisconnectReason.store(info.wifi_sta_disconnected.reason);
}

void addWifiDiagnostics(JsonDocument &document) {
  document["wifi_disconnects"] = wifiDisconnects.load();
  document["wifi_last_disconnect_reason"] = wifiLastDisconnectReason.load();
  if (WiFi.status() == WL_CONNECTED) {
    document["wifi_bssid"] = WiFi.BSSIDstr();
    document["wifi_channel"] = WiFi.channel();
  }
}

void serviceWifi() {
#if ARBOR_BOARD_OBSIDIAN
  if (usbLimited.load()) return;  // No Wi-Fi in USB_LIMITED (Appendix B rule 4).
#endif
  const uint32_t now = millis();
  const bool connected = WiFi.status() == WL_CONNECTED;
  switch (wifiPhase) {
    case WifiPhase::Releasing:
      if (!connected || now - wifiPhaseStartedAt >= kWifiReleaseTimeoutMs) {
        WiFi.begin(wifiAttemptSsid.c_str(), wifiAttemptPassword.c_str());
        wifiPhase = WifiPhase::Connecting;
        wifiPhaseStartedAt = now;
      }
      break;
    case WifiPhase::Connecting:
      if (connected) {
        reportWifiConnected(true);
      } else if (now - wifiPhaseStartedAt >= kWifiConnectTimeoutMs) {
        Serial.printf("WIFI_FAILED status=%d; saved credentials retained; retrying\n",
                      static_cast<int>(WiFi.status()));
        const bool provisioned = wifiAttemptProvisioned;
        clearWifiAttempt();
        setWifiIssue(true);
        wifiPhase = WifiPhase::Idle;
        // New credentials failed: go straight back to the saved network.
        // Saved credentials failed: auto-reconnect keeps trying meanwhile.
        wifiLastAttemptAt = provisioned ? now - kWifiRetryIntervalMs : now;
      }
      break;
    case WifiPhase::Connected:
      if (!connected) {
        Serial.println("WIFI_LOST; reconnecting");
        wifiPhase = WifiPhase::Idle;
        wifiLastAttemptAt = now;  // Give auto-reconnect one interval first.
      }
      break;
    case WifiPhase::Idle:
      if (connected) {
        reportWifiConnected(false);
      } else if (serialPhase == SerialPhase::Controller &&
                 now - wifiLastAttemptAt >= kWifiRetryIntervalMs) {
        startStoredWifiAttempt();
      }
      break;
  }
}

void beginSerialProvisioning() {
  wipeString(provisionSsid);
  serialPhase = SerialPhase::Ssid;
  serialPhaseStartedAt = millis();
  Serial.println("READY_FOR_WIFI");
}

void endSerialProvisioning() {
  wipeString(provisionSsid);
  serialPhase = SerialPhase::Controller;
}

void handleSerialLine(const char *line) {
  if (serialPhase == SerialPhase::Password) {
    // The password is always data, even if it looks like a command or JSON.
    String password(line);
#if ARBOR_BOARD_OBSIDIAN
    if (usbLimited.load()) {
      // Wi-Fi stays off on a default-current source, so the network cannot be
      // tried now: keep it for the next boot on a qualified source.
      if (saveWifiCredentials(provisionSsid, password)) Serial.println("WIFI_SAVED_FOR_LATER reason=usb_limited");
      wipeString(password);
      endSerialProvisioning();
      return;
    }
#endif
    startWifiAttempt(provisionSsid, password, true);
    wipeString(password);
    endSerialProvisioning();
    return;
  }
  if (line[0] == '\0') return;
  if (strcmp(line, kWifiProvisionCommand) == 0) {
    beginSerialProvisioning();
    return;
  }
  // Controller JSON keeps flowing during the SSID prompt.
  if (serialPhase == SerialPhase::Ssid && line[0] != '{') {
    if (strlen(line) > 32) {
      endSerialProvisioning();
      Serial.println("WIFI_INPUT_INVALID");
      return;
    }
    provisionSsid = line;
    serialPhase = SerialPhase::Password;
    serialPhaseStartedAt = millis();
    return;
  }
#if ARBOR_ACCESS_CONTROLLER
  handleControllerLine(line);
#endif
}

void rejectOverlongSerialLine() {
  if (serialPhase == SerialPhase::Controller) return;
  endSerialProvisioning();
  Serial.println("WIFI_INPUT_INVALID");
}

void serviceSerialProvisioning() {
  if (serialPhase != SerialPhase::Controller &&
      millis() - serialPhaseStartedAt >= kSerialProvisionTimeoutMs) {
    endSerialProvisioning();
    Serial.println("WIFI_INPUT_TIMEOUT");
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  Serial.setTimeout(300000);
#if ARBOR_BOARD_OBSIDIAN
  obsidianEarlyInit();
#elif ARBOR_ACCESS_CONTROLLER
  for (const uint8_t pin : {kAccessRedPin, kAccessYellowPin, kAccessGreenPin}) {
    pinMode(pin, OUTPUT);
    digitalWrite(pin, LOW);
  }
  digitalWrite(kAccessRedPin, HIGH);
#endif
#if CONFIG_IDF_TARGET_ESP32C3 && ARBOR_C3_LED_WIRING_TEST
  for (const uint8_t pin : kStartupHighPins) {
    pinMode(pin, OUTPUT);
    digitalWrite(pin, HIGH);
  }
#endif
  delay(1200);
#if ARBOR_BOARD_OBSIDIAN
  Serial.printf("STATUS_LED bar=gpio%u leds=%u mode=controller usb_limited=%u\n", arbor::obsidian::kLedDataPin,
                obs::kBarLeds, usbLimited.load() ? 1U : 0U);
#elif ARBOR_ACCESS_CONTROLLER
  Serial.printf("STATUS_LED pins=red:%u,yellow:%u,green:%u mode=controller\n", kAccessRedPin, kAccessYellowPin, kAccessGreenPin);
#endif
#if CONFIG_IDF_TARGET_ESP32C3 && ARBOR_C3_LED_WIRING_TEST
  for (const uint8_t pin : kStartupHighPins) {
    Serial.printf("STARTUP_GPIO pin=%u state=%s mode=wiring-test\n", pin,
                  digitalRead(pin) == HIGH ? "HIGH" : "LOW");
  }
#endif
  Serial.printf("ARBOR version=%s board=%s chip=%s sda=%u scl=%u\n", kAppVersion, arbor::kBoard.id,
                ESP.getChipModel(), kSdaPin, kSclPin);

  stateMutex = xSemaphoreCreateMutex();
  if (stateMutex == nullptr) {
    Serial.println("FATAL mutex allocation failed");
    for (;;) {
      delay(1000);
    }
  }
  snprintf(accessSession, sizeof(accessSession), "%08lx",
           static_cast<unsigned long>(esp_random()));
  resetReason = esp_reset_reason();
  loadDeviceIdentity();
  readCrashSummary();
  configureWatchdog();
  {
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    const bool pending = running != nullptr &&
        esp_ota_get_state_partition(running, &state) == ESP_OK &&
        state == ESP_OTA_IMG_PENDING_VERIFY;
    otaHealth = arbor::OtaHealth(pending);
    if (pending) otaLastResult = "pending_verify";
    Serial.printf("BOOT reset=%s count=%lu slot=%s ota=%s hostname=%s\n",
                  resetReasonName(resetReason), static_cast<unsigned long>(bootCount),
                  running != nullptr ? running->label : "?",
                  pending ? "pending_verify" : "valid", deviceHostname.c_str());
  }
  if (kPn532ResetPin >= 0) {
    pinMode(kPn532ResetPin, OUTPUT_OPEN_DRAIN);
    digitalWrite(kPn532ResetPin, HIGH);  // Released.
  }
  if (kPn532PowerPin >= 0) {
    pinMode(kPn532PowerPin, OUTPUT);
    digitalWrite(kPn532PowerPin, ARBOR_PN532_POWER_ACTIVE_HIGH ? HIGH : LOW);
  }
#if ARBOR_ACCESS_CONTROLLER
  loadControllerLinkKey();
  emitAccessSession();
  if (xTaskCreate(runStatusLedTask, "status-leds", 4096, nullptr,
                  1, nullptr) == pdPASS) {
    xSemaphoreTake(stateMutex, portMAX_DELAY);
    statusLedTaskRunning = true;
    xSemaphoreGive(stateMutex);
  } else {
#if ARBOR_BOARD_OBSIDIAN
    ledBar.show(obs::renderStatus({false, true, false}), currentLedCap());
#else
    digitalWrite(kAccessRedPin, LOW);
    digitalWrite(kAccessYellowPin, HIGH);
#endif
    xSemaphoreTake(stateMutex, portMAX_DELAY);
    lastLedOutput = {false, true, false};
    lastLedSystemIssue = true;
    xSemaphoreGive(stateMutex);
    Serial.println("STATUS_LED_TASK_FAILED");
  }
#endif

#if ARBOR_BOARD_OBSIDIAN
  // USB_LIMITED: no Wi-Fi (and so no web server) on a default-current source.
  const bool networkAllowed = !usbLimited.load();
  pn532.setHooks(nfcAllowed, beforeFieldOn, scanCancelled);
#else
  constexpr bool networkAllowed = true;
#endif
  if (networkAllowed) {
    // The firmware owns credential persistence (its own NVS record), so the
    // Wi-Fi stack cannot replace a last-known-good record before a new
    // connection has been validated.
    WiFi.persistent(false);
    // The core copies the hostname into the STA interface only when WiFi.mode()
    // turns STA on, so it must be set first; set it on the interface as well.
    // It is sent as the DHCP hostname. On the RIT network the DNS name comes
    // from the device registration instead (measured 2026-11-18), so keep the
    // two equal: the admin page's Host check uses this name.
    WiFi.setHostname(deviceHostname.c_str());
    WiFi.mode(WIFI_STA);
    if (!WiFi.STA.setHostname(deviceHostname.c_str())) Serial.println("HOSTNAME_SET_FAILED");
    // Modem sleep added 100-300 ms of jitter to every reply (measured on this
    // reader); the controller heartbeat has a 3 s budget. Power is USB.
    WiFi.setSleep(false);
    // Campus SSIDs have many access points. The default fast scan joins the
    // first one found in channel order, however weak, and auto-reconnect keeps
    // returning to it; scan every channel so the strongest one is chosen.
    WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);
    WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
    WiFi.onEvent(onWifiDisconnected, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
    WiFi.setAutoReconnect(true);
    startWebServer();
  }

  // The NFC task starts the reader at once, without waiting for Wi-Fi.
  // Opening the USB port resets the ESP32 (DTR/RTS) but not the PN532. A
  // reset during the PN532's ~2 s wake-up can leave its bus mid-transfer;
  // the next attempt (1 s later) runs bus recovery, and a module still
  // holding SCL low needs a power cycle, as in 1.7.1.
  if (kNfcDisabledForWiringTest) {
    setOperation(true, "NFC paused for the GPIO5–7 LED wiring test; GPIO5 is the NFC clock pin.");
    Serial.println("NFC_PAUSED reason=gpio5-led-wiring-test");
  }

  const BaseType_t taskResult =
      xTaskCreatePinnedToCore(runNfcPollTask, "nfc-poll", 8192, nullptr, 1,
                              &nfcPollTaskHandle, 0);
  if (taskResult != pdPASS) {
    pn532Ready = false;
    xSemaphoreTake(stateMutex, portMAX_DELAY);
    nfcTaskStartFailed = true;  // Shown as a fault: start-up never ran.
    xSemaphoreGive(stateMutex);
    setOperation(false, "The NFC polling task could not be started.");
    Serial.println("NFC_POLL_TASK_FAILED");
  } else {
    Serial.println("NFC_POLL_TASK_READY");
  }
#if ARBOR_DIRECT_TRANSPORT
  configTime(0, 0, "time.cloudflare.com", "pool.ntp.org", "time.google.com");
  if (xTaskCreate(runDirectGatewayTask, "direct-gateway", 16384, nullptr, 1, nullptr) != pdPASS) {
    directUnavailable("direct_task_failed");
    Serial.println("DIRECT_TASK_FAILED");
  }
#endif
  Serial.printf("PROVISION_AVAILABLE command=%s\n", kWifiProvisionCommand);
  if (!networkAllowed) {
    // Serial provisioning needs only USB: the prompt and the link-key and
    // hostname commands still work; Wi-Fi starts at the next normal boot.
    String ssid;
    String password;
    const bool stored = loadWifiCredentials(ssid, password);
    wipeString(password);
    wipeString(ssid);
    Serial.println(stored ? "WIFI_CREDENTIALS_FOUND" : "WIFI_CREDENTIALS_NOT_FOUND");
    Serial.println("WIFI_DEFERRED reason=usb_limited");
    if (!stored) beginSerialProvisioning();
  } else if (startStoredWifiAttempt()) {
    Serial.println("WIFI_CREDENTIALS_FOUND");
  } else {
    // First boot: prompt once. The reader keeps running if nobody answers.
    Serial.println("WIFI_CREDENTIALS_NOT_FOUND");
    beginSerialProvisioning();
  }
  // loop() resets this on every pass (Arduino core); see configureWatchdog.
  enableLoopWDT();
}

// After an OTA update, keep the new image only once it has proven itself;
// otherwise return to the previous one. See arbor::OtaHealth.
void serviceOtaHealth() {
  const uint32_t now = millis();
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  const bool accepted = controllerAcceptedSinceBoot;
  const bool nfcAlive = nfcPollTaskHandle != nullptr &&
                        now - workerHeartbeatAt.load() < kWorkerStallMs;
  const auto action = otaHealth.tick(now, accepted, nfcAlive);
  if (action == arbor::OtaHealth::Action::MarkValid) otaLastResult = "verified";
  xSemaphoreGive(stateMutex);
  if (action == arbor::OtaHealth::Action::MarkValid) {
    const esp_err_t marked = esp_ota_mark_app_valid_cancel_rollback();
    Serial.printf("OTA_VERIFIED result=%d\n", static_cast<int>(marked));
  } else if (action == arbor::OtaHealth::Action::RollBack) {
    Serial.println("OTA_ROLLBACK reason=no_signed_controller_message");
    Serial.flush();
    esp_ota_mark_app_invalid_rollback_and_reboot();
  }
}

void serviceRestart() {
  xSemaphoreTake(stateMutex, portMAX_DELAY);
  const bool due = pendingRestart.due(millis());
  xSemaphoreGive(stateMutex);
  if (!due) return;
  Serial.println("RESTART reason=controller");
  Serial.flush();
  ESP.restart();
}

void loop() {
#if ARBOR_BOARD_OBSIDIAN
  serviceObsidianPower();
#endif
  pollSerial();
  serviceSerialProvisioning();
  serviceWifi();
  serviceOtaHealth();
  serviceRestart();
  delay(10);
}
