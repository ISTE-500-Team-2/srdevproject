// OBSIDIAN policy: LED bar caps, status zones, buzzer gate, VSYS and
// USB_LIMITED rules from Appendix B of the v0.5.5 design report.
#include <cassert>
#include <cstdio>
#include <cstring>
#include "../obsidian_policy.h"

using arbor::LedOutput;
using arbor::StatusLeds;
using namespace arbor::obsidian;

static bool sameFrame(const BarFrame &a, const BarFrame &b) {
  return memcmp(&a, &b, sizeof(BarFrame)) == 0;
}

static bool dark(const Rgb &px) { return px.r == 0 && px.g == 0 && px.b == 0; }

// Chain-order channel c (0..29) of a frame: px c/3, R/G/B by c%3.
static uint8_t channel(const BarFrame &frame, uint8_t c) {
  const Rgb &px = frame.px[c / 3];
  return c % 3 == 0 ? px.r : c % 3 == 1 ? px.g : px.b;
}

static void capTests() {
  for (int mask = 0; mask < 8; ++mask) {
    const bool limited = mask & 1, field = mask & 2, buzzer = mask & 4;
    const uint8_t expected = limited ? 0 : field ? 20 : buzzer ? 27 : 30;
    assert(litChannelCap(limited, field, buzzer) == expected);
  }
  assert(litChannelCap(false, true, true) == 20);  // Field wins over buzzer.
  assert(litChannelCap(true, true, true) == 0);
  puts("PASS caps: limited 0, field 20 (wins over buzzer), buzzer 27, otherwise 30");
}

static void enforceCapTests() {
  // Any non-zero value counts as lit, including 1.
  BarFrame frame{};
  frame.px[0] = {1, 0, 0};
  frame.px[9] = {0, 0, 255};
  assert(litChannels(frame) == 2);

  // A full-white frame clipped to every cap: exact count, first channels kept
  // in chain order, everything after zeroed, values untouched.
  for (int cap = 0; cap <= 31; ++cap) {
    BarFrame full{};
    for (auto &px : full.px) px = {7, 8, 9};
    const uint8_t lit = enforceCap(full, static_cast<uint8_t>(cap));
    const int expected = cap > 30 ? 30 : cap;
    assert(lit == expected && litChannels(full) == expected);
    for (uint8_t c = 0; c < kBarChannels; ++c) {
      const uint8_t want = c < expected ? static_cast<uint8_t>(7 + c % 3) : 0;
      assert(channel(full, c) == want);
    }
    // Idempotent: a second pass changes nothing.
    BarFrame again = full;
    assert(enforceCap(again, static_cast<uint8_t>(cap)) == expected);
    assert(sameFrame(again, full));
  }

  // Sparse frames: dark channels are skipped, never counted; clipping never
  // lights anything and never increases the count.
  uint32_t seed = 12345;
  for (int round = 0; round < 2000; ++round) {
    BarFrame sparse{};
    for (auto &px : sparse.px) {
      seed = seed * 1103515245u + 12345u;
      px = {static_cast<uint8_t>((seed >> 8) % 3 == 0 ? (seed >> 16) & 0xff : 0),
            static_cast<uint8_t>((seed >> 10) % 2 == 0 ? (seed >> 18) & 0xff : 0),
            static_cast<uint8_t>((seed >> 12) % 4 == 0 ? (seed >> 20) & 0xff : 0)};
    }
    const BarFrame before = sparse;
    const uint8_t litBefore = litChannels(before);
    const uint8_t cap = static_cast<uint8_t>(round % 31);
    const uint8_t lit = enforceCap(sparse, cap);
    assert(lit == (litBefore < cap ? litBefore : cap) && lit == litChannels(sparse));
    assert(lit <= litBefore);
    uint8_t kept = 0;
    for (uint8_t c = 0; c < kBarChannels; ++c) {
      const uint8_t was = channel(before, c), now = channel(sparse, c);
      if (was == 0) {
        assert(now == 0);  // Never lights a dark channel.
      } else if (kept < cap) {
        assert(now == was);  // Earlier lit channels survive unchanged.
        ++kept;
      } else {
        assert(now == 0);  // Later ones are dropped.
      }
    }
    BarFrame again = sparse;
    assert(enforceCap(again, cap) == lit && sameFrame(again, sparse));
  }
  puts("PASS enforceCap: non-zero is lit, exact count, chain order, never increases, idempotent");
}

static void checkStatusFrame(const LedOutput &out) {
  const BarFrame frame = renderStatus(out);
  assert(litChannels(frame) <= kCapFieldOn);
  assert(dark(frame.px[3]) && dark(frame.px[6]));
  for (uint8_t i = 0; i < kBarLeds; ++i) {
    const Rgb &px = frame.px[i];
    if (i <= 2) {
      assert(out.green ? (px.r == 0 && px.g == kLevel && px.b == 0) : dark(px));
    } else if (i == 4 || i == 5) {
      assert(out.yellow ? (px.r == kLevel && px.g == kAmberGreen && px.b == 0) : dark(px));
    } else if (i >= 7) {
      assert(out.red ? (px.r == kLevel && px.g == 0 && px.b == 0) : dark(px));
    }
  }
  // A status frame is never clipped by the field-on cap.
  BarFrame clipped = frame;
  enforceCap(clipped, kCapFieldOn);
  assert(sameFrame(clipped, frame));
}

static void statusTests() {
  // Every combination of the three classic LEDs.
  for (int mask = 0; mask < 8; ++mask) {
    checkStatusFrame({(mask & 1) != 0, (mask & 2) != 0, (mask & 4) != 0});
  }
  assert(litChannels(renderStatus({false, false, false})) == 0);
  assert(litChannels(renderStatus({true, false, false})) == 3);
  assert(litChannels(renderStatus({false, true, false})) == 4);
  assert(litChannels(renderStatus({false, false, true})) == 3);
  assert(litChannels(renderStatus({true, true, true})) == 10);

  // Every access state through a real StatusLeds: locked, checking blink,
  // approved, denied flash, issue blink and the fault blink.
  StatusLeds leds;
  for (uint32_t t = 0; t < 1000; t += 10) checkStatusFrame(leds.tick(t, false));
  assert(renderStatus(leds.tick(1000, false)).px[9].r == kLevel);  // Locked: red zone.
  leds.beginScan(1, 2000);
  for (uint32_t t = 2000; t < 3000; t += 10) checkStatusFrame(leds.tick(t, false));
  assert(leds.decide(1, true, 3000));
  const BarFrame green = renderStatus(leds.tick(3100, false));
  assert(green.px[0].g == kLevel && dark(green.px[9]));  // Approved: green at D10.
  for (uint32_t t = 3000; t < 5100; t += 10) checkStatusFrame(leds.tick(t, false));
  leds.beginScan(2, 6000);
  assert(leds.decide(2, false, 6100));
  for (uint32_t t = 6100; t < 8200; t += 10) checkStatusFrame(leds.tick(t, false));
  leds.beginScan(3, 9000);
  for (uint32_t t = 9000; t < 16000; t += 10) checkStatusFrame(leds.tick(t, false));
  assert(leds.state() == arbor::AccessState::Issue);
  const BarFrame issue = renderStatus(leds.tick(16000, false));
  assert(issue.px[4].r == kLevel && issue.px[4].g == kAmberGreen);  // Yellow zone.
  for (uint32_t t = 17000; t < 19000; t += 10) checkStatusFrame(leds.tick(t, true));

  // A full identify cycle: the lit zone moves red (left) -> yellow -> green
  // (right), then all three flash; every frame stays within the field cap.
  StatusLeds identify;
  identify.identify(100000);
  int moves = 0;
  int lastZone = -1;
  for (uint32_t t = 100000; t < 100000 + StatusLeds::kIdentifyDurationMs; ++t) {
    const LedOutput out = identify.tick(t, false);
    checkStatusFrame(out);
    const BarFrame frame = renderStatus(out);
    const uint32_t phase = (t - 100000) % StatusLeds::kIdentifyCycleMs;
    if (phase < 450) {
      const int zone = !dark(frame.px[8]) ? 2 : !dark(frame.px[4]) ? 1 : 0;
      assert(litChannels(frame) == (zone == 1 ? 4 : 3));
      assert(zone == static_cast<int>(phase / 150) * -1 + 2);
      if (zone != lastZone) ++moves;
      lastZone = zone;
    } else if (phase >= 600 && phase < 800) {
      assert(litChannels(frame) == 10);
    } else {
      assert(litChannels(frame) == 0);
    }
  }
  assert(moves == 30);  // Three zone steps in each of the ten cycles.
  assert(!identify.identifying(100000 + StatusLeds::kIdentifyDurationMs));
  puts("PASS status bar: three zones with dark px 3 and 6; every state and a full identify run stay within 20 lit");
}

static void testPatternTests() {
  for (int channels = 0; channels <= 40; ++channels) {
    const BarFrame frame = testPattern(static_cast<uint8_t>(channels));
    const int expected = channels > 30 ? 30 : channels;
    assert(litChannels(frame) == expected);
    for (uint8_t c = 0; c < kBarChannels; ++c) assert((channel(frame, c) != 0) == (c < expected));
    const uint8_t caps[] = {kCapUsbLimited, kCapFieldOn, kCapBuzzerOn, kCapNormal};
    for (const uint8_t cap : caps) {
      BarFrame clipped = frame;
      const uint8_t lit = enforceCap(clipped, cap);
      assert(lit == (expected < cap ? expected : cap) && litChannels(clipped) == lit);
      assert(sameFrame(clipped, testPattern(lit)));  // Clipping keeps the prefix.
    }
  }
  assert(testPattern(1).px[0].r == kLevel && testPattern(2).px[0].g == kLevel);
  assert(testPattern(3).px[0].b == kLevel && testPattern(4).px[1].r == kLevel);
  puts("PASS test pattern: 0..30 channels in R,G,B chain order, clipped exactly to each cap");
}

static void buzzerTests() {
  static_assert(kBuzzerDuty * 2 <= (1u << kBuzzerResolutionBits), "duty");
  // Inverted output: the pin is low for duty/256 of each period, at most half.
  assert(kBuzzerDuty * 100 / (1u << kBuzzerResolutionBits) <= 50);
  assert(kBuzzerHz >= 2000 && kBuzzerHz <= 5000);
  assert(kApprovedBeep.tones == 1 && kApprovedBeep.onMs == 150 && kApprovedBeep.offMs == 0);
  assert(kDeniedBeep.tones == 2 && kDeniedBeep.onMs == 80 && kDeniedBeep.offMs == 80);
  assert(kTestBeep.tones == 1 && kTestBeep.onMs == 200 && kTestBeep.offMs == 0);

  BuzzerGate gate;
  assert(gate.fieldAllowed(0) && !gate.buzzing());
  // Never with the field on, never when USB-limited.
  assert(!gate.startBeep(10, true, false) && !gate.buzzing() && gate.fieldAllowed(10));
  assert(!gate.startBeep(10, false, true) && !gate.buzzing() && gate.fieldAllowed(10));
  assert(!gate.startBeep(10, true, true) && !gate.buzzing());
  // A beep blocks the field while it runs and for 2 ms after it stops.
  assert(gate.startBeep(1000, false, false) && gate.buzzing());
  assert(!gate.startBeep(1001, false, false));  // Already buzzing.
  assert(!gate.fieldAllowed(1000) && !gate.fieldAllowed(151000));
  gate.stopBeep(151000);
  assert(!gate.buzzing());
  assert(!gate.fieldAllowed(151000));
  assert(!gate.fieldAllowed(151000 + 1999));
  assert(gate.fieldAllowed(151000 + 2000));
  assert(gate.fieldAllowed(151000 + 2001));
  gate.stopBeep(160000);  // Stop while idle does not restart the gap.
  assert(gate.fieldAllowed(160000));

  // Across the uint32 microsecond wrap.
  BuzzerGate wrap;
  assert(wrap.startBeep(0xFFFFF000u, false, false));
  wrap.stopBeep(0xFFFFFC00u);  // 1024 us before the wrap.
  assert(!wrap.fieldAllowed(0xFFFFFFFFu));
  assert(!wrap.fieldAllowed(975));   // 1999 us after the stop.
  assert(wrap.fieldAllowed(976));    // 2000 us after the stop.
  // Once the gap has passed, a later wrap does not close it again.
  assert(wrap.fieldAllowed(0xFFFFFC00u + 10));
  puts("PASS buzzer gate: refused with field on or USB-limited; field blocked during a beep and 2 ms after; wrap-safe; duty <= 50% low");
}

static void vsysTests() {
  assert(vsysMillivolts(0) == 0);
  assert(vsysMillivolts(1000) == 3200);
  assert(vsysMillivolts(1375) == 4400);   // 4.4 V maps to 1.375 V at the pin.
  assert(vsysMillivolts(1313) == 4201);   // Truncates: 4201.6.
  assert(vsysMillivolts(2500) == 8000);   // Top of the 12 dB range.
  assert(classifyVsys(3899) == VsysState::Fault);
  assert(classifyVsys(3900) == VsysState::Warning);
  assert(classifyVsys(4199) == VsysState::Warning);
  assert(classifyVsys(4200) == VsysState::Normal);
  assert(classifyVsys(0) == VsysState::Fault);
  assert(classifyVsysPin(1219) == VsysState::Warning);  // 3900 mV.
  assert(classifyVsysPin(1218) == VsysState::Fault);    // 3897 mV.
  assert(classifyVsysPin(1312) == VsysState::Warning);  // 4198 mV.
  assert(classifyVsysPin(1313) == VsysState::Normal);   // 4201 mV.
  assert(classifyVsysPin(0) == VsysState::NoReading);
  assert(strcmp(vsysStateName(VsysState::Normal), "normal") == 0);
  assert(strcmp(vsysStateName(VsysState::Warning), "warning") == 0);
  assert(strcmp(vsysStateName(VsysState::Fault), "fault") == 0);
  assert(strcmp(vsysStateName(VsysState::NoReading), "no_reading") == 0);
  puts("PASS VSYS: pin x 3.2; 3899 fault, 3900-4199 warning, 4200 normal; 0 mV pin is no reading");
}

static void usbLimitedTests() {
  UsbLimitedMonitor monitor;
  assert(monitor.limited());  // Safe profile before boot().
  const bool mostlyHigh[] = {true, false, true, true, false};
  const bool mostlyLow[] = {false, true, false, false, true};
  const bool tie[] = {true, false, true, false};
  assert(monitor.boot(mostlyHigh, 5) && monitor.limited());
  assert(!monitor.boot(tie, 4) && !monitor.limited());  // A tie is not a majority.
  assert(monitor.boot(nullptr, 0));                     // No samples: safe profile.
  assert(!monitor.boot(mostlyLow, 5) && !monitor.limited());

  using Event = UsbLimitedMonitor::Event;
  // A single HIGH glitch is ignored; two in a row enter the limited profile.
  assert(monitor.update(true, 0) == Event::None && !monitor.limited());
  assert(monitor.update(false, 10) == Event::None && !monitor.limited());
  assert(monitor.update(true, 20) == Event::None && !monitor.limited());
  assert(monitor.update(true, 30) == Event::Entered && monitor.limited());
  assert(monitor.update(true, 40) == Event::None && monitor.limited());

  // Exit needs 1000 ms of continuous LOW; any HIGH restarts the hold.
  assert(monitor.update(false, 100) == Event::None);
  assert(monitor.update(false, 900) == Event::None);
  assert(monitor.update(true, 1050) == Event::None && monitor.limited());
  assert(monitor.update(false, 1100) == Event::None);
  assert(monitor.update(false, 2099) == Event::None && monitor.limited());
  assert(monitor.update(false, 2100) == Event::ExitConfirmed);
  // Reported once only; the sketch restarts on it and stays limited until then.
  assert(monitor.limited());
  assert(monitor.update(false, 2200) == Event::None);
  assert(monitor.update(false, 9000) == Event::None);

  // Booting limited, exit works the same way, across the millis() wrap.
  assert(monitor.boot(mostlyHigh, 5));
  assert(monitor.update(false, 0xFFFFFF00u) == Event::None);
  assert(monitor.update(false, 0x000002E7u) == Event::None);  // 999 ms.
  assert(monitor.update(false, 0x000002E8u) == Event::ExitConfirmed);
  puts("PASS USB_LIMITED: boot majority, entry after 2 highs, one glitch ignored, exit after 1000 ms of LOW, reported once");
}

int main() {
  capTests();
  enforceCapTests();
  statusTests();
  testPatternTests();
  buzzerTests();
  vsysTests();
  usbLimitedTests();
}
