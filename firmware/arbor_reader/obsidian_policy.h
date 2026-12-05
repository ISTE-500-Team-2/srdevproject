#pragma once

// OBSIDIAN power and peripheral policy: pure logic, no Arduino, host-tested in
// tools/test_obsidian.cpp. The rules come from Appendix B of the v0.5.5
// design report. The drivers that apply them live in obsidian_hw.h.

#include <stddef.h>
#include <stdint.h>

#include "obsidian_pins.h"
#include "status_leds.h"

namespace arbor {
namespace obsidian {

// ---- LED bar (Appendix B rule 7) -------------------------------------------

constexpr uint8_t kBarLeds = 10;  // index 0 = D10 (right end) ... 9 = D19
constexpr uint8_t kBarChannels = kBarLeds * 3;

struct Rgb {
  uint8_t r, g, b;
};

struct BarFrame {
  Rgb px[kBarLeds];
};

// Lit-channel caps. Any non-zero channel counts as lit because the LEDs'
// internal PWM draws full current in pulses whatever the value.
constexpr uint8_t kCapUsbLimited = 0;
constexpr uint8_t kCapFieldOn = 20;
constexpr uint8_t kCapBuzzerOn = 27;
constexpr uint8_t kCapNormal = kBarChannels;

// The field cap wins if both loads run, though rule 2 forbids that anyway.
constexpr uint8_t litChannelCap(bool usbLimited, bool fieldOn, bool buzzerOn) {
  if (usbLimited) return kCapUsbLimited;
  if (fieldOn) return kCapFieldOn;
  if (buzzerOn) return kCapBuzzerOn;
  return kCapNormal;
}

constexpr uint8_t litChannels(const BarFrame &frame) {
  uint8_t lit = 0;
  for (uint8_t i = 0; i < kBarLeds; ++i) {
    lit += (frame.px[i].r != 0) + (frame.px[i].g != 0) + (frame.px[i].b != 0);
  }
  return lit;
}

// Keeps the first `cap` lit channels in chain order (px0 R, G, B, px1 ...)
// and zeroes the rest, so lit channels never exceed the cap.
constexpr uint8_t enforceCap(BarFrame &frame, uint8_t cap) {
  uint8_t lit = 0;
  for (uint8_t i = 0; i < kBarLeds; ++i) {
    uint8_t *channels[3] = {&frame.px[i].r, &frame.px[i].g, &frame.px[i].b};
    for (uint8_t *channel : channels) {
      if (*channel == 0) continue;
      if (lit < cap) {
        ++lit;
      } else {
        *channel = 0;
      }
    }
  }
  return lit;
}

// Status display: the three classic LEDs become three zones so the identify
// chase still moves along the bar. Green sits at the right end (D10).
constexpr uint8_t kLevel = 64;       // A quarter of full scale: bright enough, cool.
constexpr uint8_t kAmberGreen = 24;  // Green added to red for a yellow/amber zone.
constexpr uint8_t kGreenZoneFirst = 0, kGreenZoneLast = 2;
constexpr uint8_t kYellowZoneFirst = 4, kYellowZoneLast = 5;
constexpr uint8_t kRedZoneFirst = 7, kRedZoneLast = 9;  // px 3 and 6 stay dark.

constexpr BarFrame renderStatus(const LedOutput &out) {
  BarFrame frame{};
  for (uint8_t i = 0; i < kBarLeds; ++i) {
    if (out.green && i >= kGreenZoneFirst && i <= kGreenZoneLast) {
      frame.px[i] = {0, kLevel, 0};
    } else if (out.yellow && i >= kYellowZoneFirst && i <= kYellowZoneLast) {
      frame.px[i] = {kLevel, kAmberGreen, 0};
    } else if (out.red && i >= kRedZoneFirst && i <= kRedZoneLast) {
      frame.px[i] = {kLevel, 0, 0};
    }
  }
  return frame;
}

// The brightest status frame (all three zones) fits the tightest non-zero
// cap, so the field-on clip never changes what a status frame shows.
static_assert(litChannels(renderStatus({true, true, true})) == 10, "status zones");
static_assert(litChannels(renderStatus({true, true, true})) <= kCapFieldOn,
              "every status frame must fit the field-on cap");

// Bench step 8: lights exactly `channels` channels (max 30) in chain order,
// R, G, B of px0, then px1, so the caps can be checked with a meter.
constexpr BarFrame testPattern(uint8_t channels) {
  BarFrame frame{};
  if (channels > kBarChannels) channels = kBarChannels;
  for (uint8_t c = 0; c < channels; ++c) {
    Rgb &px = frame.px[c / 3];
    if (c % 3 == 0) px.r = kLevel;
    if (c % 3 == 1) px.g = kLevel;
    if (c % 3 == 2) px.b = kLevel;
  }
  return frame;
}

// ---- Buzzer (Appendix B rules 2, 3 and 4) ----------------------------------

struct BeepPattern {
  uint8_t tones;
  uint16_t onMs;
  uint16_t offMs;
};

constexpr BeepPattern kApprovedBeep{1, 150, 0};
constexpr BeepPattern kDeniedBeep{2, 80, 80};
constexpr BeepPattern kTestBeep{1, 200, 0};

// 4 kHz is the rated frequency (about 10 dB louder than 2 kHz). LEDC drives
// the pin inverted, so duty is the high share of LEDC's output and the pin
// is low for at most kBuzzerDuty / 256 of each period.
constexpr uint32_t kBuzzerHz = 4000;
constexpr uint8_t kBuzzerResolutionBits = 8;
constexpr uint32_t kBuzzerDuty = 128;
static_assert(kBuzzerDuty * 2 <= (1u << kBuzzerResolutionBits),
              "GPIO8 may be low for at most 50% of each period");

// Never beep with the NFC field on, never in the USB_LIMITED profile, and
// start the next poll no sooner than 2 ms after the buzzer stops. Times are
// microseconds; differences are wraparound safe.
class BuzzerGate {
 public:
  static constexpr uint32_t kGapUs = 2000;

  bool startBeep(uint32_t nowUs, bool fieldOn, bool usbLimited) {
    if (fieldOn || usbLimited || buzzing_) return false;
    (void)nowUs;  // Kept so callers pass the clock at every gate decision.
    buzzing_ = true;
    return true;
  }

  void stopBeep(uint32_t nowUs) {
    if (!buzzing_) return;
    buzzing_ = false;
    stoppedAt_ = nowUs;
    gapPending_ = true;
  }

  // The gap is latched closed once seen to have passed, so a uint32 wrap
  // (71.6 min) later cannot reopen it. If nobody asks for that long, the
  // worst case is one extra 2 ms wait, which is the safe direction.
  bool fieldAllowed(uint32_t nowUs) const {
    if (buzzing_) return false;
    if (!gapPending_) return true;
    if (nowUs - stoppedAt_ < kGapUs) return false;
    gapPending_ = false;
    return true;
  }

  bool buzzing() const { return buzzing_; }

 private:
  bool buzzing_ = false;
  mutable bool gapPending_ = false;
  uint32_t stoppedAt_ = 0;
};

// ---- VSYS monitor (Appendix B rule 6) --------------------------------------

// 220k over 100k: VSYS = pin x 3.2. 4.4 V maps to 1.375 V at the pin.
constexpr uint32_t vsysMillivolts(uint32_t pinMillivolts) {
  return pinMillivolts * 32 / 10;
}

constexpr uint32_t kVsysNormalMv = 4200;   // At or above: normal.
constexpr uint32_t kVsysWarningMv = 3900;  // Below: the power budget is broken.

// NoReading is only for a failed ADC read (the core returns 0 mV); the board
// cannot run with VSYS at 0, so a real 0 is never confused with it.
enum class VsysState : uint8_t { Normal, Warning, Fault, NoReading };

constexpr VsysState classifyVsys(uint32_t vsysMv) {
  if (vsysMv >= kVsysNormalMv) return VsysState::Normal;
  if (vsysMv >= kVsysWarningMv) return VsysState::Warning;
  return VsysState::Fault;
}

constexpr VsysState classifyVsysPin(uint32_t pinMillivolts) {
  return pinMillivolts == 0 ? VsysState::NoReading
                            : classifyVsys(vsysMillivolts(pinMillivolts));
}

inline const char *vsysStateName(VsysState state) {
  switch (state) {
    case VsysState::Normal: return "normal";
    case VsysState::Warning: return "warning";
    case VsysState::Fault: return "fault";
    default: return "no_reading";
  }
}

// ---- USB_LIMITED (Appendix B rule 4) ---------------------------------------

// GPIO6 HIGH means a default-current or unattached source. Entering the
// limited profile is quick (two samples) because staying in the full profile
// on a weak source can brown out the board. Leaving it needs a full second of
// LOW, and the sketch restarts then rather than re-enabling loads in place.
class UsbLimitedMonitor {
 public:
  static constexpr uint8_t kEnterSamples = 2;
  static constexpr uint32_t kExitHoldMs = 1000;

  enum class Event : uint8_t { None, Entered, ExitConfirmed };

  // Limited when most boot samples read HIGH. No samples at all counts as
  // limited: without a reading the safe profile is the only safe choice.
  bool boot(const bool *samples, size_t count) {
    size_t high = 0;
    for (size_t i = 0; i < count; ++i) high += samples[i] ? 1 : 0;
    limited_ = count == 0 || high * 2 > count;
    highRun_ = 0;
    lowHolding_ = false;
    exitReported_ = false;
    return limited_;
  }

  Event update(bool pinHigh, uint32_t nowMs) {
    if (!limited_) {
      if (!pinHigh) {
        highRun_ = 0;
        return Event::None;
      }
      if (++highRun_ < kEnterSamples) return Event::None;
      limited_ = true;
      highRun_ = 0;
      lowHolding_ = false;
      exitReported_ = false;
      return Event::Entered;
    }
    if (pinHigh) {
      lowHolding_ = false;  // Any HIGH restarts the exit hold.
      return Event::None;
    }
    if (!lowHolding_) {
      lowHolding_ = true;
      lowSince_ = nowMs;
      return Event::None;
    }
    if (exitReported_ || nowMs - lowSince_ < kExitHoldMs) return Event::None;
    exitReported_ = true;  // Once: the sketch restarts on it.
    return Event::ExitConfirmed;
  }

  bool limited() const { return limited_; }

 private:
  bool limited_ = true;  // Until boot() runs, assume the safe profile.
  uint8_t highRun_ = 0;
  bool lowHolding_ = false;
  bool exitReported_ = false;
  uint32_t lowSince_ = 0;
};

}  // namespace obsidian
}  // namespace arbor
