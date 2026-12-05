#include "../nfc_protocol.h"
#include <array>
#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

int main() {
  using namespace arbor;
  for (unsigned length = 0; length < 256; ++length) {
    uint8_t payload[32] = {1, 1, 0, 4, 0, static_cast<uint8_t>(length)};
    Identity id;
    const bool valid = length == 4 || length == 7 || length == 10;
    assert(decodeIdentity(payload, sizeof(payload), id) == valid);
    if (valid) {
      assert(id.length == length);
      assert(!decodeIdentity(payload, 5 + length, id));
    }
  }
  Identity id;
  id.length = 7; id.sak = 8;
  assert(family(id) == Family::Classic);
  id.sak = 0x20;
  assert(family(id) == Family::Unknown);
  id.sak = 0;
  assert(family(id) == Family::Type2);
  for (uint8_t sak : {0x09, 0x18, 0x19, 0x28, 0x38, 0x88}) {
    id.sak = sak; id.length = 4;
    assert(family(id) == Family::Classic);
  }
  id.length = 4; id.sak = 0;
  assert(family(id) == Family::Unknown);  // A 4-byte UID with SAK 0 is not NTAG.
  id.length = 10; id.sak = 0x08;
  assert(family(id) == Family::Unknown);  // Classic auth uses 4/7-byte UIDs only.
  id.length = 7;
  uint8_t frame[] = {0, 0, 0xff, 3, 0xfd, 0xd5, 0x4b, 0, 0xe0, 0};
  const uint8_t *payload; size_t length;
  assert(decodeFrame(frame, sizeof(frame), 0x4a, payload, length) && length == 1);
  for (size_t i = 0; i < sizeof(frame); ++i) {
    frame[i] ^= 1;
    assert(!decodeFrame(frame, sizeof(frame), 0x4a, payload, length));
    frame[i] ^= 1;
  }
  uint8_t trailer[16] = {};
  trailer[6] = 0xff; trailer[7] = 7; trailer[8] = 0x80;
  assert(classicWritableWithKeyA(trailer));
  for (unsigned c1 = 0; c1 < 8; ++c1) for (unsigned c2 = 0; c2 < 8; ++c2)
    for (unsigned c3 = 0; c3 < 8; ++c3) {
      trailer[6] = ((~c2 & 15) << 4) | (~c1 & 15);
      trailer[7] = (c1 << 4) | (~(c3 | 8) & 15);
      trailer[8] = ((c3 | 8) << 4) | c2;
      assert(classicWritableWithKeyA(trailer) == !(c1 | c2 | c3));
      trailer[6] ^= 1;
      assert(!classicWritableWithKeyA(trailer));
    }
  uint8_t locks[4] = {}, cc[] = {0xe1, 0x10, 6, 0};
  assert(type2Writable(locks, cc, 0xff));
  for (unsigned page = 4; page <= 15; ++page) {
    locks[2 + page / 8] = 1 << (page % 8);
    assert(!type2Writable(locks, cc, 0xff));
    locks[2 + page / 8] = 0;
  }
  assert(!type2Writable(locks, cc, 15));
  cc[0] = 0; assert(!type2Writable(locks, cc, 0xff)); cc[0] = 0xe1;
  cc[3] = 15; assert(!type2Writable(locks, cc, 0xff)); cc[3] = 0;
  const uint8_t version[] = {0, 4, 4, 2, 1, 0, 0x0f, 3};
  assert(configurationPage(version) == 41);
  uint8_t memory[48] = {}; size_t offset;
  assert(ndefOffset(memory, sizeof(memory), offset) && offset == 0);
  const uint8_t prefix[] = {0, 1, 3, 0xa0, 0x10, 0x44, 3, 0, 0xfe};
  memcpy(memory, prefix, sizeof(prefix));
  assert(ndefOffset(memory, sizeof(memory), offset) && offset == 6);
  memory[3] = 0x10;  // Reserved memory inside the safe write window.
  assert(!ndefOffset(memory, sizeof(memory), offset));

  // Regression: a permanently failing but unchanged page must not prevent
  // recovery of the header or any other successfully written page.
  std::array<uint8_t, 48> backup{}, current{};
  for (size_t i = 0; i < backup.size(); ++i) backup[i] = uint8_t(i + 1);
  current = backup;
  current[1] = 0; current[5] = 0; current[9] = 0;
  std::vector<size_t> writes;
  auto read = [&](size_t index, uint8_t *out) { memcpy(out, current.data() + index * 4, 4); return true; };
  auto write = [&](size_t index, const uint8_t *in) {
    writes.push_back(index);
    if (index == 3) return false;
    memcpy(current.data() + index * 4, in, 4); return true;
  };
  assert((restoreMemory<4, 12>(backup.data(), 0, read, write)));
  assert(current == backup && writes.back() == 0);
  for (size_t index : writes) assert(index != 3);
  current = backup; current[1] = 0; current[13] = 0; current[21] = 0;
  writes.clear();
  assert(!(restoreMemory<4, 12>(backup.data(), 0, read, write)));
  assert(current[1] == 0 && current[21] == backup[21]);

  puts("PASS UID/frame bounds, family detection, permission checks, TLV preservation and rollback");
}
