#include <cassert>
#include <cstring>
#include <cstdio>
#include "../safe_pn532.h"

int main() {
  TwoWire wire;
  SafePn532 reader(wire);
  wire.payload = {};
  assert(reader.begin());
  wire.payload = {0x32, 1, 6, 7};
  assert(reader.getFirmwareVersion() == 0x32010607);
  wire.payload = {1, 1, 0, 4, 0, 10, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
  assert(reader.select(1000) && reader.identity.length == 10 && reader.identity.uid[9] == 10);
  wire.payload[5] = 11;
  assert(!reader.select(1000) && !reader.transportHealthy);
  wire.payload = {0};
  assert(!reader.select(1000) && reader.transportHealthy);
  wire.badChecksum = true;
  assert(!reader.select(1000) && !reader.transportHealthy);
  wire.badChecksum = false;
  wire.shortRead = true;
  assert(!reader.select(1000));
  wire.shortRead = false;
  wire.stalled = true;
  testClock = 0;
  assert(!reader.select(1000) && testClock <= 1000);
  testClock = 0;
  assert(!reader.begin() && testClock <= 2500);
  wire.stalled = false;
  wire.payload = {0};
  const uint8_t uid[] = {1, 2, 3, 4, 5, 6, 7};
  const uint8_t key[] = {255, 255, 255, 255, 255, 255};
  assert(reader.authenticate(uid, sizeof(uid), 4, key));
  assert(wire.sent[3] == 15 && memcmp(wire.sent.data() + 16, uid + 3, 4) == 0);
  uint8_t memory[16] = {};
  for (unsigned page = 0; page < 256; ++page) {
    assert(reader.writePage(page, memory) == (page >= 4 && page <= 15));
    assert(reader.writeBlock(page, memory) == (page >= 4 && page <= 6));
  }
  wire.payload = {0x14};
  assert(!reader.writePage(4, memory) && reader.transportHealthy);

  // A transaction is never cut short: every runtime bus timeout is the full
  // kTransactionTimeoutMs, never just what remains of the command deadline.
  {
    TwoWire bus;
    SafePn532 pn(bus);
    bus.payload = {};
    assert(pn.begin());
    bus.timeouts.clear();
    bus.payload = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    uint8_t page[4];
    assert(pn.readPage(4, page));
    assert(!bus.timeouts.empty());
    for (uint16_t value : bus.timeouts) assert(value >= SafePn532::kTransactionTimeoutMs);
  }
  // The 1.8 failure: a card that makes the PN532 stretch SCL for 400 ms on
  // InDataExchange. 1.8 aborted at 100 ms and wedged the PN532; now the
  // transfer completes and the bus stays usable.
  {
    TwoWire bus;
    SafePn532 pn(bus);
    bus.payload = {};
    assert(pn.begin());
    bus.stretchMs = 400;
    bus.payload = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    uint8_t page[4];
    assert(pn.readPage(4, page) && page[0] == 1 && !bus.wedged);
    bus.payload = {0x01};  // The card did not answer: an NFC error, not a fault.
    assert(!pn.readPage(4, page) && pn.transportHealthy && !bus.wedged);
    bus.stretchMs = 0;
    bus.payload = {1, 1, 0, 4, 0, 4, 1, 2, 3, 4};
    assert(pn.select(1000) && !bus.wedged);
    // The model itself: a timeout shorter than the stretch wedges this PN532.
    TwoWire old;
    old.stretchMs = 400;
    old.payload = {0};
    old.setTimeOut(100);
    old.beginTransmission(0x24);
    const uint8_t exchange[] = {0, 0, 0xff, 4, 0xfc, 0xd4, 0x40, 1, 0x30, 4, 0xb7, 0};
    old.write(exchange, sizeof(exchange));
    old.endTransmission();
    assert(old.requestFrom(0x24, 65, true) == 0 && old.wedged);
  }
  // A command whose response never comes is cancelled with an ACK frame once
  // its deadline passes, so the PN532 is idle for the next command.
  {
    TwoWire bus;
    SafePn532 pn(bus);
    bus.payload = {};
    assert(pn.begin());
    bus.responseNeverReady = true;
    uint8_t page[4];
    const uint32_t started = millis();
    assert(!pn.readPage(4, page) && !pn.transportHealthy && pn.aborts == 1);
    const std::vector<uint8_t> ack = {0, 0, 0xff, 0, 0xff, 0};
    assert(bus.frames.back() == ack);
    assert(millis() - started >= 300 && millis() - started < 300 + SafePn532::kTransactionTimeoutMs);
  }
  // Why a command failed: a module that is gone is told apart from a slow
  // tag, and a scan that runs out of time on a reader configured to give up
  // early means the PN532 restarted and lost that setting.
  {
    TwoWire bus;
    SafePn532 pn(bus);
    bus.payload = {};
    assert(pn.begin() && pn.failure == SafePn532::Failure::None);
    bus.stalled = true;  // Nothing acknowledges 0x24.
    assert(!pn.select(1000) && pn.failure == SafePn532::Failure::NoAck);
    bus.stalled = false;
    bus.shortRead = true;  // The address read is not acknowledged.
    uint8_t page[4];
    assert(!pn.readPage(4, page) && pn.failure == SafePn532::Failure::NoAck);
    bus.shortRead = false;
    bus.badChecksum = true;
    bus.payload = {1, 1, 0, 4, 0, 4, 1, 2, 3, 4};
    assert(!pn.select(1000) && pn.failure == SafePn532::Failure::BadFrame);
    bus.badChecksum = false;
    bus.responseNeverReady = true;
    assert(!pn.select(1000) && pn.failure == SafePn532::Failure::Timeout);  // Not yet bounded.
    pn.scanBounded = true;
    assert(!pn.select(1000) && pn.failure == SafePn532::Failure::SettingsLost);
    assert(!pn.readPage(4, page) && pn.failure == SafePn532::Failure::Timeout);  // A tag, not a restart.
    bus.responseNeverReady = false;
    bus.payload = {0};  // No tag: a healthy answer.
    assert(!pn.select(1000) && pn.transportHealthy && pn.failure == SafePn532::Failure::None);
  }
  puts("PASS failure causes: NACK, bad frame, timeout, and a restarted PN532 are told apart");
  puts("PASS actual PN532 transport: 10-byte UID, malformed/short frames, elapsed deadlines, seven-byte Classic auth and immutable write boundaries");
  puts("PASS no mid-transfer aborts: full per-transaction timeout, a 400 ms clock stretch completes, an expired command is cancelled with ACK");
}
