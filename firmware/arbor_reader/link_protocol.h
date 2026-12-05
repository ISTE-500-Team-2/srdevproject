#pragma once

// Pure helpers for the signed reader <-> controller link. Kept free of
// hardware calls so the host tests exercise exactly this code.

#include <Arduino.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace arbor {

// Protocol 1 signs the bare body with the link key, in both directions.
// Protocol 2 binds each signature to its direction, method and path, so a
// signed reply can never be replayed as a request (or to another endpoint).
// The reader accepts either until the first valid protocol-2 command, then
// latches protocol 2 in NVS and refuses protocol 1 from then on.
constexpr char kSignatureV1Header[] = "X-Arbor-Signature";
constexpr char kSignatureV2Header[] = "X-Arbor-Signature-V2";
constexpr uint8_t kProtocolVersion = 2;

inline String v2RequestInput(const char *method, const char *path, const String &body) {
  return String("arbor/2 request\n") + method + "\n" + path + "\n" + body;
}

inline String v2ResponseInput(const char *path, const String &body) {
  return String("arbor/2 response\n") + path + "\n" + body;
}

// The badge UID is sealed in the controller state so that only the holder of
// the link key can read it: uid XOR HMAC(key, input), one keystream per
// (session, scan). The state is served to unauthenticated GETs.
inline String uidSealInput(const char *session, uint32_t scanId) {
  char suffix[16];
  snprintf(suffix, sizeof(suffix), "%lu", static_cast<unsigned long>(scanId));
  return String("arbor/2 uid\n") + session + "\n" + suffix;
}

inline String toHex(const uint8_t *bytes, size_t length) {
  static const char digits[] = "0123456789abcdef";
  String out;
  out.reserve(length * 2);
  for (size_t index = 0; index < length; ++index) {
    out += digits[bytes[index] >> 4];
    out += digits[bytes[index] & 15];
  }
  return out;
}

inline int hexValue(char value) {
  if (value >= '0' && value <= '9') return value - '0';
  if (value >= 'a' && value <= 'f') return value - 'a' + 10;
  if (value >= 'A' && value <= 'F') return value - 'A' + 10;
  return -1;
}

// Decodes exactly `length` bytes from 2*length hex digits.
inline bool fromHex(const String &text, uint8_t *out, size_t length) {
  if (text.length() != length * 2) return false;
  for (size_t index = 0; index < length; ++index) {
    const int high = hexValue(text[index * 2]);
    const int low = hexValue(text[index * 2 + 1]);
    if (high < 0 || low < 0) return false;
    out[index] = static_cast<uint8_t>((high << 4) | low);
  }
  return true;
}

// A UID string is at most "AA:BB:CC:DD:EE:FF:00:11:22:33" (29 bytes).
inline bool sealUid(const String &uid, const uint8_t keystream[32], String &sealed) {
  sealed = "";
  if (uid.length() > 32) return false;
  uint8_t bytes[32];
  for (size_t index = 0; index < uid.length(); ++index) {
    bytes[index] = static_cast<uint8_t>(uid[index]) ^ keystream[index];
  }
  sealed = toHex(bytes, uid.length());
  return true;
}

// DNS label rules (RFC 1123), lower case.
inline bool validHostname(const String &name) {
  if (name.isEmpty() || name.length() > 32) return false;
  if (name[0] == '-' || name[name.length() - 1] == '-') return false;
  for (size_t index = 0; index < name.length(); ++index) {
    const char c = name[index];
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
  }
  return true;
}

// A domain suffix such as "device.rit.edu": dot-separated valid labels.
inline bool validDomain(const String &domain) {
  if (domain.isEmpty() || domain.length() > 64) return false;
  size_t start = 0;
  for (;;) {
    const int dot = domain.indexOf('.', start);
    const size_t end = dot < 0 ? domain.length() : static_cast<size_t>(dot);
    if (end == start || !validHostname(domain.substring(start, end))) return false;
    if (dot < 0) return true;
    start = end + 1;
  }
}

// DNS-rebinding defence for the browser-facing routes: the Host header must
// name this reader exactly - its IP, its hostname, hostname.local or
// hostname.<trusted domain>. A rebound attacker name never matches. A missing
// Host (HTTP/1.0 tools) is allowed; browsers always send one.
inline bool hostAllowed(String host, const String &hostname, const String &ip,
                        const String &domain) {
  if (host.isEmpty()) return true;
  host.toLowerCase();
  const int colon = host.indexOf(':');
  if (colon >= 0) {
    for (size_t index = colon + 1; index < host.length(); ++index) {
      if (host[index] < '0' || host[index] > '9') return false;
    }
    host = host.substring(0, colon);
  }
  if (host.endsWith(".")) host = host.substring(0, host.length() - 1);
  if (host.isEmpty()) return false;
  if (!ip.isEmpty() && ip != "0.0.0.0" && host == ip) return true;
  if (host == hostname || host == hostname + ".local") return true;
  return !domain.isEmpty() && host == hostname + "." + domain;
}

// A cross-site POST from another page carries its own Origin. Same-origin
// pages send Origin "http://<Host>"; non-browser clients send none.
inline bool originAllowed(const String &origin, const String &host) {
  if (origin.isEmpty()) return true;
  String expected = String("http://") + host;
  String actual = origin;
  expected.toLowerCase();
  actual.toLowerCase();
  return actual == expected;
}

// Admin access in controller mode: tag details and writes are locked unless
// the controller opened a maintenance window with a signed command.
class MaintenanceWindow {
 public:
  static constexpr uint32_t kMaxMinutes = 30;

  // minutes == 0 closes the window. Returns false for an invalid duration.
  bool open(uint32_t minutes, uint32_t now) {
    if (minutes > kMaxMinutes) return false;
    open_ = minutes > 0;
    until_ = now + minutes * 60000UL;
    return true;
  }

  bool active(uint32_t now) const {
    return open_ && static_cast<int32_t>(until_ - now) > 0;
  }

  uint32_t remainingMs(uint32_t now) const {
    return active(now) ? until_ - now : 0;
  }

 private:
  bool open_ = false;
  uint32_t until_ = 0;
};

}  // namespace arbor
