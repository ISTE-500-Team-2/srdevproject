#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

// NXP PN7160 driver core for the OBSIDIAN board: NCI 2.0 over an abstract
// Transport, with no Arduino dependency so the host tests can script the NFCC.
// Ported from the v0.3 driver that ran on hardware: its NCI framing, begin()
// configuration sequence, credit handling and Classic / Type 2 framing are kept.
// Protocol facts are from NCI 2.0 and NXP UM11495.
//
// Error model. A public call that returns false either left the driver healthy
// (a tag-level outcome: no tag, cancelled, tag NAK, unsupported tag or command)
// or marked it unhealthy (transport, framing, timing or controller fault). Once
// unhealthy, every call returns false at once, without bus traffic, until
// begin() succeeds.

namespace arbor {
namespace nci {

struct Packet {
  uint8_t header[3] = {0, 0, 0};
  uint8_t payload[255] = {0};
  size_t size() const { return 3u + header[2]; }
  bool isData() const { return header[0] == 0x00 && (header[1] & 0xFC) == 0; }
  bool is(uint8_t mtGid, uint8_t oid) const {
    return header[0] == mtGid && header[1] == oid;
  }
};

// Busy: nothing was sent because the NFCC has a packet waiting (IRQ high), so
// the caller reads it first and retries. Failed: the frame may or may not have
// reached the NFCC, so it must never be repeated.
enum class WriteResult : uint8_t { Sent, Busy, Failed };

class Transport {
 public:
  virtual ~Transport() {}
  virtual uint32_t now() = 0;
  virtual void pause(uint32_t ms) = 0;
  virtual bool powered() = 0;
  virtual bool pending() = 0;
  // read() consumes header then payload without waiting for another IRQ.
  virtual bool read(Packet &packet) = 0;
  // write() may retry only a completely NACKed I2C frame, bounded by deadline.
  virtual WriteResult write(const Packet &packet) = 0;
};

enum class Error : uint8_t {
  None, PowerLost, Timeout, Transport, Malformed, Fragmented,
  ControllerReset, ControllerError, Unexpected, Rejected, Unsupported, TagResponse,
  NoTag, Cancelled
};

inline const char *errorName(Error error) {
  switch (error) {
    case Error::None: return "none";
    case Error::PowerLost: return "power_lost";
    case Error::Timeout: return "timeout";
    case Error::Transport: return "transport";
    case Error::Malformed: return "malformed";
    case Error::Fragmented: return "fragmented";
    case Error::ControllerReset: return "controller_reset";
    case Error::ControllerError: return "controller_error";
    case Error::Unexpected: return "unexpected";
    case Error::Rejected: return "rejected";
    case Error::Unsupported: return "unsupported";
    case Error::TagResponse: return "tag_response";
    case Error::NoTag: return "no_tag";
    case Error::Cancelled: return "cancelled";
  }
  return "unknown";
}

// TXLDO output voltage, written to the high nibble of PMU_CFG (A00E) byte 7.
// 3.3 V (0x1) is the value the v0.3 driver wrote and ran on hardware. The 3.0 V
// code (0x0) is not from a tested driver: confirm it against NXP UM11495
// (PMU_CFG) at bring-up before relying on it.
enum class Txldo : uint8_t { V3_3, V3_0 };
constexpr uint8_t kTxldoMask = 0xF0;
constexpr uint8_t kTxldo3V3 = 0x10;
constexpr uint8_t kTxldo3V0 = 0x00;
constexpr size_t kPmuLength = 11;
constexpr size_t kDpcLength = 87;

// NXP PN71xx antenna self-test (TEST_ANTENNA, GID 0x0F OID 0x3D). The request
// bytes and the 8 uA-per-count scale follow NXP's PN71xx antenna self-test
// format; they are not in the design report and must be confirmed at bring-up
// step 12. Each response is status 0, then a 16-bit value LSB first.
constexpr uint8_t kTestAntennaOid = 0x3D;
constexpr uint8_t kAntennaCurrentRequest[] = {0x01, 0x80};  // TXLDO current
constexpr uint8_t kAntennaAgcRequest[] = {0x02, 0x01};      // Receiver AGC
constexpr uint32_t kAntennaMicroampsPerCount = 8;

struct AntennaSample {
  uint16_t currentDeciMa = 0;  // TXLDO current in 0.1 mA.
  uint16_t agc = 0;
};

inline uint16_t antennaDeciMa(uint16_t raw) {
  const uint32_t deciMa = raw * kAntennaMicroampsPerCount / 100;
  return static_cast<uint16_t>(deciMa > 0xFFFF ? 0xFFFF : deciMa);
}

// Design report Table 5 (driver current). The top band is split at 250 mA
// because a fast driver at the peak reads 245 mA with correct parts.
enum class AntennaBand : uint8_t {
  Unavailable, SeverelyDetuned, Detuned, Ok, Borderline, Overload
};
constexpr uint16_t kDetunedFromDeciMa = 1100;     // 110.0 mA
constexpr uint16_t kOkFromDeciMa = 1500;          // 150.0 mA
constexpr uint16_t kOkToDeciMa = 2450;            // 245.0 mA, inclusive
constexpr uint16_t kBorderlineToDeciMa = 2500;    // 250.0 mA, inclusive

inline AntennaBand classifyAntenna(uint16_t currentDeciMa) {
  if (currentDeciMa < kDetunedFromDeciMa) return AntennaBand::SeverelyDetuned;
  if (currentDeciMa < kOkFromDeciMa) return AntennaBand::Detuned;
  if (currentDeciMa <= kOkToDeciMa) return AntennaBand::Ok;
  if (currentDeciMa <= kBorderlineToDeciMa) return AntennaBand::Borderline;
  return AntennaBand::Overload;
}

inline const char *antennaBandName(AntennaBand band) {
  switch (band) {
    case AntennaBand::Unavailable: return "unavailable";
    case AntennaBand::SeverelyDetuned: return "severely_detuned";
    case AntennaBand::Detuned: return "detuned";
    case AntennaBand::Ok: return "ok";
    case AntennaBand::Borderline: return "borderline";
    case AntennaBand::Overload: return "overload";
  }
  return "unavailable";
}

// Table 5: both bands above 245 mA call for TXLDO at 3.0 V (about -9 % current).
inline bool antennaNeedsTxldoDrop(AntennaBand band) {
  return band == AntennaBand::Borderline || band == AntennaBand::Overload;
}

inline uint16_t median3(uint16_t a, uint16_t b, uint16_t c) {
  if (a > b) { const uint16_t t = a; a = b; b = t; }
  if (b > c) b = c;
  return a > b ? a : b;
}

// NCI RF protocols and the RF interface each one is mapped to.
constexpr uint8_t kProtocolT2t = 0x02;
constexpr uint8_t kProtocolIsoDep = 0x04;
constexpr uint8_t kProtocolClassic = 0x80;  // NXP proprietary
constexpr uint8_t kInterfaceFrame = 0x01;
constexpr uint8_t kInterfaceIsoDep = 0x02;
constexpr uint8_t kInterfaceTagCmd = 0x80;  // NXP proprietary, MIFARE Classic

constexpr uint8_t interfaceFor(uint8_t protocol) {
  return protocol == kProtocolClassic ? kInterfaceTagCmd
         : protocol == kProtocolIsoDep ? kInterfaceIsoDep : kInterfaceFrame;
}

// Returns true when the scan should stop. Checked once per wait iteration.
using CancelFn = bool (*)(void *context);

class Reader {
 public:
  static constexpr uint8_t kType2 = kProtocolT2t;
  static constexpr uint8_t kIsoDep = kProtocolIsoDep;
  static constexpr uint8_t kClassic = kProtocolClassic;

  explicit Reader(Transport &transport) : bus_(transport) {}
  bool healthy() const { return healthy_; }
  Error error() const { return error_; }
  // RF protocol of the active tag session, 0 if none.
  uint8_t protocol() const { return active_ ? protocol_ : 0; }
  // From CORE_RESET_NTF: hardware version, and ROM / firmware major / minor.
  uint32_t version() const { return version_; }
  uint8_t model() const { return model_; }
  bool proprietaryActive() const { return propActive_; }
  // PMU_CFG as read back after begin(); valid once begin() verified it.
  const uint8_t *pmu() const { return pmu_; }
  bool pmuValid() const { return pmuValid_; }
  Txldo txldo() const {
    return (pmu_[7] & kTxldoMask) == kTxldo3V0 ? Txldo::V3_0 : Txldo::V3_3;
  }
  // Discovery running, a tag interface active, or the antenna test running.
  bool fieldOn() const { return discovery_ || active_ || interface_ || testing_; }
  // The NFCC lost power or was reset behind the driver's back: begin() again.
  void invalidate(Error error = Error::PowerLost) {
    healthy_ = false; error_ = error;
    active_ = false; discovery_ = false; interface_ = false; testing_ = false;
    pmuValid_ = false;
  }

  bool begin(Txldo txldo = Txldo::V3_3, bool irqActiveHigh = true) {
    healthy_ = true; error_ = Error::None;
    active_ = false; discovery_ = false; interface_ = false; testing_ = false;
    credits_ = 0; uidLength_ = 0; version_ = 0; model_ = 0; resetSeen_ = false;
    configurationChanged_ = false; propActive_ = false; pmuValid_ = false;
    if (!resetInit()) return false;
    // v0.3 qualified USB profile: VSYS~4.4 V supplies VBAT/VDDUP,
    // CFG2, no external DC/DC, internal TXLDO, 27.12 MHz crystal.
    // Do not enable this profile for future low-voltage battery operation.
    const uint8_t irq = irqActiveHigh ? 0x00 : 0x02;
    if (!configure(0x05, &irq, 1)) return false;
    uint8_t clock = 0;
    if (!getConfig(0x03, &clock, 1)) return false;
    // C100E firmware 12.50.05: b3 selects XTAL; b4 is RFU until 12.50.11.
    clock = static_cast<uint8_t>((clock & ~0x10u) | 0x08);
    if (!configure(0x03, &clock, 1)) return false;
    uint8_t pmu[kPmuLength] = {0};
    if (!getConfig(0x0E, pmu, sizeof(pmu))) return false;
    // ON mode must use CLOCK_SEL_CFG (b5:b4=00), not external RF DLL.
    pmu[2] = static_cast<uint8_t>((pmu[2] & ~0xF3u) | 0x02);
    pmu[3] = static_cast<uint8_t>((pmu[3] & ~0xC3u) | 0x02);
    pmu[7] = static_cast<uint8_t>((pmu[7] & ~kTxldoMask) |
                                  (txldo == Txldo::V3_0 ? kTxldo3V0 : kTxldo3V3));
    pmu[9] &= static_cast<uint8_t>(~0xC0u);  // VUP~4.4 V: disable 5 V/3.6 V checks, keep RFU.
    if (!configure(0x0E, pmu, sizeof(pmu))) return false;
    // The asymmetrical matching network requires DPC disabled. A00B is the
    // tag; 87 is its byte length, not a parameter ID. Preserve the entire LUT.
    uint8_t dpc[kDpcLength] = {0};
    if (!getConfig(0x0B, dpc, sizeof(dpc))) return false;
    dpc[0] &= 0x1F;
    if (!configure(0x0B, dpc, sizeof(dpc))) return false;
    // Appendix B also asks for the TX current limiter on. Its register location
    // is not known, so this driver never writes it: it stays at the NFCC default.
    // EEPROM settings take effect after the atomic RESET(KEEP)/INIT pair.
    if (configurationChanged_ && !resetInit()) return false;
    uint8_t verifiedClock = 0;
    uint8_t verifiedPmu[kPmuLength] = {0};
    if (!getConfig(0x03, &verifiedClock, 1) ||
        !getConfig(0x0E, verifiedPmu, sizeof(verifiedPmu))) return false;
    if (verifiedClock != clock || (verifiedClock & 0x18) != 0x08 ||
        memcmp(pmu, verifiedPmu, sizeof(pmu)) != 0 ||
        (verifiedPmu[2] & 0xF3) != 0x02)
      return fail(Error::Rejected);
    uint8_t verifiedDpc[kDpcLength] = {0};
    if (!getConfig(0x0B, verifiedDpc, sizeof(verifiedDpc))) return false;
    if (memcmp(dpc, verifiedDpc, sizeof(dpc)) != 0 || (verifiedDpc[0] & 0xE0))
      return fail(Error::Rejected);
    memcpy(pmu_, verifiedPmu, sizeof(pmu_));
    pmuValid_ = true;
    // Poll mode only. Protocols not listed here use the Frame interface.
    const uint8_t mapping[] = {3,
                               kProtocolT2t, 0x01, kInterfaceFrame,
                               kProtocolIsoDep, 0x01, kInterfaceIsoDep,
                               kProtocolClassic, 0x01, kInterfaceTagCmd};
    return command(kRf, 0x00, mapping, sizeof(mapping), 500);
  }

  // Read-modify configuration; only write EEPROM when the value differs.
  bool configure(uint8_t parameter, const uint8_t *value, uint8_t length) {
    if (length > kDpcLength) return fail(Error::Malformed);
    uint8_t old[kDpcLength] = {0};
    if (!getConfig(parameter, old, length)) return false;
    if (memcmp(old, value, length) == 0) return true;
    uint8_t data[kDpcLength + 4] = {0x01, 0xA0, parameter, length};
    memcpy(data + 4, value, length);
    if (!command(kCore, 0x02, data, static_cast<uint8_t>(length + 4), 700)) return false;
    configurationChanged_ = true; return true;
  }
  bool getConfig(uint8_t parameter, uint8_t *value, uint8_t length) {
    const uint8_t query[] = {0x01, 0xA0, parameter};
    if (!command(kCore, 0x03, query, sizeof(query), 700)) return false;
    if (last_.header[2] != static_cast<size_t>(5 + length) ||
        last_.payload[1] != 1 || last_.payload[2] != 0xA0 ||
        last_.payload[3] != parameter || last_.payload[4] != length)
      return fail(Error::Malformed);
    memcpy(value, last_.payload + 5, length);
    return true;
  }

  // Polls NFC-A until a tag activates, timeoutMs passes or cancel() returns
  // true. uid must hold 10 bytes. ATQA is (SENS_RES[1] << 8) | SENS_RES[0], so a
  // MIFARE Classic 1K gives 0x0004 as on the PN532. SAK is 0 if absent.
  bool select(uint8_t *uid, uint8_t *length, uint8_t *sak, uint16_t *atqa,
              uint16_t timeoutMs, CancelFn cancel = nullptr, void *context = nullptr) {
    *length = 0; *sak = 0; *atqa = 0;
    if (!poll(timeoutMs, cancel, context, false)) return false;
    memcpy(uid, uid_, uidLength_);
    *length = uidLength_; *sak = sak_; *atqa = atqa_;
    return true;
  }
  // Runs discovery (RF field on) for up to ms, then returns to idle. A tag
  // that activates or is discovered early just ends it.
  bool holdField(uint16_t ms) { return poll(ms, nullptr, nullptr, true); }
  // RF_DEACTIVATE to idle: field off, any tag session ended.
  bool idle() { return ready() && stop(); }

  // Classic memory: authenticate any block < 64 (its sector is block / 4),
  // read any block < 64, write only blocks 4..6 like SafePn532.
  bool authenticate(const uint8_t *uid, uint8_t uidLength,
                    uint8_t block, const uint8_t key[6]) {
    if (!ready()) return false;
    if (!sameUid(uid, uidLength) || protocol_ != kClassic || block >= 64)
      return tagFailure(Error::Unsupported);
    // MFC_AUTHENTICATE: sector, 0x10 = key A, key embedded in the request.
    uint8_t request[9] = {0x40, static_cast<uint8_t>(block / 4), 0x10};
    memcpy(request + 3, key, 6);
    if (!exchange(request, sizeof(request))) return false;
    return (last_.header[2] == 2 && last_.payload[0] == 0x40 && last_.payload[1] == 0)
               ? true : tagFailure(Error::TagResponse);
  }
  bool readBlock(uint8_t block, uint8_t out[16]) {
    if (!ready()) return false;
    if (!active_ || protocol_ != kClassic || block >= 64)
      return tagFailure(Error::Unsupported);
    const uint8_t request[] = {0x10, 0x30, block};
    if (!exchange(request, sizeof(request))) return false;
    if (last_.header[2] != 18 || last_.payload[0] != 0x10 || last_.payload[17] != 0)
      return tagFailure(Error::TagResponse);
    memcpy(out, last_.payload + 1, 16); return true;
  }
  bool writeBlock(uint8_t block, const uint8_t data[16]) {
    if (!ready()) return false;
    if (!active_ || protocol_ != kClassic || block < 4 || block > 6)
      return tagFailure(Error::Unsupported);
    const uint8_t request[] = {0x10, 0xA0, block};
    if (!exchange(request, sizeof(request)) || !ack(true)) return false;
    uint8_t body[17] = {0x10}; memcpy(body + 1, data, 16);
    return exchange(body, sizeof(body)) && ack(true);
  }
  // Type 2 memory: read any page, write only pages 4..15 like SafePn532.
  bool readPage(uint8_t page, uint8_t out[4]) {
    if (!ready()) return false;
    if (!active_ || protocol_ != kType2) return tagFailure(Error::Unsupported);
    const uint8_t request[] = {0x30, page};
    if (!exchange(request, sizeof(request))) return false;
    if (last_.header[2] != 17 || last_.payload[16] != 0)
      return tagFailure(Error::TagResponse);
    memcpy(out, last_.payload, 4); return true;
  }
  bool writePage(uint8_t page, const uint8_t data[4]) {
    if (!ready()) return false;
    if (!active_ || protocol_ != kType2 || page < 4 || page > 15)
      return tagFailure(Error::Unsupported);
    uint8_t request[6] = {0xA2, page}; memcpy(request + 2, data, 4);
    return exchange(request, sizeof(request)) && ack(false);
  }
  // Type 2 GET_VERSION (0x60): 8 data bytes, then the Frame interface status.
  bool tagVersion(uint8_t out[8]) {
    if (!ready()) return false;
    if (!active_ || protocol_ != kType2) return tagFailure(Error::Unsupported);
    const uint8_t request[] = {0x60};
    if (!exchange(request, sizeof(request))) return false;
    if (last_.header[2] != 9 || last_.payload[8] != 0) return tagFailure(Error::TagResponse);
    memcpy(out, last_.payload, 8); return true;
  }

  // One TXLDO current and one AGC reading. The NFCC turns the RF field on for
  // the measurement, so it runs from idle (test commands are idle-only). A
  // rejected or unrecognised response means unavailable (Unsupported, still
  // healthy); a transport fault still marks the driver unhealthy.
  bool measureAntenna(AntennaSample &out) {
    out = AntennaSample{};
    if (!ready() || !stop()) return false;
    testing_ = true;
    uint16_t raw = 0, agc = 0;
    bool available = false;
    if (!antennaTest(kAntennaCurrentRequest, raw, available)) return false;
    if (available && !antennaTest(kAntennaAgcRequest, agc, available)) return false;
    // Each test command is synchronous: its response ends the measurement.
    testing_ = false;
    if (!available) return tagFailure(Error::Unsupported);
    out.currentDeciMa = antennaDeciMa(raw);
    out.agc = agc;
    return true;
  }

 private:
  static constexpr uint8_t kCore = 0x00, kRf = 0x01, kProp = 0x0F;
  Transport &bus_;
  Packet last_;
  bool healthy_ = false, active_ = false, resetSeen_ = false;
  bool configurationChanged_ = false;
  bool selecting_ = false;
  bool discovery_ = false;   // NFCC not idle: discovering, waiting for select, or active.
  bool interface_ = false;   // An RF interface is activated (supported tag or not).
  bool rejected_ = false;    // The activated tag is not one this driver serves.
  bool testing_ = false;
  bool propActive_ = false;
  bool pmuValid_ = false;
  bool interfaceError_ = false;
  struct SelectionScope {
    bool &flag;
    explicit SelectionScope(bool &value) : flag(value) { flag = true; }
    ~SelectionScope() { flag = false; }
  };
  bool deactivationSeen_ = false;
  uint8_t credits_ = 0, protocol_ = 0, uid_[10] = {0}, uidLength_ = 0, model_ = 0;
  uint8_t sak_ = 0;
  uint16_t atqa_ = 0;
  uint8_t pmu_[kPmuLength] = {0};
  uint32_t version_ = 0;
  uint32_t session_ = 0;
  Error error_ = Error::PowerLost;  // Not started: as if unpowered.

  uint32_t elapsed(uint32_t since) { return static_cast<uint32_t>(bus_.now() - since); }
  bool fail(Error error) {
    error_ = error; healthy_ = false; active_ = false; return false;
  }
  bool tagFailure(Error error) { error_ = error; return false; }
  Error lostOr(Error error) { return bus_.powered() ? error : Error::PowerLost; }
  // Entry check for every public operation: unhealthy stays silent.
  bool ready() {
    if (!healthy_) return false;
    if (!bus_.powered()) return fail(Error::PowerLost);
    error_ = Error::None;
    return true;
  }
  bool sameUid(const uint8_t *uid, uint8_t length) {
    return active_ && length == uidLength_ && memcmp(uid_, uid, length) == 0;
  }
  bool sameSession(uint32_t session) const { return active_ && session_ == session; }
  static bool rfStatus(uint8_t status) { return status >= 0xB0 && status <= 0xB2; }

  bool receive(Packet &packet) {
    if (!bus_.powered()) return fail(Error::PowerLost);
    if (!bus_.read(packet)) return fail(lostOr(Error::Transport));
    if (packet.header[0] & 0x10) return fail(Error::Fragmented);
    if ((packet.header[0] & 0xE0) == 0x00) {
      if (!packet.isData()) return fail(Error::Malformed);
      // NCI 2.0 credit piggybacking: byte1 low two bits return credits.
      if (credits_ != 0xFF) {
        const unsigned credit = credits_ + (packet.header[1] & 0x03);
        credits_ = static_cast<uint8_t>(credit > 254 ? 254 : credit);
      }
    }
    return true;
  }
  static bool validDiscovery(const Packet &packet) {
    // RF_DISCOVER_NTF: ID, protocol, mode, n, n parameter bytes, type.
    return packet.header[2] >= 5 && packet.payload[3] + 5 == packet.header[2];
  }
  bool notification(const Packet &packet, bool allowReset = false) {
    const uint8_t size = packet.header[2];
    const uint8_t *p = packet.payload;
    if (packet.is(0x60, 0x06)) {  // CORE_CONN_CREDITS_NTF
      const uint8_t count = p[0];
      if (!size || size != 1 + count * 2) return fail(Error::Malformed);
      for (uint8_t i = 0; i < count; ++i) {
        if (p[1 + i * 2] == 0 && credits_ != 0xFF) {
          const unsigned credit = credits_ + p[2 + i * 2];
          credits_ = static_cast<uint8_t>(credit > 254 ? 254 : credit);
        }
      }
      return true;
    }
    if (packet.is(0x61, 0x06)) {  // RF_DEACTIVATE_NTF
      if (size != 2) return fail(Error::Malformed);
      deactivationSeen_ = true; ++session_;
      active_ = false; interface_ = false; credits_ = 0;
      // Sleep and discovery types leave the NFCC polling; only idle is off.
      discovery_ = p[0] != 0x00;
      return true;
    }
    if (packet.is(0x61, 0x05)) return activation(packet);
    if (packet.is(0x61, 0x03)) {  // Further discovery results, e.g. during a stop.
      if (!validDiscovery(packet)) return fail(Error::Malformed);
      return discovery_ ? true : fail(Error::Unexpected);
    }
    if (packet.is(0x60, 0x00)) {  // CORE_RESET_NTF
      if (!allowReset) return fail(Error::ControllerReset);
      if (size < 9 || p[2] != 0x20 || p[3] != 0x04 || p[4] < 4 ||
          static_cast<size_t>(p[4] + 5) > size)
        return fail(Error::Malformed);
      model_ = p[5];
      version_ = (uint32_t(p[6]) << 16) | (uint32_t(p[7]) << 8) | p[8];
      resetSeen_ = true; active_ = false; discovery_ = false; interface_ = false;
      return true;
    }
    if (packet.is(0x60, 0x07)) {  // CORE_GENERIC_ERROR_NTF
      if (size != 1) return fail(Error::Malformed);
      // A tag that fails activation or garbles RF during discovery is a tag
      // event (NCI: the NFCC carries on discovering), not a controller fault.
      if (discovery_ && (p[0] == 0xA1 || p[0] == 0xA2 || rfStatus(p[0]))) return true;
      return fail(Error::ControllerError);
    }
    if (packet.is(0x60, 0x08)) {  // CORE_INTERFACE_ERROR_NTF
      if (size != 2) return fail(Error::Malformed);
      // An RF error on the static connection: the tag did not answer properly.
      if (interface_ && p[1] == 0 && rfStatus(p[0])) { interfaceError_ = true; return true; }
      return fail(Error::ControllerError);
    }
    // Reject unknown data/responses; do not let them acknowledge a new request.
    return fail(Error::Unexpected);
  }
  bool activation(const Packet &packet) {
    // RF_INTF_ACTIVATED_NTF: ID, interface, protocol, mode, max payload,
    // credits, n, n technology bytes, 3 data-exchange bytes, m, m activation bytes.
    const size_t size = packet.header[2];
    const uint8_t *p = packet.payload;
    if (size < 11) return fail(Error::Malformed);
    const uint8_t n = p[6];
    if (size_t(11) + n > size || size_t(11) + n + p[10 + n] != size)
      return fail(Error::Malformed);
    // NFC-A poll parameters: SENS_RES(2), NFCID1 length, NFCID1, SEL_RES
    // length, SEL_RES, and in NCI 2.0 possibly HRx length + HRx (Type 1 only).
    if (p[3] != 0x00 || n < 4) return fail(Error::Malformed);
    const uint8_t *technology = p + 7;
    const uint8_t uidLength = technology[2];
    if (size_t(4) + uidLength > n) return fail(Error::Malformed);
    const uint8_t selResLength = technology[3 + uidLength];
    const size_t used = size_t(4) + uidLength + selResLength;
    if (selResLength > 1 || used > n) return fail(Error::Malformed);
    if (used < n) {
      const uint8_t hrLength = technology[used];
      if ((hrLength != 0 && hrLength != 2) || used + 1 + hrLength != n)
        return fail(Error::Malformed);
    }
    if (p[4] < 18) return fail(Error::Unsupported);  // Max data payload too small.
    // NCI never activates a second interface without a deactivation first.
    if (active_) return fail(Error::Unexpected);
    ++session_; interface_ = true; discovery_ = true; credits_ = 0;
    // Only a fresh select may establish a tag session. Outside one (the tag
    // left and the NFCC rediscovered on its own) the interface is noted so a
    // stop deactivates it, but it never becomes a target: a replacement during
    // write/verify/rollback must never become the rollback target.
    if (!selecting_) return true;
    const uint8_t protocol = p[2];
    if (p[1] != interfaceFor(protocol) ||
        (uidLength != 4 && uidLength != 7 && uidLength != 10)) {
      rejected_ = true;
      return true;
    }
    protocol_ = protocol;
    uidLength_ = uidLength; memcpy(uid_, technology + 3, uidLength);
    sak_ = selResLength ? technology[4 + uidLength] : 0;
    atqa_ = static_cast<uint16_t>((technology[1] << 8) | technology[0]);
    credits_ = p[5]; active_ = true;
    return true;
  }
  bool drain(bool allowReset = false) {
    const uint32_t started = bus_.now();
    for (uint8_t i = 0; bus_.pending(); ++i) {
      if (i >= 16 || elapsed(started) >= 100) return fail(Error::Timeout);
      Packet packet;
      if (!receive(packet) || !notification(packet, allowReset)) return false;
    }
    return true;
  }
  bool resetInit() {
    if (!drain(true)) return false;
    resetSeen_ = false;
    const uint8_t reset[] = {0x00};  // Keep configuration.
    if (!command(kCore, 0x00, reset, sizeof(reset), 700)) return false;
    if (!resetSeen_ && !waitReset(700)) return false;
    active_ = false; discovery_ = false; interface_ = false; testing_ = false; credits_ = 0;
    const uint8_t init[] = {0x00, 0x00};
    if (!command(kCore, 0x01, init, sizeof(init), 700)) return false;
    // NXP proprietary extensions (PROP_ACT, 2F 02 00), needed by NXP commands
    // such as the antenna test. Optional: a rejection only disables those.
    bool accepted = false;
    if (!request(kProp, 0x02, nullptr, 0, 700, accepted)) return false;
    propActive_ = accepted;
    return true;
  }
  bool waitReset(uint16_t timeoutMs) {
    const uint32_t started = bus_.now();
    while (elapsed(started) < timeoutMs && bus_.powered()) {
      if (!bus_.pending()) { bus_.pause(1); continue; }
      Packet packet;
      if (!receive(packet) || !notification(packet, true)) return false;
      if (resetSeen_) return true;
    }
    return fail(lostOr(Error::Timeout));
  }
  bool send(const Packet &packet, bool allowReset) {
    for (uint8_t attempt = 0;; ++attempt) {
      const WriteResult result = bus_.write(packet);
      if (result == WriteResult::Sent) return true;
      if (result == WriteResult::Failed || attempt >= 2) return fail(lostOr(Error::Transport));
      // Nothing was sent: the NFCC raised IRQ first. Read that, then retry.
      if (!drain(allowReset)) return false;
    }
  }
  // Sends a command and waits for its response. False means the driver is now
  // unhealthy; accepted is the response status. Optional commands use this
  // directly so a rejection is not a fault.
  bool request(uint8_t gid, uint8_t oid, const uint8_t *payload,
               uint8_t length, uint16_t timeoutMs, bool &accepted) {
    accepted = false;
    if (!healthy_) return false;
    if (!bus_.powered()) return fail(Error::PowerLost);
    const bool reset = gid == kCore && oid == 0x00;
    if (!drain(reset)) return false;
    Packet packet; packet.header[0] = static_cast<uint8_t>(0x20 | gid);
    packet.header[1] = oid; packet.header[2] = length;
    if (length) memcpy(packet.payload, payload, length);
    if (!send(packet, reset)) return false;
    const uint32_t started = bus_.now();
    while (elapsed(started) < timeoutMs && bus_.powered()) {
      if (!bus_.pending()) { bus_.pause(1); continue; }
      Packet response;
      if (!receive(response)) return false;
      if (response.is(static_cast<uint8_t>(0x40 | gid), oid)) {
        if (!response.header[2]) return fail(Error::Malformed);
        last_ = response;
        accepted = response.payload[0] == 0;
        return true;
      }
      if (!notification(response, reset)) return false;
    }
    return fail(lostOr(Error::Timeout));
  }
  bool command(uint8_t gid, uint8_t oid, const uint8_t *payload,
               uint8_t length, uint16_t timeoutMs) {
    bool accepted = false;
    if (!request(gid, oid, payload, length, timeoutMs, accepted)) return false;
    return accepted ? true : fail(Error::Rejected);
  }
  bool antennaTest(const uint8_t (&body)[2], uint16_t &value, bool &available) {
    bool accepted = false;
    if (!request(kProp, kTestAntennaOid, body, sizeof(body), 700, accepted)) return false;
    available = accepted && last_.header[2] >= 3;
    value = available ? static_cast<uint16_t>(last_.payload[1] | (last_.payload[2] << 8)) : 0;
    return true;
  }
  // Shared by select and holdField. Cancel and timeout always end in idle.
  bool poll(uint16_t timeoutMs, CancelFn cancel, void *context, bool hold) {
    if (!ready()) return false;
    SelectionScope selecting(selecting_);
    // Always leave the prior RF session: write authorization must use a fresh
    // selection, not the UID cached by an already active RF interface.
    if (!stop()) return false;
    rejected_ = false;
    const uint8_t discover[] = {0x01, 0x00, 0x01};  // NFC-A passive poll, every period.
    if (!command(kRf, 0x03, discover, sizeof(discover), 300)) return false;
    discovery_ = true;
    const uint32_t started = bus_.now();
    uint8_t firstId = 0, firstProtocol = 0;
    bool chosen = false;
    for (;;) {
      if (cancel && cancel(context)) return stop() && tagFailure(Error::Cancelled);
      if (interface_) {
        if (hold) return stop();
        if (active_) return true;
        // rejected_: the tag activated but is not one this driver serves.
        return stop() && tagFailure(Error::Unsupported);
      }
      if (elapsed(started) >= timeoutMs) break;
      if (!bus_.powered()) return fail(Error::PowerLost);
      if (!bus_.pending()) { bus_.pause(1); continue; }
      Packet packet;
      if (!receive(packet)) return false;
      if (packet.is(0x61, 0x03)) {
        // NCI discovery notifications end with 0/1; 2 means more follow.
        if (!validDiscovery(packet)) return fail(Error::Malformed);
        if (hold) return stop();
        if (firstId == 0) { firstId = packet.payload[0]; firstProtocol = packet.payload[1]; }
        if (!chosen && packet.payload[packet.header[2] - 1] != 0x02) {
          chosen = true;
          const uint8_t choose[] = {firstId, firstProtocol, interfaceFor(firstProtocol)};
          if (!command(kRf, 0x04, choose, sizeof(choose), 300)) return false;
        }
      } else if (!notification(packet)) {
        return false;
      }
    }
    // No tag is a normal outcome; bound and stop the RF discovery loop.
    if (!stop()) return false;
    return hold ? true : tagFailure(Error::NoTag);
  }
  bool stop() {
    // Figure 50 has no RFST_IDLE deactivation self-loop. Never issue an
    // undefined command after RESET/INIT or a completed no-tag stop.
    if (!drain()) return false;
    if (!discovery_ && !active_ && !interface_) return true;
    deactivationSeen_ = false;
    const uint8_t idle[] = {0x00};
    if (!command(kRf, 0x06, idle, sizeof(idle), 300)) return false;
    // An active RF interface also produces RF_DEACTIVATE_NTF. Wait boundedly;
    // discovery->idle only has the response. Notifications may precede RSP.
    if (interface_ && !deactivationSeen_) {
      const uint32_t started = bus_.now();
      while (!deactivationSeen_) {
        if (elapsed(started) >= 300 || !bus_.powered()) return fail(lostOr(Error::Timeout));
        if (!bus_.pending()) { bus_.pause(1); continue; }
        Packet packet;
        if (!receive(packet) || !notification(packet)) return false;
      }
    }
    active_ = false; discovery_ = false; interface_ = false; credits_ = 0;
    return true;
  }
  bool exchange(const uint8_t *payload, uint8_t length) {
    const uint32_t selected = session_;
    // A tag that left (RF_DEACTIVATE_NTF) is a tag outcome, not a fault.
    if (!drain()) return false;
    if (!sameSession(selected)) return tagFailure(Error::TagResponse);
    const uint32_t started = bus_.now();
    while (credits_ == 0) {
      if (elapsed(started) >= 500) return fail(Error::Timeout);
      if (!bus_.powered()) return fail(Error::PowerLost);
      if (!bus_.pending()) { bus_.pause(1); continue; }
      Packet packet;
      if (!receive(packet) || !notification(packet)) return false;
      if (!sameSession(selected)) return tagFailure(Error::TagResponse);
    }
    Packet frame; frame.header[2] = length; memcpy(frame.payload, payload, length);
    interfaceError_ = false;
    for (uint8_t attempt = 0;; ++attempt) {
      const WriteResult result = bus_.write(frame);
      if (result == WriteResult::Sent) break;
      if (result == WriteResult::Failed || attempt >= 2) return fail(lostOr(Error::Transport));
      if (!drain()) return false;
      if (!sameSession(selected)) return tagFailure(Error::TagResponse);
    }
    if (credits_ != 0xFF) --credits_;
    const uint32_t sentAt = bus_.now();
    while (elapsed(sentAt) < 500 && bus_.powered()) {
      if (!bus_.pending()) { bus_.pause(1); continue; }
      Packet packet;
      if (!receive(packet)) return false;
      if (packet.isData()) {
        if (!sameSession(selected)) return tagFailure(Error::TagResponse);
        last_ = packet; return true;
      }
      if (!notification(packet)) return false;
      if (interfaceError_ || !sameSession(selected)) return tagFailure(Error::TagResponse);
    }
    return fail(lostOr(Error::Timeout));
  }
  bool ack(bool classic) {
    const uint8_t offset = classic ? 1 : 0;
    if (last_.header[2] != offset + 2 ||
        (classic && last_.payload[0] != 0x10) ||
        last_.payload[offset] != 0x0A || last_.payload[offset + 1] != 0x14)
      return tagFailure(Error::TagResponse);
    return true;
  }
};

}  // namespace nci
}  // namespace arbor
