#pragma once
// Host stand-in for mbedtls_md_hmac (HMAC-SHA256 only), built on the
// portable SHA-256 in sha256.h.
#include "sha256.h"

typedef enum { MBEDTLS_MD_SHA256 = 9 } mbedtls_md_type_t;
struct mbedtls_md_info_t { int type; };

inline const mbedtls_md_info_t *mbedtls_md_info_from_type(mbedtls_md_type_t type) {
  static const mbedtls_md_info_t sha256 = {MBEDTLS_MD_SHA256};
  return type == MBEDTLS_MD_SHA256 ? &sha256 : nullptr;
}

inline int mbedtls_md_hmac(const mbedtls_md_info_t *info, const uint8_t *key, size_t keyLength,
                           const uint8_t *input, size_t length, uint8_t *output) {
  if (info == nullptr) return -1;
  uint8_t block[64] = {};
  mbedtls_sha256_context c;
  if (keyLength > 64) {
    mbedtls_sha256_starts(&c, 0); mbedtls_sha256_update(&c, key, keyLength);
    mbedtls_sha256_finish(&c, block);
  } else {
    memcpy(block, key, keyLength);
  }
  uint8_t pad[64];
  for (int i = 0; i < 64; ++i) pad[i] = block[i] ^ 0x36;
  uint8_t inner[32];
  mbedtls_sha256_starts(&c, 0); mbedtls_sha256_update(&c, pad, 64);
  mbedtls_sha256_update(&c, input, length); mbedtls_sha256_finish(&c, inner);
  for (int i = 0; i < 64; ++i) pad[i] = block[i] ^ 0x5c;
  mbedtls_sha256_starts(&c, 0); mbedtls_sha256_update(&c, pad, 64);
  mbedtls_sha256_update(&c, inner, 32); mbedtls_sha256_finish(&c, output);
  return 0;
}
