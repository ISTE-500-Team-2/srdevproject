#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace arbor {

struct Identity {
  uint8_t uid[10] = {};
  uint8_t length = 0;
  uint8_t sak = 0;
  uint16_t atqa = 0;
};

enum class Family { Unknown, Classic, Type2 };

// SAK bit 3 (0x08) marks MIFARE Classic compatibility (NXP AN10833): 0x08,
// 0x09, 0x18 and 0x19 cards, Infineon 0x88, and SmartMX 0x28/0x38 emulation.
inline Family family(const Identity &id) {
  if ((id.length == 4 || id.length == 7) && (id.sak & 0x08) != 0) {
    return Family::Classic;
  }
  return id.length == 7 && id.sak == 0 ? Family::Type2 : Family::Unknown;
}

// payload is the complete, checksum-validated InListPassiveTarget response.
inline bool decodeIdentity(const uint8_t *payload, size_t size, Identity &id) {
  id = Identity{};
  if (size < 6 || payload[0] != 1 || payload[1] != 1) return false;
  const size_t length = payload[5];
  if ((length != 4 && length != 7 && length != 10) || size < 6 + length) return false;
  id.length = static_cast<uint8_t>(length);
  id.atqa = (static_cast<uint16_t>(payload[2]) << 8) | payload[3];
  id.sak = payload[4];
  memcpy(id.uid, payload + 6, length);
  return true;
}

inline bool decodeFrame(const uint8_t *frame, size_t size, uint8_t command,
                        const uint8_t *&payload, size_t &length) {
  payload = nullptr;
  length = 0;
  if (size < 9 || frame[0] != 0 || frame[1] != 0 || frame[2] != 0xff ||
      frame[3] < 2 || static_cast<uint8_t>(frame[3] + frame[4]) != 0 ||
      static_cast<size_t>(frame[3]) + 7 > size || frame[5] != 0xd5 ||
      frame[6] != static_cast<uint8_t>(command + 1)) return false;
  uint8_t checksum = 0;
  for (size_t i = 5; i <= static_cast<size_t>(frame[3]) + 5; ++i) checksum += frame[i];
  if (checksum != 0 || frame[frame[3] + 6] != 0) return false;
  payload = frame + 7;
  length = frame[3] - 2;
  return true;
}

inline bool classicWritableWithKeyA(const uint8_t trailer[16]) {
  const uint8_t c1 = trailer[7] >> 4;
  const uint8_t c2 = trailer[8] & 15;
  const uint8_t c3 = trailer[8] >> 4;
  if (((trailer[6] & 15) ^ c1) != 15 ||
      ((trailer[6] >> 4) ^ c2) != 15 || ((trailer[7] & 15) ^ c3) != 15) return false;
  // Only access condition 000 permits data-block writes with key A.
  return ((c1 | c2 | c3) & 7) == 0;
}

inline bool validCapabilityContainer(const uint8_t cc[4]) {
  return cc[0] == 0xe1 && (cc[1] >> 4) == 1 && cc[2] >= 6 && cc[3] == 0;
}

// Whitelist models whose protection/configuration layout is known. Legacy
// unversioned tags remain readable; guessing their AUTH0 location is unsafe.
inline uint8_t configurationPage(const uint8_t version[8]) {
  if (version[0] != 0 || version[1] != 4 || version[4] != 1 ||
      version[5] != 0 || version[7] != 3) return 0;
  if (version[2] == 3) {  // MIFARE Ultralight EV1
    if (version[6] == 0x0b) return 16;
    if (version[6] == 0x0e) return 37;
  }
  if (version[2] == 4) {  // NTAG 210/212/213/215/216
    switch (version[6]) {
      case 0x0b: return 16;
      case 0x0e: return 37;
      case 0x0f: return 41;
      case 0x11: return 131;
      case 0x13: return 227;
    }
  }
  return 0;
}

inline bool type2Writable(const uint8_t locks[4], const uint8_t cc[4],
                          uint8_t auth0) {
  return validCapabilityContainer(cc) && (locks[2] & 0xf0) == 0 &&
         locks[3] == 0 && auth0 > 15;
}

// Find the NDEF TLV while preserving preceding lock/memory-control TLVs.
// Reserved memory inside the write window is not supported: fail closed.
inline bool ndefOffset(const uint8_t *memory, size_t size, size_t &offset) {
  offset = 0;
  size_t afterControls = 0;
  while (offset < size) {
    const uint8_t type = memory[offset];
    if (type == 0) { ++offset; continue; }
    if (type == 0xfe || type == 3) return offset + 2 < size;
    if ((type != 1 && type != 2) || offset + 5 > size || memory[offset + 1] != 3) return false;
    const uint8_t *value = memory + offset + 2;
    const unsigned exponent = value[2] & 15;
    const size_t location = (static_cast<size_t>(value[0] >> 4) << exponent) + (value[0] & 15);
    if (location < 64) return false;
    offset += 5;
    afterControls = offset;
  }
  offset = afterControls;
  return offset + 2 < size;
}

// Restore every changed unit even if one fails. Never retry a write to an
// untouched, protected unit. Restore the NDEF commit page only after the body
// is verified, so an incomplete rollback is not advertised as a valid record.
// If commitUnit is used, the caller must first clear and verify its published
// length: the failed write may already have committed the new record.
template <size_t Unit, size_t Count, class Read, class Write>
bool restoreMemory(const uint8_t *backup, size_t commitUnit, Read read, Write write) {
  bool restored = true;
  uint8_t current[Unit] = {};
  for (size_t i = 0; i < Count; ++i) {
    if (i == commitUnit) continue;
    const uint8_t *original = backup + i * Unit;
    if (read(i, current) && memcmp(current, original, Unit) == 0) continue;
    write(i, original);  // A lost response can still mean the write completed.
    if (!read(i, current) || memcmp(current, original, Unit) != 0) restored = false;
  }
  if (commitUnit < Count && restored) {
    const uint8_t *original = backup + commitUnit * Unit;
    if (!read(commitUnit, current) || memcmp(current, original, Unit) != 0) {
      write(commitUnit, original);
      restored = read(commitUnit, current) && memcmp(current, original, Unit) == 0;
    }
  }
  return restored;
}

}  // namespace arbor
