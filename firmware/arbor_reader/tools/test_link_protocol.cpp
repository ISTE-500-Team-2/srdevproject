// link_protocol.h: signing inputs, UID sealing, host/origin checks, hostname
// rules and the maintenance window. Vectors match the controller's Python.
#include <cassert>
#include <cstdio>
#include "Arduino.h"
#include <mbedtls/md.h>
#include "../link_protocol.h"

static String hmacHex(const uint8_t key[32], const String &input) {
  uint8_t digest[32];
  assert(mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, 32,
                         reinterpret_cast<const uint8_t *>(input.data()), input.size(), digest) == 0);
  return arbor::toHex(digest, 32);
}

int main() {
  // HMAC stand-in against RFC 4231 test case 2.
  {
    const char *key = "Jefe";
    const char *data = "what do ya want for nothing?";
    uint8_t digest[32];
    mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), reinterpret_cast<const uint8_t *>(key), 4,
                    reinterpret_cast<const uint8_t *>(data), strlen(data), digest);
    assert(arbor::toHex(digest, 32) == "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
  }

  uint8_t key[32];
  for (int i = 0; i < 32; ++i) key[i] = static_cast<uint8_t>(i);
  const String body = R"({"type":"controller_status","session":"0123abcd","ready":true,"counter":1})";
  // Vectors computed with Python's hmac module (see controller tests).
  assert(hmacHex(key, arbor::v2RequestInput("POST", "/api/controller/command", body)) ==
         "efa09101cfcacbf7718d6f78e5eeecd540cf5d07fb49cc6e75c8311dbbd721cf");
  assert(hmacHex(key, body) == "7b2a472aa7b68382554ce43035c021cfad7e4cac7db65143094bfcf8add32c24");
  assert(hmacHex(key, arbor::v2ResponseInput("/api/controller/state", R"({"type":"reader_state"})")) ==
         "260d7525c77b55a285de9899557e8f90371ae9da61e2d07f0db99cad1534bfbf");
  // Direction, method and path are all bound: none of these collide.
  assert(arbor::v2RequestInput("POST", "/a", "x") != arbor::v2ResponseInput("/a", "x"));
  assert(arbor::v2RequestInput("POST", "/a", "x") != arbor::v2RequestInput("GET", "/a", "x"));
  assert(arbor::v2RequestInput("POST", "/a", "x") != arbor::v2RequestInput("POST", "/b", "x"));

  // UID sealing.
  uint8_t keystream[32];
  const String sealInput = arbor::uidSealInput("0123abcd", 9);
  assert(sealInput == "arbor/2 uid\n0123abcd\n9");
  mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, 32,
                  reinterpret_cast<const uint8_t *>(sealInput.data()), sealInput.size(), keystream);
  String sealed;
  assert(arbor::sealUid("04:53:D2:95:22:02:89", keystream, sealed));
  assert(sealed == "f1668bda267627b67d9a383e96510e29474b7b84");
  assert(arbor::sealUid("", keystream, sealed) && sealed.empty());
  assert(!arbor::sealUid(String(33, 'A'), keystream, sealed));
  assert(arbor::uidSealInput("0123abcd", 4294967295u) == "arbor/2 uid\n0123abcd\n4294967295");

  // Hex helpers.
  uint8_t bytes[2];
  assert(arbor::fromHex("aB0f", bytes, 2) && bytes[0] == 0xab && bytes[1] == 0x0f);
  assert(!arbor::fromHex("abc", bytes, 2) && !arbor::fromHex("zz00", bytes, 2));

  // Hostnames and domains.
  assert(arbor::validHostname("nfc-reader") && arbor::validHostname("nfc-reader-mini2"));
  assert(!arbor::validHostname("") && !arbor::validHostname("-x") && !arbor::validHostname("x-"));
  assert(!arbor::validHostname("NFC") && !arbor::validHostname("a.b") && !arbor::validHostname(String(33, 'a')));
  assert(arbor::validDomain("device.rit.edu") && arbor::validDomain("lan"));
  assert(!arbor::validDomain("") && !arbor::validDomain(".rit.edu") && !arbor::validDomain("rit..edu") &&
         !arbor::validDomain("rit.edu.") && !arbor::validDomain("RIT.edu"));

  // Host header: only this reader's own names.
  const String host = "nfc-reader", ip = "129.21.41.118", domain = "device.rit.edu";
  assert(arbor::hostAllowed("129.21.41.118", host, ip, domain));
  assert(arbor::hostAllowed("129.21.41.118:80", host, ip, domain));
  assert(arbor::hostAllowed("nfc-reader", host, ip, domain));
  assert(arbor::hostAllowed("NFC-Reader.local", host, ip, domain));
  assert(arbor::hostAllowed("nfc-reader.device.rit.edu", host, ip, domain));
  assert(arbor::hostAllowed("nfc-reader.device.rit.edu.", host, ip, domain));
  assert(arbor::hostAllowed("", host, ip, domain));  // HTTP/1.0 tools.
  assert(!arbor::hostAllowed("nfc-reader.attacker.example", host, ip, domain));
  assert(!arbor::hostAllowed("attacker.example", host, ip, domain));
  assert(!arbor::hostAllowed("nfc-reader.device.rit.edu.attacker.example", host, ip, domain));
  assert(!arbor::hostAllowed("129.21.41.119", host, ip, domain));
  assert(!arbor::hostAllowed("nfc-reader:80x", host, ip, domain));
  assert(!arbor::hostAllowed(":80", host, ip, domain));
  assert(!arbor::hostAllowed("0.0.0.0", host, "0.0.0.0", domain));  // Not connected yet.
  assert(!arbor::hostAllowed("129.21.41.118", host, "", domain));
  assert(arbor::hostAllowed("nfc-reader.", host, ip, "") && !arbor::hostAllowed("nfc-reader.lan", host, ip, ""));

  // Origin: absent or same-origin only.
  assert(arbor::originAllowed("", "nfc-reader.local"));
  assert(arbor::originAllowed("http://NFC-reader.local", "nfc-reader.local"));
  assert(!arbor::originAllowed("http://attacker.example", "nfc-reader.local"));
  assert(!arbor::originAllowed("https://nfc-reader.local", "nfc-reader.local"));
  assert(!arbor::originAllowed("null", "nfc-reader.local"));

  // Maintenance window: bounded, closable, wrap-safe.
  arbor::MaintenanceWindow window;
  assert(!window.active(0) && window.remainingMs(0) == 0);
  assert(!window.open(31, 1000) && !window.active(1000));
  assert(window.open(10, 1000) && window.active(1000) && window.remainingMs(1000) == 600000);
  assert(window.active(600999) && !window.active(601000));
  assert(window.open(5, 2000) && window.open(0, 3000) && !window.active(3000));
  assert(window.open(1, 0xFFFFFF00u) && window.active(0x10u) && !window.active(0xFFFFFF00u + 60000));

  puts("PASS link protocol: v1/v2 signing vectors, sealed UID, host/origin checks, hostnames, maintenance window");
}
