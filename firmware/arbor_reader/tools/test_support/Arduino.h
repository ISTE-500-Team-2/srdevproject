#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cctype>
#include <string>
using std::min;
inline uint32_t testClock = 0;
inline unsigned long millis() { return testClock; }
inline void delay(unsigned long ms) { testClock += ms; }
class String : public std::string {
 public:
  using std::string::string;
  using std::string::operator=;
  String() = default;
  String(const std::string &s) : std::string(s) {}
  bool isEmpty() const { return empty(); }
  int indexOf(char c, size_t from = 0) const { const auto at = find(c, from); return at == npos ? -1 : static_cast<int>(at); }
  void reserve(size_t n) { std::string::reserve(n); }
  // ArduinoJson serializes into an Arduino String through write().
  size_t write(uint8_t c) { push_back(static_cast<char>(c)); return 1; }
  size_t write(const uint8_t *s, size_t n) { append(reinterpret_cast<const char *>(s), n); return n; }
  bool startsWith(const char *s) const { return rfind(s, 0) == 0; }
  bool endsWith(const char *s) const { const size_t n = strlen(s); return size() >= n && compare(size() - n, n, s) == 0; }
  String substring(size_t start) const { return substr(start); }
  String substring(size_t start, size_t end) const { return substr(start, end - start); }
  void toLowerCase() { std::transform(begin(), end(), begin(), [](unsigned char c) { return std::tolower(c); }); }
  void setCharAt(size_t i, char c) { at(i) = c; }
  void remove(size_t start) { erase(start); }
  void toCharArray(char *out, size_t capacity) const { if (!capacity) return; const size_t n = std::min(size(), capacity - 1); memcpy(out, data(), n); out[n] = 0; }
  void trim() { const auto a = find_first_not_of(" \r\n\t"); if (a == npos) clear(); else *this = substr(a, find_last_not_of(" \r\n\t") - a + 1); }
};
inline String operator+(const String &a, const char *b) { return String(std::string(a) + b); }
inline String operator+(const char *a, const String &b) { return String(a + std::string(b)); }
inline String operator+(const String &a, const String &b) { return String(std::string(a) + std::string(b)); }
inline String operator+(const String &a, int b) { return String(std::string(a) + std::to_string(b)); }
inline String operator+(const String &a, size_t b) { return String(std::string(a) + std::to_string(b)); }
