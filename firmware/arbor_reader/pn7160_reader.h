#pragma once

#include <Arduino.h>
#include <Wire.h>
#include <atomic>
#include "nfc_protocol.h"
#include "obsidian_pins.h"
#include "pn7160_nci.h"
#include "safe_pn532.h"

// PN7160 on the OBSIDIAN board, behind the same public surface as SafePn532 so
// the sketch's shared tag code compiles unchanged. The NCI logic lives in
// pn7160_nci.h; this file adds the I2C transport, VEN power control and the
// RF-field flag that another task reads to cap LED current.

namespace arbor {
namespace obsidian {
constexpr bool kNfcIrqActiveHigh = true;  // A005=00; WUP_REQ disabled
constexpr uint16_t kNfcBusTimeoutMs = 30;
constexpr uint32_t kNfcI2cHz = 400000;
constexpr uint16_t kNfcVenLowMs = 12;   // >= 10 ms even with a 1-tick delay() shortfall.
constexpr uint16_t kNfcBootMs = 20;
}  // namespace obsidian
}  // namespace arbor

class Pn7160WireTransport : public arbor::nci::Transport {
 public:
  Pn7160WireTransport(TwoWire &wire, const std::atomic<bool> &venHigh)
      : wire_(wire), venHigh_(venHigh) {}
  void setAllowed(bool (*nfcAllowed)()) { allowed_ = nfcAllowed; }
  uint32_t now() override { return millis(); }
  void pause(uint32_t ms) override { delay(ms); }
  // Powered only while this class drives VEN high and the power policy allows NFC.
  bool powered() override { return venHigh_.load() && (allowed_ == nullptr || allowed_()); }
  bool pending() override {
    return powered() && (digitalRead(arbor::obsidian::kNfcIrqPin) ==
                         (arbor::obsidian::kNfcIrqActiveHigh ? HIGH : LOW));
  }
  bool read(arbor::nci::Packet &packet) override {
    if (!pending()) return false;
    // UM11495 split mode: IRQ is checked once before reading the header;
    // payload follows immediately even if IRQ falls after the header.
    if (!readBytes(packet.header, 3)) return false;
    return packet.header[2] == 0 || readBytes(packet.payload, packet.header[2]);
  }
  arbor::nci::WriteResult write(const arbor::nci::Packet &packet) override {
    using arbor::nci::WriteResult;
    const uint32_t started = now();
    for (uint8_t attempt = 0; attempt < 3 && now() - started < 120; ++attempt) {
      if (!powered()) return WriteResult::Failed;
      if (pending()) return WriteResult::Busy;  // Nothing sent yet: read the NFCC first.
      wire_.beginTransmission(arbor::obsidian::kNfcI2cAddress);
      if (wire_.write(packet.header, 3) != 3 ||
          wire_.write(packet.payload, packet.header[2]) != packet.header[2]) {
        wire_.endTransmission(true); return WriteResult::Failed;
      }
      const uint8_t status = wire_.endTransmission(true);
      if (status == 0) return powered() ? WriteResult::Sent : WriteResult::Failed;
      // Address/data NACK means retransmit the whole NCI frame, never a
      // partial suffix. Other bus errors/timeouts have ambiguous completion.
      if (status != 2 && status != 3) return WriteResult::Failed;
      if (pending()) return WriteResult::Busy;  // NACKed while the NFCC has data for us.
      pause(5);
    }
    return WriteResult::Failed;
  }

 private:
  TwoWire &wire_;
  const std::atomic<bool> &venHigh_;
  bool (*allowed_)() = nullptr;
  bool readBytes(uint8_t *bytes, size_t length) {
    if (!powered()) return false;
    const size_t count = wire_.requestFrom(arbor::obsidian::kNfcI2cAddress, length, true);
    if (count != length) {
      while (wire_.available()) wire_.read();
      return false;  // split read cannot resume after an ambiguous short read
    }
    for (size_t i = 0; i < length; ++i) bytes[i] = static_cast<uint8_t>(wire_.read());
    return powered();
  }
};

class Pn7160Reader {
 public:
  using Failure = SafePn532::Failure;

  explicit Pn7160Reader(TwoWire &wire)
      : wire_(wire), transport_(wire, venHigh_), reader_(transport_) {}

  arbor::Identity identity;
  uint32_t aborts = 0;  // Kept for SafePn532 parity; NCI commands are never aborted.
  bool transportHealthy = true;
  Failure failure = Failure::None;
  bool scanBounded = false;  // Kept for SafePn532 parity; every scan here is bounded.
  bool sdaIdleHigh = false, sclIdleHigh = false;  // Sampled by powerUp() with VEN low.

  // nfcAllowed: the power policy (false in USB_LIMITED). beforeFieldOn: runs
  // after fieldOn() turns true and before any command that can raise the
  // field. cancelScan: ends a select early (no tag, not a fault). Any may be null.
  void setHooks(bool (*nfcAllowed)(), void (*beforeFieldOn)(), bool (*cancelScan)()) {
    transport_.setAllowed(nfcAllowed);
    nfcAllowed_ = nfcAllowed;
    beforeFieldOn_ = beforeFieldOn;
    cancelScan_ = cancelScan;
  }

  // NFC task only. Hard-resets the PN7160: VEN low with the bus released so
  // the pull-ups show whether SDA/SCL idle high, then VEN high and the bus up.
  // begin() must follow.
  bool powerUp() {
    using namespace arbor::obsidian;
    pinMode(kNfcIrqPin, INPUT);
    pinMode(kNfcVenPin, OUTPUT);
    venHigh_.store(false);
    digitalWrite(kNfcVenPin, LOW);
    field_.store(false);  // VEN low: the PN7160 and its field are off.
    reader_.invalidate();
    started_ = false;
    wire_.end();
    wireBegun_ = false;
    pinMode(kNfcSdaPin, INPUT);
    pinMode(kNfcSclPin, INPUT);
    delay(kNfcVenLowMs);
    sdaIdleHigh = digitalRead(kNfcSdaPin) == HIGH;
    sclIdleHigh = digitalRead(kNfcSclPin) == HIGH;
    if (nfcAllowed_ != nullptr && !nfcAllowed_()) return false;
    digitalWrite(kNfcVenPin, HIGH);
    venHigh_.store(true);
    delay(kNfcBootMs);
    wireBegun_ = wire_.begin(kNfcSdaPin, kNfcSclPin, kNfcI2cHz);
    wire_.setTimeOut(kNfcBusTimeoutMs);
    return wireBegun_ && sdaIdleHigh && sclIdleHigh;
  }
  // Safe from any task: touches only the VEN GPIO and atomics. Wire.end() is
  // left to the NFC task's next call, because ending the bus from here could
  // cut a transaction that task has in flight.
  void powerDown() {
    venHigh_.store(false);
    digitalWrite(arbor::obsidian::kNfcVenPin, LOW);
    field_.store(false);
  }

  bool begin(arbor::nci::Txldo txldo) {
    releaseBusIfOff();
    started_ = false;
    started_ = reader_.begin(txldo, arbor::obsidian::kNfcIrqActiveHigh);
    return finish(started_);
  }
  // Fills identity (UID, SAK, ATQA) on success. No tag or a cancelled scan
  // returns false with transportHealthy still true.
  bool select(uint16_t timeoutMs) {
    identity = arbor::Identity{};
    if (!enter(true)) return false;
    uint8_t length = 0;
    const bool found = reader_.select(identity.uid, &length, &identity.sak, &identity.atqa,
                                      timeoutMs, cancelScan_ ? &cancelThunk : nullptr, this);
    identity.length = found ? length : 0;
    return finish(found);
  }
  bool authenticate(const uint8_t *uid, uint8_t length, uint8_t block, const uint8_t key[6]) {
    return enter(false) && finish(reader_.authenticate(uid, length, block, key));
  }
  bool readBlock(uint8_t block, uint8_t *memory) {
    return enter(false) && finish(reader_.readBlock(block, memory));
  }
  bool writeBlock(uint8_t block, const uint8_t *memory) {
    return enter(false) && finish(reader_.writeBlock(block, memory));
  }
  bool readPage(uint8_t page, uint8_t *memory) {
    return enter(false) && finish(reader_.readPage(page, memory));
  }
  bool writePage(uint8_t page, const uint8_t *memory) {
    return enter(false) && finish(reader_.writePage(page, memory));
  }
  bool tagVersion(uint8_t version[8]) {
    return enter(false) && finish(reader_.tagVersion(version));
  }
  // (hardware version << 24) | ROM, firmware major, minor from CORE_RESET_NTF;
  // 0 until begin() succeeds after a power-up.
  uint32_t getFirmwareVersion() {
    if (!started_ || !venHigh_.load()) return 0;
    return (uint32_t(reader_.model()) << 24) | (reader_.version() & 0xFFFFFF);
  }
  bool idle() { return enter(false) && finish(reader_.idle()); }
  // Bring-up LED test: discovery (field on) for up to ms, then idle.
  bool holdField(uint16_t ms) { return enter(true) && finish(reader_.holdField(ms)); }
  // Readable from any task: true from before the field can come on until a
  // confirmed idle, deactivation or power-down.
  bool fieldOn() const { return field_.load(); }
  // False with transportHealthy true means the test is unavailable on this NFCC.
  bool measureAntenna(arbor::nci::AntennaSample &out) {
    out = arbor::nci::AntennaSample{};
    return enter(true) && finish(reader_.measureAntenna(out));
  }
  arbor::nci::Error lastError() const { return reader_.error(); }
  const uint8_t *pmu() const { return reader_.pmu(); }  // 11 bytes; see pmuValid().
  bool pmuValid() const { return reader_.pmuValid(); }
  arbor::nci::Txldo txldo() const { return reader_.txldo(); }
  bool proprietaryActive() const { return reader_.proprietaryActive(); }

 private:
  TwoWire &wire_;
  std::atomic<bool> venHigh_{false};
  std::atomic<bool> field_{false};
  Pn7160WireTransport transport_;
  arbor::nci::Reader reader_;
  bool wireBegun_ = false;
  bool started_ = false;
  bool (*nfcAllowed_)() = nullptr;
  void (*beforeFieldOn_)() = nullptr;
  bool (*cancelScan_)() = nullptr;

  static bool cancelThunk(void *self) {
    const Pn7160Reader *reader = static_cast<const Pn7160Reader *>(self);
    return reader->cancelScan_ != nullptr && reader->cancelScan_();
  }
  static Failure failureFor(arbor::nci::Error error) {
    switch (error) {
      case arbor::nci::Error::Transport:
      case arbor::nci::Error::PowerLost: return Failure::NoAck;
      case arbor::nci::Error::ControllerReset: return Failure::SettingsLost;
      case arbor::nci::Error::Timeout: return Failure::Timeout;
      default: return Failure::BadFrame;
    }
  }
  // Finishes a powerDown() requested from another task.
  void releaseBusIfOff() {
    if (wireBegun_ && !venHigh_.load()) {
      wire_.end();
      wireBegun_ = false;
    }
  }
  // While unhealthy every call fails at once with the same failure, no bus
  // traffic, until begin() succeeds.
  bool enter(bool raisesField) {
    releaseBusIfOff();
    if (!reader_.healthy()) {
      transportHealthy = false;
      failure = failureFor(reader_.error());
      return false;
    }
    if (raisesField && venHigh_.load()) {
      field_.store(true);
      if (beforeFieldOn_ != nullptr) beforeFieldOn_();
    }
    return true;
  }
  // Tag-level outcomes keep the transport healthy; driver faults map to the
  // SafePn532 failures the sketch's ride-through logic understands.
  bool finish(bool ok) {
    if (!venHigh_.load()) field_.store(false);
    if (reader_.healthy()) {
      transportHealthy = true;
      failure = Failure::None;
      if (!reader_.fieldOn()) field_.store(false);
      return ok;
    }
    transportHealthy = false;
    failure = failureFor(reader_.error());
    return false;
  }
};
