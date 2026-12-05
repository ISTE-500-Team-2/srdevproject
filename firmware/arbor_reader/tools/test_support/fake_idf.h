#pragma once
// Deterministic stand-ins for the ESP-IDF HTTP server, OTA, NVS, Wi-Fi and
// serial calls used by the sketch's controller code (tools/test_commands.cpp).
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <map>
#include <memory>
#include <new>
#include <string>
#include <vector>
#include "Arduino.h"

typedef int esp_err_t;
constexpr esp_err_t ESP_OK = 0;
constexpr esp_err_t ESP_FAIL = -1;
constexpr int HTTPD_SOCK_ERR_TIMEOUT = -3;
constexpr int portMAX_DELAY = 0;
constexpr int HIGH = 1, LOW = 0;
inline int stateMutex = 0;
inline void xSemaphoreTake(int, int) {}
inline void xSemaphoreGive(int) {}
inline void digitalWrite(int, int) {}
inline int pdMS_TO_TICKS(int ms) { return ms; }
inline void vTaskDelay(int) {}
inline uint32_t esp_random() { return 0x0123abcd; }

inline std::string lower(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return std::tolower(c); });
  return value;
}

struct httpd_req_t {
  size_t content_len = 0;
  std::string inbound;
  size_t readPos = 0;
  size_t maxRecv = SIZE_MAX;  // Fragment each receive.
  int timeouts = 0;           // Receives that time out before data flows.
  std::map<std::string, std::string> headers;  // Lower-case names.
  std::string status, type, body;
  std::map<std::string, std::string> responseHeaders;
  bool closed = false;
  void *handle = nullptr;
  void setBody(const std::string &value) { inbound = value; content_len = value.size(); }
  std::string header(const std::string &name) const {
    const auto it = responseHeaders.find(lower(name));
    return it == responseHeaders.end() ? "" : it->second;
  }
};

inline int httpd_req_recv(httpd_req_t *r, char *buffer, size_t length) {
  if (r->timeouts > 0) { --r->timeouts; return HTTPD_SOCK_ERR_TIMEOUT; }
  const size_t n = std::min({length, r->inbound.size() - r->readPos, r->maxRecv});
  if (n == 0) return 0;
  memcpy(buffer, r->inbound.data() + r->readPos, n);
  r->readPos += n;
  return static_cast<int>(n);
}
inline size_t httpd_req_get_hdr_value_len(httpd_req_t *r, const char *name) {
  const auto it = r->headers.find(lower(name));
  return it == r->headers.end() ? 0 : it->second.size();
}
inline esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *r, const char *name, char *out, size_t size) {
  const auto it = r->headers.find(lower(name));
  if (it == r->headers.end() || it->second.size() + 1 > size) return ESP_FAIL;
  memcpy(out, it->second.c_str(), it->second.size() + 1);
  return ESP_OK;
}
inline esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *status) { r->status = status; return ESP_OK; }
inline esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *type) { r->type = type; return ESP_OK; }
inline esp_err_t httpd_resp_set_hdr(httpd_req_t *r, const char *name, const char *value) {
  r->responseHeaders[lower(name)] = value;
  return ESP_OK;
}
inline esp_err_t httpd_resp_send(httpd_req_t *r, const char *body, size_t length) {
  r->body = body == nullptr ? "" : std::string(body, length);
  return ESP_OK;
}
inline int httpd_req_to_sockfd(httpd_req_t *) { return 3; }
inline esp_err_t httpd_sess_trigger_close(void *, int) { return ESP_OK; }

// NVS
struct FakeNvs {
  std::map<std::string, std::string> values;
  int writes = 0;
} nvs;
class Preferences {
 public:
  bool begin(const char *, bool) { return true; }
  void end() {}
  bool isKey(const char *key) { return nvs.values.count(key) != 0; }
  bool remove(const char *key) { ++nvs.writes; return nvs.values.erase(key) != 0; }
  size_t getBytesLength(const char *key) { return isKey(key) ? nvs.values[key].size() : 0; }
  size_t getBytes(const char *key, void *out, size_t size) {
    if (!isKey(key)) return 0;
    const size_t n = std::min(size, nvs.values[key].size());
    memcpy(out, nvs.values[key].data(), n);
    return n;
  }
  size_t putBytes(const char *key, const void *data, size_t size) {
    ++nvs.writes;
    nvs.values[key] = std::string(static_cast<const char *>(data), size);
    return size;
  }
  uint8_t getUChar(const char *key, uint8_t fallback) { return isKey(key) ? uint8_t(nvs.values[key][0]) : fallback; }
  size_t putUChar(const char *key, uint8_t value) { return putBytes(key, &value, 1); }
  uint32_t getULong(const char *key, uint32_t fallback) {
    uint32_t value = fallback; if (isKey(key)) memcpy(&value, nvs.values[key].data(), 4); return value;
  }
  size_t putULong(const char *key, uint32_t value) { return putBytes(key, &value, 4); }
  String getString(const char *key, const char *fallback) { return isKey(key) ? String(nvs.values[key]) : String(fallback); }
  size_t putString(const char *key, const String &value) { return putBytes(key, value.data(), value.size()); }
};

// Serial: collects lines and JSON written by the sketch.
struct FakeSerial {
  std::vector<std::string> lines;
  void println(const char *s) { lines.push_back(s); }
  void println(const String &s) { lines.push_back(s); }
  void printf(const char *format, ...) {
    char buffer[512];
    va_list args; va_start(args, format); vsnprintf(buffer, sizeof(buffer), format, args); va_end(args);
    std::string text(buffer);
    if (!text.empty() && text.back() == '\n') text.pop_back();
    lines.push_back(text);
  }
  size_t write(const uint8_t *data, size_t length) {
    std::string text(reinterpret_cast<const char *>(data), length);
    if (!text.empty() && text.back() == '\n') text.pop_back();
    lines.push_back(text);
    return length;
  }
  void flush() {}
  bool saw(const std::string &prefix) const {
    for (const auto &line : lines) if (line.rfind(prefix, 0) == 0) return true;
    return false;
  }
} Serial;

enum { WL_CONNECTED = 3, WL_DISCONNECTED = 6 };
struct FakeIp { String toString() const { return "129.21.41.118"; } };
struct FakeWiFi {
  int state = WL_CONNECTED;
  int status() const { return state; }
  int RSSI() const { return -61; }
  FakeIp localIP() const { return {}; }
} WiFi;

int restarts = 0;
struct FakeEsp {
  const char *getChipModel() const { return "ESP32-D0WD-V3"; }
  void restart() { ++restarts; }
} ESP;

// OTA
struct esp_partition_t { const char *label; uint32_t size; };
inline esp_partition_t app0Partition{"app0", 0x140000};
inline esp_partition_t app1Partition{"app1", 0x140000};
typedef uint32_t esp_ota_handle_t;
constexpr size_t OTA_WITH_SEQUENTIAL_WRITES = 0xfffffffe;
struct FakeOta {
  std::vector<uint8_t> flash;
  bool begun = false, ended = false, aborted = false, endOk = true;
  const esp_partition_t *boot = nullptr;
  void reset() { *this = FakeOta(); }
} ota;
inline const esp_partition_t *esp_ota_get_running_partition() { return &app0Partition; }
inline const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *) { return &app1Partition; }
inline esp_err_t esp_ota_begin(const esp_partition_t *partition, size_t size, esp_ota_handle_t *handle) {
  assert(partition == &app1Partition && size == OTA_WITH_SEQUENTIAL_WRITES);
  ota.begun = true; ota.flash.clear(); *handle = 42; return ESP_OK;
}
inline esp_err_t esp_ota_write(esp_ota_handle_t handle, const void *data, size_t length) {
  assert(handle == 42);
  ota.flash.insert(ota.flash.end(), static_cast<const uint8_t *>(data), static_cast<const uint8_t *>(data) + length);
  return ESP_OK;
}
inline esp_err_t esp_ota_end(esp_ota_handle_t) { ota.ended = true; return ota.endOk ? ESP_OK : ESP_FAIL; }
inline esp_err_t esp_ota_abort(esp_ota_handle_t) { ota.aborted = true; return ESP_OK; }
inline esp_err_t esp_ota_set_boot_partition(const esp_partition_t *partition) { ota.boot = partition; return ESP_OK; }

typedef enum {
  ESP_RST_UNKNOWN, ESP_RST_POWERON, ESP_RST_EXT, ESP_RST_SW, ESP_RST_PANIC, ESP_RST_INT_WDT,
  ESP_RST_TASK_WDT, ESP_RST_WDT, ESP_RST_DEEPSLEEP, ESP_RST_BROWNOUT, ESP_RST_SDIO,
  ESP_RST_USB, ESP_RST_JTAG, ESP_RST_EFUSE, ESP_RST_PWR_GLITCH, ESP_RST_CPU_LOCKUP
} esp_reset_reason_t;
