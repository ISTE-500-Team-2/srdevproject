// Drives the sketch's real Wi-Fi/serial provisioning block (extracted by
// test_firmware.py) against deterministic stand-ins for WiFi, Serial and NVS.
#include <atomic>
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>
#include "Arduino.h"
#include <ArduinoJson.h>

#define ARBOR_ACCESS_CONTROLLER 1
constexpr int portMAX_DELAY = 0;
int stateMutex = 0;
void xSemaphoreTake(int, int) {}
void xSemaphoreGive(int) {}

enum { WL_IDLE_STATUS = 0, WL_DISCONNECTED = 6, WL_CONNECTED = 3 };
struct FakeWiFi {
  int state = WL_DISCONNECTED;
  std::vector<std::string> begins;
  int disconnects = 0;
  int status() const { return state; }
  void begin(const char *ssid, const char *password) { begins.push_back(std::string(ssid) + "/" + password); }
  void disconnect(bool, bool) { ++disconnects; }
  const char *localIP() const { return "192.0.2.7"; }
  String BSSIDstr() const { return "00:00:5e:00:53:01"; }
  int channel() const { return 6; }
} WiFi;
// The sketch counts station disconnects from the Wi-Fi event task.
enum arduino_event_id_t { ARDUINO_EVENT_WIFI_STA_DISCONNECTED };
struct arduino_event_info_t { struct { uint16_t reason; } wifi_sta_disconnected; };

struct FakeSerial {
  std::vector<std::string> lines;
  std::string partial;
  void print(const char *s) { partial += s; }
  void println(const char *s) { lines.push_back(partial + s); partial.clear(); }
  void printf(const char *format, ...) {
    char buffer[256];
    va_list args; va_start(args, format); vsnprintf(buffer, sizeof(buffer), format, args); va_end(args);
    std::string text(buffer);
    if (!text.empty() && text.back() == '\n') text.pop_back();
    lines.push_back(text);
  }
  bool saw(const std::string &line) const { for (auto &l : lines) if (l.rfind(line, 0) == 0) return true; return false; }
} Serial;

struct FakeMdns {
  int begins = 0;
  bool begin(const char *) { ++begins; return true; }
  void addService(const char *, const char *, int) {}
} MDNS;

String deviceHostname = "nfc-reader", deviceDomain = "device.rit.edu";
constexpr unsigned long kWifiConnectTimeoutMs = 30000;
bool wifiIndicatorIssue = false;
bool wifiConnectedFromStoredCredentials = false;
std::string storedSsid, storedPassword, savedSsid, savedPassword;
std::vector<std::string> controllerLines;

void wipeString(String &value) { for (auto &c : value) c = 0; value = ""; }
bool loadWifiCredentials(String &ssid, String &password) {
  if (storedSsid.empty()) return false;
  ssid = storedSsid; password = storedPassword; return true;
}
bool saveWifiCredentials(const String &ssid, const String &password) {
  savedSsid = ssid; savedPassword = password; storedSsid = ssid; storedPassword = password; return true;
}
void handleControllerLine(const char *line) { controllerLines.push_back(line); }

#include "wifi_block.inc"

void runFor(unsigned long ms) { for (unsigned long t = 0; t < ms; t += 10) { delay(10); serviceSerialProvisioning(); serviceWifi(); } }

int main() {
  // 1. Saved network unreachable at boot: nothing blocks, retries continue.
  storedSsid = "Campus"; storedPassword = "secret";
  assert(startStoredWifiAttempt());
  runFor(100);
  assert(WiFi.begins.size() == 1 && WiFi.begins[0] == "Campus/secret");
  runFor(30000);
  assert(Serial.saw("WIFI_FAILED") && wifiIndicatorIssue);
  runFor(30000);
  assert(WiFi.begins.size() == 2);  // Retried the saved network on its own.
  WiFi.state = WL_CONNECTED; runFor(20);
  assert(Serial.saw("WIFI_STORED_CONNECTED") && Serial.saw("IP=192.0.2.7") && !wifiIndicatorIssue);
  assert(MDNS.begins == 1 && savedSsid.empty() && wifiConnectedFromStoredCredentials);
  assert(Serial.saw("MDNS=nfc-reader.local") && Serial.saw("DNS=nfc-reader.device.rit.edu"));

  // 2. Runtime drop: auto-reconnect gets a full interval before a forced retry.
  WiFi.state = WL_DISCONNECTED; runFor(20);
  assert(Serial.saw("WIFI_LOST"));
  runFor(20000); assert(WiFi.begins.size() == 2);
  WiFi.state = WL_CONNECTED; runFor(20);
  assert(Serial.saw("WIFI_RECONNECTED") && MDNS.begins == 1);

  // 3. Serial provisioning: command, SSID, password (an empty password is valid).
  Serial.lines.clear();
  handleSerialLine("ARBOR WIFI");
  assert(Serial.saw("READY_FOR_WIFI"));
  handleSerialLine("{\"type\":\"hello\"}");  // Controller JSON is not an SSID.
  assert(controllerLines.size() == 1 && serialPhase == SerialPhase::Ssid);
  handleSerialLine("Lab Network");
  handleSerialLine("");
  assert(serialPhase == SerialPhase::Controller && provisionSsid.isEmpty());
  runFor(20);  // Releases the old association before WiFi.begin.
  assert(WiFi.disconnects >= 1);
  WiFi.state = WL_DISCONNECTED; runFor(20);
  assert(WiFi.begins.back() == "Lab Network/");
  WiFi.state = WL_CONNECTED; runFor(20);
  assert(savedSsid == "Lab Network" && savedPassword.empty() && Serial.saw("WIFI_CONNECTED"));
  assert(!wifiConnectedFromStoredCredentials);

  // 4. A password equal to the command is data, not a restart.
  handleSerialLine("ARBOR WIFI"); handleSerialLine("Other"); handleSerialLine("ARBOR WIFI");
  assert(serialPhase == SerialPhase::Controller);
  WiFi.state = WL_DISCONNECTED; runFor(20);
  assert(WiFi.begins.back() == "Other/ARBOR WIFI");

  // 5. Failed new credentials fall straight back to the saved network.
  const size_t before = WiFi.begins.size();
  runFor(30000);
  assert(Serial.saw("WIFI_FAILED"));
  runFor(100);
  assert(WiFi.begins.size() == before + 1 && WiFi.begins.back() == "Lab Network/");

  // 6. Prompts time out, and an over-long SSID is rejected.
  Serial.lines.clear();
  handleSerialLine("ARBOR WIFI"); runFor(60000);
  assert(Serial.saw("WIFI_INPUT_TIMEOUT") && serialPhase == SerialPhase::Controller);
  handleSerialLine("ARBOR WIFI"); handleSerialLine(std::string(33, 'x').c_str());
  assert(Serial.saw("WIFI_INPUT_INVALID") && serialPhase == SerialPhase::Controller);
  handleSerialLine("ARBOR WIFI"); rejectOverlongSerialLine();
  assert(serialPhase == SerialPhase::Controller);

  puts("PASS Wi-Fi never blocks: boot failure retries, drop recovery, serial provisioning, fallback and timeouts");
}
