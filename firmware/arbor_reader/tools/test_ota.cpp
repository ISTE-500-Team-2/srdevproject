// ota_update.h against a fake flash sink: manifest parsing, the chip-ID and
// digest gates, chunking, abort paths, and the post-update health decision.
#include <cassert>
#include <cstdio>
#include <string>
#include <vector>
#include "Arduino.h"
#include <ArduinoJson.h>
#include "../ota_update.h"

struct FakeSink {
  bool beginOk = true, writeOk = true, endOk = true;
  bool begun = false, ended = false, aborted = false;
  std::vector<uint8_t> flash;
  bool begin(uint32_t) { begun = true; return beginOk; }
  bool write(const uint8_t *data, size_t length) {
    if (!writeOk) return false;
    flash.insert(flash.end(), data, data + length);
    return true;
  }
  bool end() { ended = true; return endOk; }
  void abort() { aborted = true; }
};

static std::vector<uint8_t> image(uint16_t chip, size_t size) {
  std::vector<uint8_t> bytes(size);
  for (size_t i = 0; i < size; ++i) bytes[i] = static_cast<uint8_t>(i * 7 + 3);
  bytes[0] = 0xE9;
  bytes[12] = static_cast<uint8_t>(chip);
  bytes[13] = static_cast<uint8_t>(chip >> 8);
  return bytes;
}

static void digest(const std::vector<uint8_t> &bytes, uint8_t out[32]) {
  arbor::Sha256 hash;
  assert(hash.start() && hash.update(bytes.data(), bytes.size()) && hash.finish(out));
}

static void feed(arbor::OtaStream<FakeSink> &stream, const std::vector<uint8_t> &bytes, size_t chunk,
                 bool expectOk = true) {
  bool ok = true;
  for (size_t at = 0; at < bytes.size() && ok; at += chunk) {
    ok = stream.write(bytes.data() + at, std::min(chunk, bytes.size() - at));
  }
  assert(ok == expectOk);
}

int main() {
  // SHA-256 stand-in against FIPS 180-4 vectors.
  {
    uint8_t out[32];
    arbor::Sha256 hash;
    assert(hash.start() && hash.update(reinterpret_cast<const uint8_t *>("abc"), 3) && hash.finish(out));
    assert(arbor::toHex(out, 32) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    const char *two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    arbor::Sha256 second;
    assert(second.start() && second.update(reinterpret_cast<const uint8_t *>(two), strlen(two)) && second.finish(out));
    assert(arbor::toHex(out, 32) == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
  }

  // Manifest parsing.
  const char *sha = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
  auto manifest = [&](const std::string &extra) {
    return String(R"({"type":"ota","session":"0123abcd","counter":7,"size":4096,"board":"big","version":"1.9.0","sha256":")") +
           sha + "\"" + String(extra) + "}";
  };
  arbor::OtaManifest parsed;
  const char *error = nullptr;
  assert(arbor::parseOtaManifest(manifest(""), parsed, error) && error == nullptr);
  assert(parsed.session == "0123abcd" && parsed.counter == 7 && parsed.size == 4096);
  assert(parsed.board == "big" && parsed.version == "1.9.0" && parsed.sha256[0] == 0xba && parsed.sha256[31] == 0xad);
  assert(!arbor::parseOtaManifest("not json", parsed, error) && String(error) == "INVALID_MANIFEST");
  assert(!arbor::parseOtaManifest(R"({"type":"ota"})", parsed, error));
  assert(!arbor::parseOtaManifest(String(manifest("")).substr(0, 40), parsed, error));
  {
    String wrongType = manifest("");
    wrongType.replace(wrongType.find("\"ota\""), 5, "\"otb\"");
    assert(!arbor::parseOtaManifest(wrongType, parsed, error));
    String shortSha = manifest("");
    shortSha.replace(shortSha.find(sha), 64, "abcd");
    assert(!arbor::parseOtaManifest(shortSha, parsed, error));
    String tiny = manifest("");
    tiny.replace(tiny.find("4096"), 4, "8");
    assert(!arbor::parseOtaManifest(tiny, parsed, error));
    String negative = manifest("");
    negative.replace(negative.find("4096"), 4, "-1");
    assert(!arbor::parseOtaManifest(negative, parsed, error));
    assert(!arbor::parseOtaManifest(String(arbor::kOtaManifestMaxBytes + 1, ' '), parsed, error));
  }

  // A good image, delivered in awkward chunk sizes (header split across them).
  for (size_t chunk : {1u, 5u, 23u, 24u, 25u, 4096u}) {
    const auto bytes = image(0x0005, 5000);
    uint8_t expected[32];
    digest(bytes, expected);
    FakeSink sink;
    {
      arbor::OtaStream<FakeSink> stream(sink, 0x0005, 1310720);
      assert(stream.begin(bytes.size(), expected));
      feed(stream, bytes, chunk);
      assert(stream.received() == bytes.size());
      assert(stream.finish() && stream.error() == nullptr);
    }
    assert(sink.ended && !sink.aborted && sink.flash == bytes);
  }

  // An image for the other chip never reaches flash.
  {
    const auto bytes = image(0x0000, 5000);
    uint8_t expected[32];
    digest(bytes, expected);
    FakeSink sink;
    arbor::OtaStream<FakeSink> stream(sink, 0x0005, 1310720);
    assert(stream.begin(bytes.size(), expected));
    feed(stream, bytes, 10, false);
    assert(String(stream.error()) == "WRONG_CHIP" && sink.flash.empty() && sink.aborted);
    assert(!stream.finish());
  }
  // Not an ESP image at all.
  {
    auto bytes = image(0x0005, 100);
    bytes[0] = 0x7F;
    uint8_t expected[32];
    digest(bytes, expected);
    FakeSink sink;
    arbor::OtaStream<FakeSink> stream(sink, 0x0005, 1310720);
    assert(stream.begin(bytes.size(), expected));
    feed(stream, bytes, 100, false);
    assert(String(stream.error()) == "NOT_AN_IMAGE" && sink.flash.empty() && sink.aborted);
  }
  // A corrupted byte fails the digest; the slot is aborted, never activated.
  {
    auto bytes = image(0x0000, 3000);
    uint8_t expected[32];
    digest(bytes, expected);
    bytes[2000] ^= 1;
    FakeSink sink;
    arbor::OtaStream<FakeSink> stream(sink, 0x0000, 1310720);
    assert(stream.begin(bytes.size(), expected));
    feed(stream, bytes, 512);
    assert(!stream.finish() && String(stream.error()) == "DIGEST_MISMATCH");
    assert(sink.aborted && !sink.ended);
  }
  // Too short, too long, and too big for the slot.
  {
    const auto bytes = image(0x0000, 3000);
    uint8_t expected[32];
    digest(bytes, expected);
    FakeSink sink;
    {
      arbor::OtaStream<FakeSink> stream(sink, 0x0000, 1310720);
      assert(stream.begin(bytes.size(), expected));
      stream.write(bytes.data(), 2999);
      assert(!stream.finish() && String(stream.error()) == "IMAGE_INCOMPLETE" && sink.aborted);
    }
    FakeSink longer;
    {
      arbor::OtaStream<FakeSink> stream(longer, 0x0000, 1310720);
      assert(stream.begin(bytes.size() - 1, expected));
      feed(stream, bytes, 1000, false);
      assert(String(stream.error()) == "IMAGE_TOO_LONG" && longer.aborted);
    }
    FakeSink big;
    arbor::OtaStream<FakeSink> stream(big, 0x0000, 2048);
    assert(!stream.begin(bytes.size(), expected) && String(stream.error()) == "IMAGE_TOO_LARGE" && !big.begun);
  }
  // Abandoned mid-transfer (client vanished): the destructor aborts the slot.
  {
    const auto bytes = image(0x0000, 3000);
    uint8_t expected[32];
    digest(bytes, expected);
    FakeSink sink;
    {
      arbor::OtaStream<FakeSink> stream(sink, 0x0000, 1310720);
      assert(stream.begin(bytes.size(), expected));
      stream.write(bytes.data(), 100);
    }
    assert(sink.aborted && !sink.ended);
  }
  // Flash and validation failures.
  {
    const auto bytes = image(0x0000, 3000);
    uint8_t expected[32];
    digest(bytes, expected);
    FakeSink failingWrite;
    failingWrite.writeOk = false;
    arbor::OtaStream<FakeSink> one(failingWrite, 0x0000, 1310720);
    assert(one.begin(bytes.size(), expected));
    feed(one, bytes, 1000, false);
    assert(String(one.error()) == "FLASH_WRITE_FAILED" && failingWrite.aborted);

    FakeSink invalid;
    invalid.endOk = false;
    arbor::OtaStream<FakeSink> two(invalid, 0x0000, 1310720);
    assert(two.begin(bytes.size(), expected));
    feed(two, bytes, 1000);
    assert(!two.finish() && String(two.error()) == "IMAGE_INVALID" && invalid.ended && !invalid.aborted);

    FakeSink noSlot;
    noSlot.beginOk = false;
    arbor::OtaStream<FakeSink> three(noSlot, 0x0000, 1310720);
    assert(!three.begin(bytes.size(), expected) && String(three.error()) == "OTA_BEGIN_FAILED");
    assert(!three.write(bytes.data(), 10) && !noSlot.aborted);
  }

  // Post-update health: valid only after a signed controller message while
  // the NFC task runs; otherwise roll back at the deadline.
  {
    arbor::OtaHealth normal(false);
    assert(normal.tick(10, false, false) == arbor::OtaHealth::Action::None);
    assert(normal.tick(arbor::OtaHealth::kDeadlineMs + 1, false, false) == arbor::OtaHealth::Action::None);

    arbor::OtaHealth proven(true);
    assert(proven.tick(1000, false, true) == arbor::OtaHealth::Action::None);
    assert(proven.tick(2000, true, false) == arbor::OtaHealth::Action::None);  // NFC task dead.
    assert(proven.tick(3000, true, true) == arbor::OtaHealth::Action::MarkValid);
    assert(!proven.pending());
    assert(proven.tick(arbor::OtaHealth::kDeadlineMs, false, false) == arbor::OtaHealth::Action::None);

    arbor::OtaHealth silent(true);
    assert(silent.tick(arbor::OtaHealth::kDeadlineMs - 1, false, true) == arbor::OtaHealth::Action::None);
    assert(silent.tick(arbor::OtaHealth::kDeadlineMs, false, true) == arbor::OtaHealth::Action::RollBack);
    assert(silent.tick(arbor::OtaHealth::kDeadlineMs + 1, true, true) == arbor::OtaHealth::Action::None);
  }

  puts("PASS OTA: manifest checks, chip/magic gate before flash, digest, size bounds, abort on failure, post-update health");

  // The obsidian board marker: found across any chunk split, with its NUL,
  // after partial matches; absent from other images.
  {
    const char kMarker[] = "ARBOR-IMAGE-BOARD:obsidian";
    std::vector<uint8_t> image(5000, 0xA5);
    const std::string tricky = "ARBOR-IMAGE-BOARD:obsARBOR-IMAGE-BOARD:obsidian";
    memcpy(image.data() + 3000, tricky.c_str(), tricky.size() + 1);
    for (size_t split = 1; split < image.size(); split += 97) {
      arbor::ImageMarker marker(kMarker);
      for (size_t at = 0; at < image.size(); at += split) {
        marker.update(image.data() + at, std::min(split, image.size() - at));
      }
      assert(marker.found());
    }
    std::vector<uint8_t> other(5000, 0xA5);
    const std::string longer = "ARBOR-IMAGE-BOARD:obsidian2";  // No NUL right after "obsidian".
    memcpy(other.data() + 100, longer.c_str(), longer.size() + 1);
    const std::string cut = "ARBOR-IMAGE-BOARD:obsidia";
    memcpy(other.data() + 2000, cut.c_str(), cut.size() + 1);
    arbor::ImageMarker miss(kMarker);
    miss.update(other.data(), other.size());
    assert(!miss.found());
    arbor::ImageMarker mini("ARBOR-IMAGE-BOARD:mini");
    mini.update(image.data(), image.size());
    assert(!mini.found());
  }
  puts("PASS OTA board marker: found across every chunk split and after a partial match; a longer or cut marker is not a match");
}
