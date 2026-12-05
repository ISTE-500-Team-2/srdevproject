// PN7160 NCI driver against a scripted NFCC: framing, begin(), selection,
// tag memory, credits, faults and the antenna self-test.
#include <cassert>
#include <cstdio>
#include <deque>
#include <functional>
#include <map>
#include <vector>
#include "pn7160_nci.h"

using arbor::nci::AntennaBand;
using arbor::nci::AntennaSample;
using arbor::nci::Error;
using arbor::nci::Packet;
using arbor::nci::Reader;
using arbor::nci::Txldo;
using arbor::nci::WriteResult;
using Bytes = std::vector<uint8_t>;

Bytes concat(Bytes a, const Bytes &b) {
  a.insert(a.end(), b.begin(), b.end());
  return a;
}

// A scripted NFCC with a fake clock. It answers core, config and RF commands
// like a PN7160; tests change its behaviour through the flags and hooks.
struct FakeNfcc : arbor::nci::Transport {
  struct Rx { uint32_t at; Bytes bytes; };
  uint32_t clock = 1000;
  bool power = true, readFails = false, writeFails = false;
  unsigned busyWrites = 0;  // Next writes report Busy (nothing sent).
  std::deque<Rx> rx;
  std::vector<Bytes> written;
  std::map<uint8_t, Bytes> config;
  std::map<uint8_t, bool> ignoreSet;  // SET_CONFIG accepted but not stored.
  bool rejectProp = false, rfActive = false, silent = false;
  uint8_t antennaStatus = 0;
  uint16_t antennaCurrent = 25000, antennaAgc = 0x0345;  // 200.0 mA
  std::function<bool(const Bytes &)> intercept;  // Returns true when it handled a frame.
  std::function<void()> onDiscover, onSelect;
  std::function<void(const Bytes &)> onData;
  Bytes resetInfo = {0x12, 0x02, 0x50, 0x05};

  FakeNfcc() {
    config[0x05] = {0x00};
    config[0x03] = {0x10};  // b4 set, XTAL bit clear: begin() must change it.
    config[0x0E] = {0x00, 0x01, 0xF1, 0xC1, 0x00, 0x00, 0x00, 0x2A, 0x00, 0xC5, 0x00};
    Bytes dpc(87);
    for (size_t i = 0; i < dpc.size(); ++i) dpc[i] = static_cast<uint8_t>(0x40 + i);
    dpc[0] = 0xFF;  // DPC enabled bits set.
    config[0x0B] = dpc;
  }
  uint32_t now() override { return clock; }
  void pause(uint32_t ms) override { clock += ms; }
  bool powered() override { return power; }
  bool pending() override { return power && !rx.empty() && rx.front().at <= clock; }
  bool read(Packet &packet) override {
    if (readFails || !pending()) return false;
    const Bytes bytes = rx.front().bytes;
    rx.pop_front();
    assert(bytes.size() >= 3 && bytes.size() == 3u + bytes[2]);
    memcpy(packet.header, bytes.data(), 3);
    if (bytes[2]) memcpy(packet.payload, bytes.data() + 3, bytes[2]);
    return true;
  }
  WriteResult write(const Packet &packet) override {
    if (!power || writeFails) return WriteResult::Failed;
    if (busyWrites) { --busyWrites; return WriteResult::Busy; }
    const Bytes frame(packet.header, packet.header + 3);
    const Bytes bytes = concat(frame, Bytes(packet.payload, packet.payload + packet.header[2]));
    written.push_back(bytes);
    if (intercept && intercept(bytes)) return WriteResult::Sent;
    if (!silent) respond(bytes);
    return WriteResult::Sent;
  }
  void push(const Bytes &bytes, uint32_t delay = 0) {
    const uint32_t at = clock + delay;
    auto it = rx.begin();
    while (it != rx.end() && it->at <= at) ++it;
    rx.insert(it, Rx{at, bytes});
  }
  void respond(const Bytes &f) {
    const uint8_t mt = f[0], oid = f[1];
    if (mt == 0x20 && oid == 0x00) {
      push({0x40, 0x00, 0x01, 0x00});
      push(concat({0x60, 0x00, 0x09, 0x02, 0x00, 0x20, 0x04, 0x04}, resetInfo));
      rfActive = false;
    } else if (mt == 0x20 && oid == 0x01) {
      push({0x40, 0x01, 0x05, 0x00, 0x1A, 0x7E, 0x06, 0x02});
    } else if (mt == 0x2F && oid == 0x02) {
      if (rejectProp) push({0x4F, 0x02, 0x01, 0x03});
      else push({0x4F, 0x02, 0x05, 0x00, 0x02, 0x50, 0x05, 0x00});
    } else if (mt == 0x20 && oid == 0x03) {
      const Bytes &value = config[f[5]];
      Bytes rsp = {0x40, 0x03, static_cast<uint8_t>(5 + value.size()), 0x00, 0x01, 0xA0, f[5],
                   static_cast<uint8_t>(value.size())};
      push(concat(rsp, value));
    } else if (mt == 0x20 && oid == 0x02) {
      if (!ignoreSet[f[5]]) config[f[5]] = Bytes(f.begin() + 7, f.end());
      push({0x40, 0x02, 0x02, 0x00, 0x00});
    } else if (mt == 0x21 && oid == 0x00) {
      push({0x41, 0x00, 0x01, 0x00});
    } else if (mt == 0x21 && oid == 0x03) {
      push({0x41, 0x03, 0x01, 0x00});
      if (onDiscover) onDiscover();
    } else if (mt == 0x21 && oid == 0x04) {
      push({0x41, 0x04, 0x01, 0x00});
      if (onSelect) onSelect();
    } else if (mt == 0x21 && oid == 0x06) {
      push({0x41, 0x06, 0x01, 0x00});
      if (rfActive) push({0x61, 0x06, 0x02, 0x00, 0x00});
      rfActive = false;
    } else if (mt == 0x2F && oid == 0x3D) {
      const uint16_t value = f[3] == 0x01 ? antennaCurrent : antennaAgc;
      if (antennaStatus) push({0x4F, 0x3D, 0x01, antennaStatus});
      else push({0x4F, 0x3D, 0x03, 0x00, static_cast<uint8_t>(value & 0xFF),
                 static_cast<uint8_t>(value >> 8)});
    } else if (mt == 0x00) {
      if (onData) onData(f);
    }
  }
  // RF_INTF_ACTIVATED_NTF for an NFC-A poll activation.
  void activate(uint8_t protocol, uint8_t rfInterface, const Bytes &uid, int sak,
                Bytes sensRes = {0x44, 0x00}, uint8_t credits = 1, const Bytes &act = {},
                uint32_t delay = 0) {
    Bytes tech = concat(sensRes, Bytes{static_cast<uint8_t>(uid.size())});
    tech = concat(tech, uid);
    if (sak >= 0) tech = concat(tech, Bytes{0x01, static_cast<uint8_t>(sak)});
    else tech.push_back(0x00);
    Bytes payload = {0x01, rfInterface, protocol, 0x00, 0xFF, credits,
                     static_cast<uint8_t>(tech.size())};
    payload = concat(payload, tech);
    payload = concat(payload, Bytes{0x00, 0x00, 0x00, static_cast<uint8_t>(act.size())});
    payload = concat(payload, act);
    push(concat({0x61, 0x05, static_cast<uint8_t>(payload.size())}, payload), delay);
    rfActive = true;
  }
  bool wrote(const Bytes &frame) const {
    for (const Bytes &w : written) if (w == frame) return true;
    return false;
  }
  size_t count(uint8_t mt, uint8_t oid) const {
    size_t n = 0;
    for (const Bytes &w : written) n += w[0] == mt && w[1] == oid;
    return n;
  }
};

const Bytes kClassicUid = {0xDE, 0xAD, 0xBE, 0xEF};
const Bytes kNtagUid = {0x04, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
const uint8_t kKey[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

struct Selected {
  uint8_t uid[10] = {};
  uint8_t length = 0, sak = 0;
  uint16_t atqa = 0;
};

bool selectTag(Reader &reader, Selected &s, uint16_t timeout = 100,
               arbor::nci::CancelFn cancel = nullptr, void *context = nullptr) {
  return reader.select(s.uid, &s.length, &s.sak, &s.atqa, timeout, cancel, context);
}

void started(FakeNfcc &nfcc, Reader &reader, Txldo txldo = Txldo::V3_3) {
  assert(reader.begin(txldo));
  assert(reader.healthy());
  nfcc.written.clear();
}

void selectClassic(FakeNfcc &nfcc, Reader &reader, Selected &s) {
  nfcc.onDiscover = [&] { nfcc.activate(0x80, 0x80, kClassicUid, 0x08, {0x04, 0x00}, 1, {}, 5); };
  assert(selectTag(reader, s));
  nfcc.onDiscover = nullptr;
}

void selectNtag(FakeNfcc &nfcc, Reader &reader, Selected &s) {
  nfcc.onDiscover = [&] { nfcc.activate(0x02, 0x01, kNtagUid, 0x00, {0x44, 0x00}, 1, {}, 5); };
  assert(selectTag(reader, s));
  nfcc.onDiscover = nullptr;
}

// Returns one credit after every data packet, as the PN7160 does.
void creditAfterData(FakeNfcc &nfcc, std::function<Bytes(const Bytes &)> reply) {
  nfcc.onData = [&nfcc, reply](const Bytes &f) {
    const Bytes r = reply(f);
    if (!r.empty()) nfcc.push(r, 2);
    nfcc.push({0x60, 0x06, 0x03, 0x01, 0x00, 0x01}, 3);
  };
}

void beginTests() {
  {
    FakeNfcc nfcc;
    Reader reader(nfcc);
    assert(!reader.healthy() && reader.error() == Error::PowerLost);  // Not started.
    assert(reader.begin(Txldo::V3_3));
    // Exact frames: reset (keep config), init (NCI 2.0), PROP_ACT, then configs.
    assert(nfcc.written[0] == (Bytes{0x20, 0x00, 0x01, 0x00}));
    assert(nfcc.written[1] == (Bytes{0x20, 0x01, 0x02, 0x00, 0x00}));
    assert(nfcc.written[2] == (Bytes{0x2F, 0x02, 0x00}));
    assert(nfcc.written[3] == (Bytes{0x20, 0x03, 0x03, 0x01, 0xA0, 0x05}));
    assert(nfcc.count(0x20, 0x02) == 3);  // A005 unchanged; A003, A00E, A00B written.
    assert(!nfcc.wrote({0x20, 0x02, 0x05, 0x01, 0xA0, 0x05, 0x01, 0x00}));
    assert(nfcc.wrote({0x20, 0x02, 0x05, 0x01, 0xA0, 0x03, 0x01, 0x08}));
    const Bytes pmu33 = {0x00, 0x01, 0x02, 0x02, 0x00, 0x00, 0x00, 0x1A, 0x00, 0x05, 0x00};
    assert(nfcc.wrote(concat({0x20, 0x02, 0x0F, 0x01, 0xA0, 0x0E, 0x0B}, pmu33)));
    // Changed EEPROM: a second reset/init/PROP_ACT, then readback and the map.
    assert(nfcc.count(0x20, 0x00) == 2 && nfcc.count(0x20, 0x01) == 2 &&
           nfcc.count(0x2F, 0x02) == 2);
    assert(nfcc.written.back() == (Bytes{0x21, 0x00, 0x0A, 0x03, 0x02, 0x01, 0x01, 0x04, 0x01,
                                         0x02, 0x80, 0x01, 0x80}));
    assert(nfcc.config[0x0E] == pmu33);
    assert(reader.pmuValid() && memcmp(reader.pmu(), pmu33.data(), 11) == 0);
    assert(reader.txldo() == Txldo::V3_3);
    assert(reader.model() == 0x12 && reader.version() == 0x025005);
    assert(reader.proprietaryActive() && !reader.fieldOn());
    // DPC: only byte 0's top three bits cleared, the rest of the LUT preserved.
    const Bytes dpcSet = nfcc.written[nfcc.written.size() - 8];
    assert(dpcSet[0] == 0x20 && dpcSet[1] == 0x02 && dpcSet[2] == 91 && dpcSet[5] == 0x0B &&
           dpcSet[6] == 87);
    assert(nfcc.config[0x0B][0] == 0x1F && nfcc.config[0x0B][1] == 0x41 &&
           nfcc.config[0x0B][86] == static_cast<uint8_t>(0x40 + 86));
    // A second begin() finds everything already set: no writes, no second reset.
    nfcc.written.clear();
    assert(reader.begin(Txldo::V3_3));
    assert(nfcc.count(0x20, 0x02) == 0 && nfcc.count(0x20, 0x00) == 1);
    // Switching to 3.0 V rewrites only the TXLDO nibble.
    nfcc.written.clear();
    assert(reader.begin(Txldo::V3_0));
    Bytes pmu30 = pmu33;
    pmu30[7] = 0x0A;
    assert(nfcc.wrote(concat({0x20, 0x02, 0x0F, 0x01, 0xA0, 0x0E, 0x0B}, pmu30)));
    assert(nfcc.count(0x20, 0x02) == 1 && nfcc.count(0x20, 0x00) == 2);
    assert(reader.txldo() == Txldo::V3_0 && reader.pmu()[7] == 0x0A);
  }
  puts("PASS begin: reset/init/PROP_ACT frames, A005/A003/A00E/A00B read-modify-write, "
       "reset when changed, readback, discover map; TXLDO 3.3 V and 3.0 V");
  {
    // PMU write that does not stick: readback mismatch is a fault.
    FakeNfcc nfcc;
    nfcc.ignoreSet[0x0E] = true;
    Reader reader(nfcc);
    assert(!reader.begin(Txldo::V3_3) && !reader.healthy() && reader.error() == Error::Rejected);
    assert(!reader.pmuValid());
  }
  {
    // DPC that stays enabled: readback mismatch is a fault.
    FakeNfcc nfcc;
    nfcc.ignoreSet[0x0B] = true;
    Reader reader(nfcc);
    assert(!reader.begin() && reader.error() == Error::Rejected);
  }
  puts("PASS begin verify: PMU or DPC readback that differs fails with Rejected");
  {
    FakeNfcc nfcc;
    nfcc.rejectProp = true;
    Reader reader(nfcc);
    assert(reader.begin() && reader.healthy() && !reader.proprietaryActive());
    // Timeout on PROP_ACT is still a transport-level failure.
    FakeNfcc quiet;
    quiet.intercept = [&](const Bytes &f) { return f[0] == 0x2F && f[1] == 0x02; };
    Reader other(quiet);
    assert(!other.begin() && !other.healthy() && other.error() == Error::Timeout);
  }
  puts("PASS PROP_ACT: rejection leaves the driver healthy; no response is a timeout fault");
  {
    // CORE_RESET_NTF parsing: model and 24-bit version; malformed is a fault.
    FakeNfcc nfcc;
    nfcc.resetInfo = {0x0A, 0x10, 0x12, 0x34};
    Reader reader(nfcc);
    assert(reader.begin() && reader.model() == 0x0A && reader.version() == 0x101234);
    FakeNfcc bad;
    bad.intercept = [&](const Bytes &f) {
      if (f[0] != 0x20 || f[1] != 0x00) return false;
      bad.push({0x40, 0x00, 0x01, 0x00});
      bad.push({0x60, 0x00, 0x08, 0x02, 0x00, 0x20, 0x04, 0x04, 0x12, 0x02, 0x50});  // short
      return true;
    };
    Reader broken(bad);
    assert(!broken.begin() && broken.error() == Error::Malformed);
    // Reset notification before the response is accepted too.
    FakeNfcc early;
    early.intercept = [&](const Bytes &f) {
      if (f[0] != 0x20 || f[1] != 0x00) return false;
      early.push({0x60, 0x00, 0x09, 0x02, 0x00, 0x20, 0x04, 0x04, 0x12, 0x02, 0x50, 0x05});
      early.push({0x40, 0x00, 0x01, 0x00});
      return true;
    };
    Reader ok(early);
    assert(ok.begin() && ok.version() == 0x025005);
  }
  puts("PASS CORE_RESET_NTF: model/version parsed, either order, malformed rejected");
}

void selectTests() {
  {
    FakeNfcc nfcc;
    Reader reader(nfcc);
    started(nfcc, reader);
    Selected s;
    selectClassic(nfcc, reader, s);
    assert(nfcc.written[0] == (Bytes{0x21, 0x03, 0x03, 0x01, 0x00, 0x01}));
    assert(s.length == 4 && memcmp(s.uid, kClassicUid.data(), 4) == 0);
    assert(s.sak == 0x08 && s.atqa == 0x0004);
    assert(reader.protocol() == Reader::kClassic && reader.fieldOn());
    // The next select leaves the old session first (RSP + NTF), then discovers.
    nfcc.written.clear();
    assert(!selectTag(reader, s, 20) && reader.healthy() && reader.error() == Error::NoTag);
    assert(nfcc.written[0] == (Bytes{0x21, 0x06, 0x01, 0x00}));
    assert(nfcc.written[1] == (Bytes{0x21, 0x03, 0x03, 0x01, 0x00, 0x01}));
    assert(nfcc.written[2] == (Bytes{0x21, 0x06, 0x01, 0x00}));
    assert(s.length == 0 && !reader.fieldOn() && reader.protocol() == 0);
  }
  {
    FakeNfcc nfcc;
    Reader reader(nfcc);
    started(nfcc, reader);
    Selected s;
    selectNtag(nfcc, reader, s);
    assert(s.length == 7 && memcmp(s.uid, kNtagUid.data(), 7) == 0 && s.sak == 0 &&
           s.atqa == 0x0044 && reader.protocol() == Reader::kType2);
    // 10-byte UID, SEL_RES absent: SAK 0.
    const Bytes uid10 = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    nfcc.onDiscover = [&] { nfcc.activate(0x02, 0x01, uid10, -1, {0x44, 0x00}, 1, {}, 3); };
    assert(selectTag(reader, s) && s.length == 10 && memcmp(s.uid, uid10.data(), 10) == 0 &&
           s.sak == 0);
    // ISO-DEP on the ISO-DEP interface, with RATS bytes as activation parameters.
    const Bytes uid7 = {0x08, 1, 2, 3, 4, 5, 6};
    nfcc.onDiscover = [&] {
      nfcc.activate(0x04, 0x02, uid7, 0x20, {0x04, 0x03}, 1, {0x05, 0x78, 0x80, 0x70, 0x02}, 3);
    };
    assert(selectTag(reader, s) && s.length == 7 && s.sak == 0x20 && s.atqa == 0x0304);
    assert(reader.protocol() == Reader::kIsoDep);
    // Tag memory operations on ISO-DEP are tag-level failures.
    uint8_t page[4];
    assert(!reader.readPage(4, page) && reader.healthy() && reader.error() == Error::Unsupported);
    assert(!reader.readBlock(4, page) && reader.healthy());
    // NCI 2.0 HRx length + HRx after SEL_RES are accepted.
    nfcc.onDiscover = [&] {
      Bytes p = {0x01, 0x01, 0x02, 0x00, 0xFF, 0x01, 0x0C, 0x44, 0x00, 0x04, 1, 2, 3, 4,
                 0x01, 0x00, 0x02, 0xAA, 0xBB, 0x00, 0x00, 0x00, 0x00};
      nfcc.push(concat({0x61, 0x05, static_cast<uint8_t>(p.size())}, p), 3);
      nfcc.rfActive = true;
    };
    assert(selectTag(reader, s) && s.length == 4 && reader.healthy());
    // An unexpected interface for the protocol: unsupported tag, field stopped, healthy.
    nfcc.onDiscover = [&] { nfcc.activate(0x02, 0x80, kNtagUid, 0x00, {0x44, 0x00}, 1, {}, 3); };
    nfcc.written.clear();
    assert(!selectTag(reader, s) && reader.healthy() && reader.error() == Error::Unsupported);
    assert(nfcc.written.back() == (Bytes{0x21, 0x06, 0x01, 0x00}) && !reader.fieldOn());
    // UID length 5 is not a valid NFCID1 size: unsupported, healthy.
    nfcc.onDiscover = [&] { nfcc.activate(0x02, 0x01, {1, 2, 3, 4, 5}, 0, {0x44, 0}, 1, {}, 3); };
    assert(!selectTag(reader, s) && reader.healthy() && reader.error() == Error::Unsupported);
  }
  {
    // Two tags: discovery notifications, then RF_DISCOVER_SELECT of the first,
    // with the interface mapped from its protocol.
    FakeNfcc nfcc;
    Reader reader(nfcc);
    started(nfcc, reader);
    nfcc.onDiscover = [&] {
      nfcc.push({0x61, 0x03, 0x09, 0x01, 0x80, 0x00, 0x04, 0x04, 0x00, 0x04, 0x08, 0x02}, 3);
      nfcc.push({0x61, 0x03, 0x09, 0x02, 0x02, 0x00, 0x04, 0x44, 0x00, 0x07, 0x00, 0x00}, 4);
    };
    nfcc.onSelect = [&] { nfcc.activate(0x80, 0x80, kClassicUid, 0x08, {0x04, 0x00}, 1, {}, 2); };
    Selected s;
    assert(selectTag(reader, s) && s.length == 4);
    assert(nfcc.wrote({0x21, 0x04, 0x03, 0x01, 0x80, 0x80}));
    assert(nfcc.count(0x21, 0x04) == 1);
    nfcc.onSelect = [&] { nfcc.activate(0x02, 0x01, kNtagUid, 0x00, {0x44, 0x00}, 1, {}, 2); };
    nfcc.onDiscover = [&] {
      nfcc.push({0x61, 0x03, 0x09, 0x01, 0x02, 0x00, 0x04, 0x44, 0x00, 0x07, 0x00, 0x02}, 3);
      nfcc.push({0x61, 0x03, 0x09, 0x02, 0x04, 0x00, 0x04, 0x04, 0x00, 0x07, 0x20, 0x00}, 4);
    };
    assert(selectTag(reader, s) && s.length == 7);
    assert(nfcc.wrote({0x21, 0x04, 0x03, 0x01, 0x02, 0x01}));
  }
  puts("PASS select: Classic 4-byte, Type 2 7-byte, 10-byte, ISO-DEP; SAK/ATQA; interface per "
       "protocol; unsupported tags stay healthy");
  {
    // Cancel while waiting: discovery stops, no tag, healthy.
    FakeNfcc nfcc;
    Reader reader(nfcc);
    started(nfcc, reader);
    struct Cancel { FakeNfcc *nfcc; uint32_t at; unsigned calls; };
    Cancel cancel{&nfcc, nfcc.clock + 30, 0};
    auto fn = [](void *context) {
      Cancel *c = static_cast<Cancel *>(context);
      ++c->calls;
      return c->nfcc->clock >= c->at;
    };
    Selected s;
    assert(!selectTag(reader, s, 1000, fn, &cancel));
    assert(reader.healthy() && reader.error() == Error::Cancelled && !reader.fieldOn());
    assert(nfcc.clock < cancel.at + 5 && cancel.calls > 20);
    assert(nfcc.written.back() == (Bytes{0x21, 0x06, 0x01, 0x00}));
    // holdField: discovery for the whole time, then idle.
    nfcc.written.clear();
    const uint32_t before = nfcc.clock;
    assert(reader.holdField(200) && reader.healthy() && !reader.fieldOn());
    assert(nfcc.clock - before >= 200);
    assert(nfcc.written.size() == 2 && nfcc.written[1] == (Bytes{0x21, 0x06, 0x01, 0x00}));
    // A tag ends holdField early, and it still ends in idle.
    nfcc.onDiscover = [&] { nfcc.activate(0x02, 0x01, kNtagUid, 0, {0x44, 0x00}, 1, {}, 10); };
    const uint32_t start = nfcc.clock;
    assert(reader.holdField(500) && nfcc.clock - start < 50 && !reader.fieldOn());
    assert(reader.protocol() == 0);
    // idle() from idle sends nothing.
    nfcc.written.clear();
    assert(reader.idle() && nfcc.written.empty());
  }
  puts("PASS cancel/hold/idle: cancel stops discovery as no-tag; holdField runs then idles; "
       "a tag ends it early");
}

void memoryTests() {
  {
    FakeNfcc nfcc;
    Reader reader(nfcc);
    started(nfcc, reader);
    Selected s;
    selectClassic(nfcc, reader, s);
    Bytes block(16);
    for (int i = 0; i < 16; ++i) block[i] = static_cast<uint8_t>(0xA0 + i);
    creditAfterData(nfcc, [&](const Bytes &f) -> Bytes {
      if (f[3] == 0x40) return {0x00, 0x00, 0x02, 0x40, 0x00};
      if (f[3] == 0x10 && f[4] == 0x30) {
        return concat(concat({0x00, 0x00, 0x12, 0x10}, block), {0x00});
      }
      return {0x00, 0x00, 0x03, 0x10, 0x0A, 0x14};
    });
    nfcc.written.clear();
    assert(reader.authenticate(kClassicUid.data(), 4, 4, kKey));
    assert(nfcc.written[0] == (Bytes{0x00, 0x00, 0x09, 0x40, 0x01, 0x10, 0xFF, 0xFF, 0xFF, 0xFF,
                                     0xFF, 0xFF}));
    uint8_t out[16];
    assert(reader.readBlock(7, out) && memcmp(out, block.data(), 16) == 0);  // Sector trailer.
    assert(nfcc.written[1] == (Bytes{0x00, 0x00, 0x03, 0x10, 0x30, 0x07}));
    assert(reader.readBlock(63, out));
    assert(!reader.readBlock(64, out) && reader.healthy() && reader.error() == Error::Unsupported);
    // Any block < 64 authenticates its own sector.
    assert(reader.authenticate(kClassicUid.data(), 4, 63, kKey));
    assert(nfcc.written.back()[4] == 15);
    assert(!reader.authenticate(kClassicUid.data(), 4, 64, kKey) && reader.healthy());
    const Bytes otherUid = {0xDE, 0xAD, 0xBE, 0xEE};
    assert(!reader.authenticate(otherUid.data(), 4, 4, kKey) && reader.healthy());
    // Write: command, ack, 16-byte body, ack.
    nfcc.written.clear();
    assert(reader.writeBlock(5, block.data()));
    assert(nfcc.written[0] == (Bytes{0x00, 0x00, 0x03, 0x10, 0xA0, 0x05}));
    assert(nfcc.written[1] == concat({0x00, 0x00, 0x11, 0x10}, block));
    for (uint8_t b : {0, 3, 7, 8, 63}) {
      assert(!reader.writeBlock(b, block.data()) && reader.healthy() &&
             reader.error() == Error::Unsupported);
    }
    assert(nfcc.written.size() == 2);  // Refused writes put nothing on the bus.
    assert(reader.writeBlock(4, block.data()) && reader.writeBlock(6, block.data()));
    // Tag NAK of the write: tag-level failure.
    nfcc.onData = nullptr;
    creditAfterData(nfcc, [](const Bytes &) -> Bytes {
      return {0x00, 0x00, 0x03, 0x10, 0x04, 0x14};
    });
    assert(!reader.writeBlock(4, block.data()) && reader.healthy() &&
           reader.error() == Error::TagResponse);
    // Auth failure status: tag-level.
    creditAfterData(nfcc, [](const Bytes &) -> Bytes { return {0x00, 0x00, 0x02, 0x40, 0x03}; });
    assert(!reader.authenticate(kClassicUid.data(), 4, 4, kKey) && reader.healthy());
    // Type 2 calls on Classic are unsupported.
    uint8_t version[8];
    assert(!reader.tagVersion(version) && !reader.readPage(4, out) && reader.healthy());
  }
  puts("PASS classic: auth/read/write framing and acks, block 7 and <64 reads, writes 4..6 only, "
       "NAK is tag-level");
  {
    FakeNfcc nfcc;
    Reader reader(nfcc);
    started(nfcc, reader);
    Selected s;
    selectNtag(nfcc, reader, s);
    const Bytes version = {0x00, 0x04, 0x04, 0x02, 0x01, 0x00, 0x0F, 0x03};
    creditAfterData(nfcc, [&](const Bytes &f) -> Bytes {
      if (f[3] == 0x30) {
        Bytes data(16);
        for (int i = 0; i < 16; ++i) data[i] = static_cast<uint8_t>(f[4] * 4 + i);
        return concat(concat({0x00, 0x00, 0x11}, data), {0x00});
      }
      if (f[3] == 0x60) return concat(concat({0x00, 0x00, 0x09}, version), {0x00});
      return {0x00, 0x00, 0x02, 0x0A, 0x14};
    });
    nfcc.written.clear();
    uint8_t page[4];
    for (uint8_t p : {2, 3, 16, 37, 41, 131, 227}) {
      assert(reader.readPage(p, page) && page[0] == static_cast<uint8_t>(p * 4) &&
             page[3] == static_cast<uint8_t>(p * 4 + 3));
    }
    assert(nfcc.written[0] == (Bytes{0x00, 0x00, 0x02, 0x30, 0x02}));
    uint8_t got[8];
    assert(reader.tagVersion(got) && memcmp(got, version.data(), 8) == 0);
    assert(nfcc.written.back() == (Bytes{0x00, 0x00, 0x01, 0x60}));
    const uint8_t data[4] = {0x03, 0x00, 0xFE, 0x00};
    nfcc.written.clear();
    assert(reader.writePage(4, data) && reader.writePage(15, data));
    assert(nfcc.written[0] == (Bytes{0x00, 0x00, 0x06, 0xA2, 0x04, 0x03, 0x00, 0xFE, 0x00}));
    for (uint8_t p : {0, 2, 3, 16, 41}) {
      assert(!reader.writePage(p, data) && reader.healthy() &&
             reader.error() == Error::Unsupported);
    }
    assert(nfcc.written.size() == 2);
    // GET_VERSION on a tag that NAKs it (short frame): tag-level.
    creditAfterData(nfcc, [](const Bytes &) -> Bytes { return {0x00, 0x00, 0x02, 0x00, 0x00}; });
    assert(!reader.tagVersion(got) && reader.healthy() && reader.error() == Error::TagResponse);
    // RF timeout reported through CORE_INTERFACE_ERROR_NTF: tag-level.
    nfcc.onData = [&](const Bytes &) {
      nfcc.push({0x60, 0x08, 0x02, 0xB2, 0x00}, 5);
      nfcc.push({0x60, 0x06, 0x03, 0x01, 0x00, 0x01}, 6);
    };
    assert(!reader.readPage(4, page) && reader.healthy() && reader.error() == Error::TagResponse);
    // Tag left: RF_DEACTIVATE_NTF (discovery) during the read is tag-level, and a
    // later activation outside select never becomes a session.
    nfcc.onData = [&](const Bytes &) {
      nfcc.push({0x61, 0x06, 0x02, 0x03, 0x02}, 5);
      nfcc.activate(0x02, 0x01, kNtagUid, 0x00, {0x44, 0x00}, 1, {}, 8);
    };
    nfcc.rfActive = false;
    assert(!reader.readPage(4, page) && reader.healthy() && reader.error() == Error::TagResponse);
    assert(reader.fieldOn() && reader.protocol() == 0);
    assert(!reader.readPage(4, page) && reader.error() == Error::Unsupported);
    nfcc.clock += 20;
    assert(reader.idle() && reader.healthy() && !reader.fieldOn());
  }
  puts("PASS type 2: read any page, GET_VERSION, write 4..15 only with ACK; NAK, RF error and "
       "tag removal are tag-level");
}

void creditTests() {
  FakeNfcc nfcc;
  Reader reader(nfcc);
  started(nfcc, reader);
  Selected s;
  selectNtag(nfcc, reader, s);  // One initial credit.
  bool returnCredit = false, piggyback = false;
  nfcc.onData = [&](const Bytes &) {
    Bytes data = concat(Bytes(16, 0x55), {0x00});
    nfcc.push(concat({0x00, static_cast<uint8_t>(piggyback ? 0x01 : 0x00), 0x11}, data), 2);
    if (returnCredit) nfcc.push({0x60, 0x06, 0x03, 0x01, 0x00, 0x01}, 40);
  };
  uint8_t page[4];
  assert(reader.readPage(4, page));  // Uses the only credit.
  // No credit back: the next exchange waits, then times out as a fault.
  const uint32_t before = nfcc.clock;
  assert(!reader.readPage(5, page) && !reader.healthy() && reader.error() == Error::Timeout);
  assert(nfcc.clock - before >= 500);
  // CORE_CONN_CREDITS_NTF arriving late returns the credit.
  started(nfcc, reader);
  selectNtag(nfcc, reader, s);
  returnCredit = true;
  assert(reader.readPage(4, page) && reader.readPage(5, page) && reader.readPage(6, page));
  // Credit piggybacked on the data header.
  started(nfcc, reader);
  selectNtag(nfcc, reader, s);
  returnCredit = false; piggyback = true;
  assert(reader.readPage(4, page) && reader.readPage(5, page) && reader.readPage(6, page));
  // Flow control disabled (0xFF credits): never waits.
  started(nfcc, reader);
  nfcc.onDiscover = [&] { nfcc.activate(0x02, 0x01, kNtagUid, 0x00, {0x44, 0x00}, 0xFF, {}, 3); };
  assert(selectTag(reader, s));
  piggyback = false;
  for (uint8_t p = 4; p < 10; ++p) assert(reader.readPage(p, page));
  // A malformed credits notification is a fault.
  nfcc.onData = [&](const Bytes &) { nfcc.push({0x60, 0x06, 0x02, 0x01, 0x00}, 2); };
  assert(!reader.readPage(4, page) && !reader.healthy() && reader.error() == Error::Malformed);
  puts("PASS credits: one per data packet, returned by CONN_CREDITS_NTF or piggyback, 0xFF "
       "disables, none back times out");
}

void faultTests() {
  // Each case starts healthy with an active Type 2 tag, then breaks something.
  struct Case { const char *name; std::function<void(FakeNfcc &)> arm; Error expected; };
  const std::vector<Case> cases = {
    {"malformed get_config", [](FakeNfcc &n) {
       n.intercept = [&n](const Bytes &f) {
         if (f[0] != 0x20 || f[1] != 0x03) return false;
         n.push({0x40, 0x03, 0x06, 0x00, 0x01, 0xA0, 0x05, 0x02, 0x00});  // length 2 != 1
         return true;
       };
     }, Error::Malformed},
    {"fragmented", [](FakeNfcc &n) {
       n.onData = [&n](const Bytes &) { n.push({0x10, 0x00, 0x02, 0x00, 0x00}, 2); };
     }, Error::Fragmented},
    {"unexpected ntf", [](FakeNfcc &n) {
       n.onData = [&n](const Bytes &) { n.push({0x62, 0x01, 0x01, 0x00}, 2); };
     }, Error::Unexpected},
    {"unexpected rsp", [](FakeNfcc &n) {
       n.onData = [&n](const Bytes &) { n.push({0x41, 0x03, 0x01, 0x00}, 2); };
     }, Error::Unexpected},
    {"data on other conn", [](FakeNfcc &n) {
       n.onData = [&n](const Bytes &) { n.push({0x01, 0x00, 0x01, 0x00}, 2); };
     }, Error::Malformed},
    {"controller reset", [](FakeNfcc &n) {
       n.onData = [&n](const Bytes &) {
         n.push({0x60, 0x00, 0x09, 0x00, 0x01, 0x20, 0x04, 0x04, 0x12, 0x02, 0x50, 0x05}, 2);
       };
     }, Error::ControllerReset},
    {"generic error", [](FakeNfcc &n) {
       n.onData = [&n](const Bytes &) { n.push({0x60, 0x07, 0x01, 0x03}, 2); };
     }, Error::ControllerError},
    {"read fails", [](FakeNfcc &n) {
       n.onData = [&n](const Bytes &) { n.push({0x00, 0x00, 0x01, 0x00}, 2); n.readFails = true; };
     }, Error::Transport},
    {"write fails", [](FakeNfcc &n) { n.writeFails = true; }, Error::Transport},
    {"no response", [](FakeNfcc &n) { n.onData = nullptr; }, Error::Timeout},
    {"power lost", [](FakeNfcc &n) { n.power = false; }, Error::PowerLost},
    {"bad activation", [](FakeNfcc &n) {
       n.onData = [&n](const Bytes &) {
         n.push({0x61, 0x06, 0x02, 0x03, 0x02}, 2);
         n.push({0x61, 0x05, 0x0C, 0x01, 0x01, 0x02, 0x00, 0xFF, 0x01, 0x09, 0x44, 0x00, 0x07,
                 0x01, 0x02}, 3);  // Technology parameters run past the packet.
       };
     }, Error::Malformed},
  };
  for (const Case &c : cases) {
    FakeNfcc nfcc;
    Reader reader(nfcc);
    started(nfcc, reader);
    Selected s;
    selectNtag(nfcc, reader, s);
    nfcc.onData = [&nfcc](const Bytes &) {
      nfcc.push(concat({0x00, 0x00, 0x11}, Bytes(17, 0x00)), 2);
      nfcc.push({0x60, 0x06, 0x03, 0x01, 0x00, 0x01}, 3);
    };
    c.arm(nfcc);
    uint8_t page[4];
    bool ok = reader.readPage(4, page);
    if (c.expected == Error::Malformed && nfcc.intercept) {
      ok = reader.begin();
    } else if (c.expected == Error::Malformed && reader.healthy()) {
      // The tag left (tag-level); the bad activation is read by the next call.
      nfcc.clock += 10;
      ok = reader.idle();
    }
    if (ok || reader.healthy() || reader.error() != c.expected) {
      printf("FAIL %s: ok=%d healthy=%d error=%s\n", c.name, ok, reader.healthy(),
             arbor::nci::errorName(reader.error()));
      assert(false);
    }
    // Once unhealthy, calls fail at once with the same error and no traffic.
    nfcc.power = true; nfcc.readFails = false; nfcc.writeFails = false;
    const size_t frames = nfcc.written.size();
    assert(!reader.readPage(4, page) && !selectTag(reader, s) && !reader.idle());
    AntennaSample sample;
    assert(!reader.measureAntenna(sample) && !reader.holdField(10));
    assert(reader.error() == c.expected && nfcc.written.size() == frames);
    // begin() recovers.
    nfcc.intercept = nullptr; nfcc.rx.clear();
    assert(reader.begin() && reader.healthy());
  }
  {
    // Discovery-time RF errors and failed activations are tag events, not faults.
    FakeNfcc nfcc;
    Reader reader(nfcc);
    started(nfcc, reader);
    nfcc.onDiscover = [&] {
      nfcc.push({0x60, 0x07, 0x01, 0xA1}, 3);
      nfcc.push({0x60, 0x07, 0x01, 0xB0}, 4);
    };
    Selected s;
    assert(!selectTag(reader, s, 30) && reader.healthy() && reader.error() == Error::NoTag);
    // A second activation without a deactivation in between is a fault.
    selectNtag(nfcc, reader, s);
    nfcc.activate(0x02, 0x01, kNtagUid, 0x00);
    assert(!reader.idle() && reader.error() == Error::Unexpected);
  }
  {
    // A Busy write (IRQ already high) reads the waiting packet, then retries.
    FakeNfcc nfcc;
    Reader reader(nfcc);
    started(nfcc, reader);
    nfcc.busyWrites = 1;
    Selected s;
    assert(!selectTag(reader, s, 10) && reader.healthy());
    nfcc.busyWrites = 3;
    assert(!selectTag(reader, s, 10) && !reader.healthy() && reader.error() == Error::Transport);
  }
  puts("PASS faults: malformed, fragmented, unexpected, reset, controller error, transport, "
       "timeout, power lost -> unhealthy, silent until begin()");
}

void antennaTests() {
  assert(arbor::nci::antennaDeciMa(25000) == 2000);  // 25000 x 8 uA = 200.0 mA
  assert(arbor::nci::antennaDeciMa(30625) == 2450);
  assert(arbor::nci::antennaDeciMa(65535) == 5242);
  {
    FakeNfcc nfcc;
    Reader reader(nfcc);
    started(nfcc, reader);
    nfcc.antennaCurrent = 27500;  // 220.0 mA
    AntennaSample sample;
    assert(reader.measureAntenna(sample) && sample.currentDeciMa == 2200 && sample.agc == 0x0345);
    assert(nfcc.written[0] == (Bytes{0x2F, 0x3D, 0x02, 0x01, 0x80}));
    assert(nfcc.written[1] == (Bytes{0x2F, 0x3D, 0x02, 0x02, 0x01}));
    assert(!reader.fieldOn() && reader.healthy());
    // From an active tag session, it idles first.
    Selected s;
    selectNtag(nfcc, reader, s);
    nfcc.written.clear();
    assert(reader.measureAntenna(sample));
    assert(nfcc.written[0] == (Bytes{0x21, 0x06, 0x01, 0x00}));
    // Rejected: unavailable, still healthy.
    nfcc.antennaStatus = 0x03;
    assert(!reader.measureAntenna(sample) && reader.healthy() &&
           reader.error() == Error::Unsupported && sample.currentDeciMa == 0);
    // Short success response: unavailable, still healthy.
    nfcc.antennaStatus = 0;
    nfcc.intercept = [&](const Bytes &f) {
      if (f[0] != 0x2F || f[1] != 0x3D) return false;
      nfcc.push({0x4F, 0x3D, 0x02, 0x00, 0x10});
      return true;
    };
    assert(!reader.measureAntenna(sample) && reader.healthy());
    // No response: a fault, and the field state stays on (unknown).
    nfcc.intercept = [&](const Bytes &f) { return f[0] == 0x2F && f[1] == 0x3D; };
    assert(!reader.measureAntenna(sample) && !reader.healthy() &&
           reader.error() == Error::Timeout && reader.fieldOn());
  }
  puts("PASS antenna self-test: frames, LSB-first parse, x8 uA scale, rejection is unavailable");
  assert(arbor::nci::median3(1, 2, 3) == 2 && arbor::nci::median3(3, 2, 1) == 2);
  assert(arbor::nci::median3(2, 3, 1) == 2 && arbor::nci::median3(1, 3, 2) == 2);
  assert(arbor::nci::median3(5, 5, 1) == 5 && arbor::nci::median3(0, 65535, 7) == 7);
  using arbor::nci::classifyAntenna;
  assert(classifyAntenna(0) == AntennaBand::SeverelyDetuned);
  assert(classifyAntenna(1099) == AntennaBand::SeverelyDetuned);  // 109.9
  assert(classifyAntenna(1100) == AntennaBand::Detuned);          // 110.0
  assert(classifyAntenna(1499) == AntennaBand::Detuned);          // 149.9
  assert(classifyAntenna(1500) == AntennaBand::Ok);               // 150.0
  assert(classifyAntenna(2450) == AntennaBand::Ok);               // 245.0
  assert(classifyAntenna(2451) == AntennaBand::Borderline);       // 245.1
  assert(classifyAntenna(2500) == AntennaBand::Borderline);       // 250.0
  assert(classifyAntenna(2501) == AntennaBand::Overload);         // 250.1
  assert(!strcmp(arbor::nci::antennaBandName(AntennaBand::Unavailable), "unavailable"));
  assert(!strcmp(arbor::nci::antennaBandName(AntennaBand::SeverelyDetuned), "severely_detuned"));
  assert(!strcmp(arbor::nci::antennaBandName(AntennaBand::Detuned), "detuned"));
  assert(!strcmp(arbor::nci::antennaBandName(AntennaBand::Ok), "ok"));
  assert(!strcmp(arbor::nci::antennaBandName(AntennaBand::Borderline), "borderline"));
  assert(!strcmp(arbor::nci::antennaBandName(AntennaBand::Overload), "overload"));
  assert(arbor::nci::antennaNeedsTxldoDrop(AntennaBand::Borderline));
  assert(arbor::nci::antennaNeedsTxldoDrop(AntennaBand::Overload));
  assert(!arbor::nci::antennaNeedsTxldoDrop(AntennaBand::Ok));
  assert(!arbor::nci::antennaNeedsTxldoDrop(AntennaBand::Detuned));
  assert(!arbor::nci::antennaNeedsTxldoDrop(AntennaBand::Unavailable));
  puts("PASS antenna bands: median3 and every Table 5 boundary (109.9 .. 250.1 mA)");
}

int main() {
  beginTests();
  selectTests();
  memoryTests();
  creditTests();
  faultTests();
  antennaTests();
  return 0;
}
