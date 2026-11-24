#pragma once
#include "Arduino.h"
#include <deque>
#include <vector>
class TwoWire {
 public:
  uint16_t timeout = 0;
  bool stalled = false, badChecksum = false, shortRead = false;
  // A PN532 that clock-stretches the response read of InDataExchange by
  // stretchMs. If the host's bus timeout is shorter, the host aborts mid-
  // transfer and this PN532 wedges with SCL held low, as the real one did.
  unsigned stretchMs = 0;
  bool wedged = false;
  // The response to the current command never becomes ready.
  bool responseNeverReady = false;
  bool ackRead = false;
  std::vector<uint16_t> timeouts;            // Every setTimeOut value.
  std::vector<std::vector<uint8_t>> frames;  // Every frame written.
  size_t dataExchanges() const {
    size_t count = 0;
    for (const auto &frame : frames) count += frame.size() > 6 && frame[5] == 0xd4 && frame[6] == 0x40;
    return count;
  }
  std::vector<uint8_t> sent;
  std::deque<uint8_t> incoming;
  std::vector<uint8_t> payload;
  void setTimeOut(uint16_t value) { timeout = value; timeouts.push_back(value); }
  void beginTransmission(uint8_t address) { assert(address == 0x24); sent.clear(); }
  size_t write(const uint8_t *data, size_t size) { sent.assign(data, data + size); frames.push_back(sent); ackRead = false; return size; }
  uint8_t endTransmission() { if (stalled || wedged) { delay(timeout); return 4; } return 0; }
  size_t requestFrom(uint8_t address, size_t size, bool) {
    assert(address == 0x24);
    incoming.clear();
    if (stalled || wedged) { delay(timeout); return 0; }
    if (shortRead) return 0;
    if (size == 1 && ackRead && responseNeverReady) { incoming.push_back(0); return 1; }
    if (size == 65 && stretchMs > 0 && sent.size() > 6 && sent[6] == 0x40) {
      if (stretchMs > timeout) { delay(timeout); wedged = true; return 0; }
      delay(stretchMs);
    }
    if (size == 7) ackRead = true;
    incoming.push_back(1);
    if (size == 7) {
      for (auto b : {0, 0, 255, 0, 255, 0}) incoming.push_back(b);
    } else if (size == 65) {
      std::vector<uint8_t> frame = {0, 0, 0xff, uint8_t(payload.size() + 2), uint8_t(-(payload.size() + 2)), 0xd5, uint8_t(sent[6] + 1)};
      uint8_t sum = 0xd5 + sent[6] + 1;
      for (auto b : payload) { frame.push_back(b); sum += b; }
      frame.push_back(uint8_t(-sum) ^ (badChecksum ? 1 : 0)); frame.push_back(0);
      frame.resize(64);
      for (auto b : frame) incoming.push_back(b);
    }
    assert(incoming.size() == size);
    return size;
  }
  int available() { return incoming.size(); }
  int read() { if (incoming.empty()) return -1; const auto b = incoming.front(); incoming.pop_front(); return b; }
};
