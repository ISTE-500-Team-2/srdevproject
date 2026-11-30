#pragma once

// Signed over-the-air update, independent of the ESP-IDF OTA calls so the
// host tests run this exact code against a fake flash sink.
//
// POST /api/controller/ota
//   X-Arbor-Signature-V2: HMAC(key, v2RequestInput("POST", path, manifest))
//   body: <manifest JSON> "\n" <application image>
//
// The manifest names this boot's session, a fresh counter, the board, the
// image size and its SHA-256. The image streams into the inactive OTA slot;
// it is activated only if every byte arrived, the digest matches and ESP-IDF
// validates it. After the restart the new image must prove itself (see
// OtaHealth) or the bootloader returns to the previous one.

#include <Arduino.h>
#include <ArduinoJson.h>
#include <mbedtls/sha256.h>
#include <stdint.h>
#include <string.h>

#include "link_protocol.h"

namespace arbor {

constexpr size_t kOtaManifestMaxBytes = 384;
constexpr uint8_t kImageMagic = 0xE9;
constexpr size_t kImageHeaderBytes = 24;
constexpr size_t kImageChipIdOffset = 12;

struct OtaManifest {
  String session;
  uint32_t counter = 0;
  uint32_t size = 0;
  uint8_t sha256[32] = {};
  String board;
  String version;
};

inline bool parseOtaManifest(const String &text, OtaManifest &manifest, const char *&error) {
  error = "INVALID_MANIFEST";
  JsonDocument document;
  if (text.length() > kOtaManifestMaxBytes || deserializeJson(document, text) ||
      !document.is<JsonObject>()) {
    return false;
  }
  if (String(document["type"] | "") != "ota" || !document["session"].is<const char *>() ||
      !document["counter"].is<uint32_t>() || !document["size"].is<uint32_t>() ||
      !document["sha256"].is<const char *>() || !document["board"].is<const char *>() ||
      !document["version"].is<const char *>()) {
    return false;
  }
  manifest.session = document["session"].as<const char *>();
  manifest.counter = document["counter"].as<uint32_t>();
  manifest.size = document["size"].as<uint32_t>();
  manifest.board = document["board"].as<const char *>();
  manifest.version = document["version"].as<const char *>();
  if (manifest.version.isEmpty() || manifest.version.length() > 31 ||
      manifest.size < kImageHeaderBytes ||
      !fromHex(String(document["sha256"].as<const char *>()), manifest.sha256, 32)) {
    return false;
  }
  error = nullptr;
  return true;
}

class Sha256 {
 public:
  Sha256() { mbedtls_sha256_init(&context_); }
  ~Sha256() { mbedtls_sha256_free(&context_); }
  Sha256(const Sha256 &) = delete;
  Sha256 &operator=(const Sha256 &) = delete;
  bool start() { return mbedtls_sha256_starts(&context_, 0) == 0; }
  bool update(const uint8_t *data, size_t length) {
    return mbedtls_sha256_update(&context_, data, length) == 0;
  }
  bool finish(uint8_t digest[32]) { return mbedtls_sha256_finish(&context_, digest) == 0; }

 private:
  mbedtls_sha256_context context_;
};

// Sink: bool begin(uint32_t size); bool write(const uint8_t *, size_t);
//       bool end(); void abort();
template <class Sink>
class OtaStream {
 public:
  OtaStream(Sink &sink, uint16_t chipId, uint32_t slotSize)
      : sink_(sink), chipId_(chipId), slotSize_(slotSize) {}
  OtaStream(const OtaStream &) = delete;
  OtaStream &operator=(const OtaStream &) = delete;
  ~OtaStream() {
    if (started_ && !finished_) sink_.abort();
  }

  const char *error() const { return error_; }
  uint32_t received() const { return received_; }

  bool begin(uint32_t size, const uint8_t expected[32]) {
    if (size < kImageHeaderBytes || size > slotSize_) return fail("IMAGE_TOO_LARGE");
    size_ = size;
    memcpy(expected_, expected, sizeof(expected_));
    if (!hash_.start()) return fail("HASH_FAILED");
    if (!sink_.begin(size)) return fail("OTA_BEGIN_FAILED");
    started_ = true;
    return true;
  }

  bool write(const uint8_t *data, size_t length) {
    if (!started_ || error_ != nullptr) return false;
    if (length > size_ - received_) return fail("IMAGE_TOO_LONG");
    if (!hash_.update(data, length)) return fail("HASH_FAILED");
    // Hold the header back until it can be checked, so an image for another
    // chip (or not an image at all) never reaches flash.
    size_t offset = 0;
    if (received_ < kImageHeaderBytes) {
      const size_t take = min(length, kImageHeaderBytes - static_cast<size_t>(received_));
      memcpy(header_ + received_, data, take);
      received_ += take;
      offset = take;
      if (received_ < kImageHeaderBytes) return true;
      if (header_[0] != kImageMagic) return fail("NOT_AN_IMAGE");
      const uint16_t chip = static_cast<uint16_t>(header_[kImageChipIdOffset] |
                                                  (header_[kImageChipIdOffset + 1] << 8));
      if (chip != chipId_) return fail("WRONG_CHIP");
      if (!sink_.write(header_, kImageHeaderBytes)) return fail("FLASH_WRITE_FAILED");
    }
    if (offset < length) {
      if (!sink_.write(data + offset, length - offset)) return fail("FLASH_WRITE_FAILED");
      received_ += length - offset;
    }
    return true;
  }

  // Verifies length and digest, then lets the sink validate and activate.
  bool finish() {
    if (!started_ || error_ != nullptr) return false;
    if (received_ != size_) return fail("IMAGE_INCOMPLETE");
    uint8_t digest[32];
    if (!hash_.finish(digest)) return fail("HASH_FAILED");
    uint8_t mismatch = 0;
    for (size_t index = 0; index < sizeof(digest); ++index) mismatch |= digest[index] ^ expected_[index];
    if (mismatch != 0) return fail("DIGEST_MISMATCH");
    finished_ = true;  // end() consumes the handle whether or not it succeeds.
    if (!sink_.end()) {
      error_ = "IMAGE_INVALID";
      return false;
    }
    return true;
  }

 private:
  bool fail(const char *error) {
    if (error_ == nullptr) error_ = error;
    if (started_ && !finished_) {
      finished_ = true;
      sink_.abort();
    }
    return false;
  }

  Sink &sink_;
  const uint16_t chipId_;
  const uint32_t slotSize_;
  Sha256 hash_;
  uint8_t expected_[32] = {};
  uint8_t header_[kImageHeaderBytes] = {};
  uint32_t size_ = 0;
  uint32_t received_ = 0;
  bool started_ = false;
  bool finished_ = false;
  const char *error_ = nullptr;
};

// Finds a fixed byte string (with its NUL) anywhere in a streamed image, across
// chunk boundaries. Mini and obsidian share the C3 chip id, so the obsidian
// OTA additionally requires its kImageBoardMarker in the image (KMP search,
// so a 2 MB image costs one pass and no buffering).
class ImageMarker {
 public:
  static constexpr size_t kMaxBytes = 48;

  explicit ImageMarker(const char *marker) {
    length_ = strlen(marker) + 1;  // The NUL too: "...:obsidian" must not match "...:obsidian2".
    if (length_ > kMaxBytes) length_ = 0;
    if (length_ == 0) return;
    memcpy(marker_, marker, length_);
    failure_[0] = 0;
    for (size_t index = 1, k = 0; index < length_; ++index) {
      while (k > 0 && marker_[index] != marker_[k]) k = failure_[k - 1];
      if (marker_[index] == marker_[k]) ++k;
      failure_[index] = static_cast<uint8_t>(k);
    }
  }

  void update(const uint8_t *data, size_t size) {
    for (size_t index = 0; index < size && !found_ && length_ > 0; ++index) {
      const uint8_t byte = data[index];
      while (matched_ > 0 && byte != marker_[matched_]) matched_ = failure_[matched_ - 1];
      if (byte == marker_[matched_]) ++matched_;
      if (matched_ == length_) found_ = true;
    }
  }

  bool found() const { return found_; }

 private:
  uint8_t marker_[kMaxBytes] = {};
  uint8_t failure_[kMaxBytes] = {};
  size_t length_ = 0;
  size_t matched_ = 0;
  bool found_ = false;
};

// Decides when an image booted from OTA has proven itself. It must, within
// kDeadlineMs of boot, accept a correctly signed controller message (Wi-Fi,
// HTTP and the link key all work) while its NFC task is still running. If it
// cannot, the reader rolls back. A crash or restart before then also rolls
// back, in the bootloader.
class OtaHealth {
 public:
  static constexpr uint32_t kDeadlineMs = 5UL * 60UL * 1000UL;

  explicit OtaHealth(bool pendingVerify) : pending_(pendingVerify) {}

  enum class Action { None, MarkValid, RollBack };

  Action tick(uint32_t now, bool controllerAccepted, bool nfcTaskAlive) {
    if (!pending_) return Action::None;
    if (controllerAccepted && nfcTaskAlive) {
      pending_ = false;
      return Action::MarkValid;
    }
    if (now >= kDeadlineMs) {
      pending_ = false;
      return Action::RollBack;
    }
    return Action::None;
  }

  bool pending() const { return pending_; }

 private:
  bool pending_;
};

}  // namespace arbor
