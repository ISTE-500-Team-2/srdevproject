#pragma once

#include <Arduino.h>
#include <Wire.h>
#include "nfc_protocol.h"

// The small PN532 command subset used by the ARBOR reader. All frames, UID lengths,
// response statuses and wall-clock deadlines are checked before use.
//
// I2C transactions are never cut short. The PN532 stretches SCL while it is
// busy (for example waiting on a tag that does not answer a READ). If the
// ESP32 aborts a transfer during that stretch, the PN532 can wedge with SCL
// held low until its power is removed: 1.8 did this with a 100 ms
// per-transaction timeout. Each transaction therefore gets
// kTransactionTimeoutMs, and a command's own deadline is checked between
// transactions. A command that runs out of time after the PN532 accepted it is
// cancelled with an ACK frame, so the next command starts clean.
class SafePn532 {
 public:
  static constexpr uint16_t kTransactionTimeoutMs = 1000;
  static constexpr uint16_t kWakeTransactionTimeoutMs = 2000;

  explicit SafePn532(TwoWire &wire) : wire_(wire) {}
  arbor::Identity identity;
  uint32_t aborts = 0;  // Commands cancelled after their deadline.
  bool transportHealthy = true;
  // Why the last command failed. NoAck: nothing acknowledged address 0x24,
  // so the module is gone (no power, wire off). SettingsLost: a tag scan ran
  // into its deadline although the reader was configured to give up after a
  // few retries; only a PN532 that restarted (and so forgot that setting and
  // its SAM configuration) does that.
  enum class Failure : uint8_t { None, NoAck, Timeout, BadFrame, SettingsLost };
  Failure failure = Failure::None;
  // True once setPassiveActivationRetries has been accepted.
  bool scanBounded = false;

  bool begin() {
    const uint8_t sam[] = {0x14, 1, 0x14, 1};
    busTimeout_ = kWakeTransactionTimeoutMs;  // The clock-stretched I2C wake-up.
    const bool ok = command(sam, sizeof(sam), 2500);
    busTimeout_ = kTransactionTimeoutMs;
    return ok;
  }
  uint32_t getFirmwareVersion() {
    const uint8_t cmd[] = {2};
    if (!command(cmd, sizeof(cmd), 300) || length_ != 4 || response_[0] != 0x32) return 0;
    return (uint32_t(response_[0]) << 24) | (uint32_t(response_[1]) << 16) |
           (uint32_t(response_[2]) << 8) | response_[3];
  }
  bool setPassiveActivationRetries(uint8_t retries) {
    const uint8_t cmd[] = {0x32, 5, 0xff, 1, retries};
    return command(cmd, sizeof(cmd), 300) && length_ == 0;
  }
  bool select(uint16_t timeout) {
    identity = arbor::Identity{};
    const uint8_t cmd[] = {0x4a, 1, 0};
    if (!command(cmd, sizeof(cmd), timeout)) {
      if (failure == Failure::Timeout && scanBounded) failure = Failure::SettingsLost;
      return false;
    }
    if (length_ == 1 && response_[0] == 0) return false;  // No tag is not a reader fault.
    if (!arbor::decodeIdentity(response_, length_, identity)) {
      transportHealthy = false;
      failure = Failure::BadFrame;
      return false;
    }
    return true;
  }
  bool authenticate(const uint8_t *uid, uint8_t length, uint8_t block, const uint8_t key[6]) {
    if (length != 4 && length != 7) return false;
    uint8_t data[12] = {0x60, block};
    memcpy(data + 2, key, 6);
    memcpy(data + 8, uid + length - 4, 4);  // Classic uses the final cascade's four bytes.
    return exchange(data, sizeof(data));
  }
  bool readBlock(uint8_t block, uint8_t *memory) {
    const uint8_t data[] = {0x30, block};
    if (!exchange(data, sizeof(data)) || length_ != 17) return false;
    memcpy(memory, response_ + 1, 16);
    return true;
  }
  bool writeBlock(uint8_t block, const uint8_t *memory) {
    if (block < 4 || block > 6) return false;
    uint8_t data[18] = {0xa0, block};
    memcpy(data + 2, memory, 16);
    return exchange(data, sizeof(data));
  }
  bool readPage(uint8_t page, uint8_t *memory) {
    uint8_t block[16];
    if (!readBlock(page, block)) return false;
    memcpy(memory, block, 4);
    return true;
  }
  bool writePage(uint8_t page, const uint8_t *memory) {
    if (page < 4 || page > 15) return false;
    uint8_t data[6] = {0xa2, page};
    memcpy(data + 2, memory, 4);
    return exchange(data, sizeof(data));
  }
  bool tagVersion(uint8_t version[8]) {
    const uint8_t data[] = {0x60};
    if (!exchange(data, sizeof(data)) || length_ != 9) return false;
    memcpy(version, response_ + 1, 8);
    return true;
  }

 private:
  static constexpr uint8_t kAddress = 0x24;
  TwoWire &wire_;
  uint16_t busTimeout_ = kTransactionTimeoutMs;
  uint32_t started_ = 0;
  uint16_t timeout_ = 0;
  uint8_t response_[64] = {};
  size_t length_ = 0;

  // May another transaction start? It then gets the full bus timeout, never
  // just what is left of the command's deadline.
  bool budget() {
    if (millis() - started_ >= timeout_) return false;
    wire_.setTimeOut(busTimeout_);
    return true;
  }
  // Cancels the command the PN532 is still working on (user manual 6.2.1.3).
  void abortCommand() {
    static const uint8_t ack[] = {0, 0, 0xff, 0, 0xff, 0};
    wire_.setTimeOut(busTimeout_);
    wire_.beginTransmission(kAddress);
    wire_.write(ack, sizeof(ack));
    wire_.endTransmission();
    ++aborts;
  }
  // Reads a frame the PN532 has said is ready. Always completed, even past
  // the command deadline: leaving a ready frame unread would leave it for the
  // next command, and cutting the transfer short is what wedges the PN532.
  bool read(uint8_t *buffer, size_t size) {
    wire_.setTimeOut(busTimeout_);
    const size_t received = wire_.requestFrom(kAddress, size + 1, true);
    if (received != size + 1) {
      while (wire_.available()) wire_.read();
      failure = received == 0 ? Failure::NoAck : Failure::BadFrame;
      return false;
    }
    const int ready = wire_.read();
    for (size_t i = 0; i < size; ++i) buffer[i] = static_cast<uint8_t>(wire_.read());
    return ready == 1;
  }
  // Polls the status byte until ready; a new poll starts only within the
  // command's deadline.
  bool waitReady() {
    while (budget()) {
      const size_t received = wire_.requestFrom(kAddress, size_t(1), true);
      if (received != 1) { failure = Failure::NoAck; return false; }
      const int ready = wire_.read();
      if (ready == 1) return true;
      if (ready != 0) { failure = Failure::BadFrame; return false; }
      delay(1);
    }
    failure = Failure::Timeout;
    return false;
  }
  bool command(const uint8_t *command, size_t count, uint16_t timeout) {
    transportHealthy = false;
    failure = Failure::Timeout;
    length_ = 0;
    if (count == 0 || count > 32) { failure = Failure::BadFrame; return false; }
    started_ = millis();
    timeout_ = timeout;
    uint8_t packet[40] = {0, 0, 0xff};
    packet[3] = static_cast<uint8_t>(count + 1);
    packet[4] = static_cast<uint8_t>(-packet[3]);
    packet[5] = 0xd4;
    uint8_t checksum = 0xd4;
    for (size_t i = 0; i < count; ++i) {
      packet[6 + i] = command[i];
      checksum += command[i];
    }
    packet[6 + count] = static_cast<uint8_t>(-checksum);
    if (!budget()) return false;
    wire_.beginTransmission(kAddress);
    wire_.write(packet, count + 8);
    if (wire_.endTransmission() != 0) { failure = Failure::NoAck; return false; }
    if (!budget()) return false;
    delay(1);
    if (!waitReady()) return false;
    uint8_t ack[6];
    const uint8_t expected[] = {0, 0, 0xff, 0, 0xff, 0};
    if (!read(ack, sizeof(ack)) || memcmp(ack, expected, sizeof(ack)) != 0) {
      if (failure == Failure::Timeout) failure = Failure::BadFrame;
      return false;
    }
    delay(1);
    // The PN532 accepted the command. From here on, running out of time must
    // cancel it rather than leave it running into the next command.
    if (!waitReady()) {
      if (millis() - started_ >= timeout_) abortCommand();
      return false;
    }
    uint8_t frame[64];
    const uint8_t *payload;
    size_t length;
    if (!read(frame, sizeof(frame)) ||
        !arbor::decodeFrame(frame, sizeof(frame), command[0], payload, length)) {
      if (failure == Failure::Timeout) failure = Failure::BadFrame;
      return false;
    }
    memcpy(response_, payload, length);
    length_ = length;
    transportHealthy = true;
    failure = Failure::None;
    return true;
  }
  bool exchange(const uint8_t *data, size_t count) {
    if (count > 24) return false;
    uint8_t cmd[26] = {0x40, 1};
    memcpy(cmd + 2, data, count);
    // A valid response with an NFC error is distinct from transport failure.
    return command(cmd, count + 2, 300) && length_ >= 1 && response_[0] == 0;
  }
};
