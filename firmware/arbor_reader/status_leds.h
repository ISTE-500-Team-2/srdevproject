#pragma once

#include <stdint.h>

namespace arbor {

enum class AccessState { Locked, Checking, Approved, Denied, Issue };

struct LedOutput {
  bool red;
  bool yellow;
  bool green;
};

class StatusLeds {
 public:
  static constexpr uint32_t kDecisionTimeoutMs = 5000;
  static constexpr uint32_t kResultDurationMs = 2000;
  // Identify: a chase then an all-on flash, repeated for this long.
  static constexpr uint32_t kIdentifyDurationMs = 10000;
  static constexpr uint32_t kIdentifyCycleMs = 1000;

  void beginScan(uint32_t scanId, uint32_t now) {
    identifying_ = false;  // A tap always shows its own feedback at once.
    scanId_ = scanId;
    enteredAt_ = now;
    state_ = AccessState::Checking;
  }

  bool decide(uint32_t scanId, bool approved, uint32_t now,
              uint32_t grantMs = kResultDurationMs) {
    if (state_ != AccessState::Checking || scanId != scanId_ ||
        now - enteredAt_ >= kDecisionTimeoutMs || (approved && grantMs == 0)) {
      return false;
    }
    state_ = approved ? AccessState::Approved : AccessState::Denied;
    enteredAt_ = now;
    resultDuration_ = approved && grantMs < kResultDurationMs ? grantMs : kResultDurationMs;
    return true;
  }

  // Shows the identify pattern for kIdentifyDurationMs. It only overlays the
  // idle and fault displays: it never changes the access state, a waiting tap
  // or a result being shown hides it, and a new tap cancels it.
  void identify(uint32_t now) {
    identifying_ = true;
    identifyAt_ = now;
  }

  bool identifying(uint32_t now) const {
    return identifying_ && now - identifyAt_ < kIdentifyDurationMs;
  }

  static LedOutput identifyPattern(uint32_t elapsed) {
    const uint32_t phase = elapsed % kIdentifyCycleMs;
    if (phase < 450) return {phase < 150, phase >= 150 && phase < 300, phase >= 300};
    const bool on = phase >= 600 && phase < 800;
    return {on, on, on};
  }

  LedOutput tick(uint32_t now, bool systemIssue) {
    const LedOutput access = accessOutput(now, systemIssue);
    if (identifying_ && now - identifyAt_ >= kIdentifyDurationMs) identifying_ = false;
    if (identifying_ && (state_ == AccessState::Locked || state_ == AccessState::Issue)) {
      return identifyPattern(now - identifyAt_);
    }
    return access;
  }

  AccessState state() const { return state_; }

  void clearIssue() {
    if (state_ == AccessState::Issue) state_ = AccessState::Locked;
  }

 private:
  LedOutput accessOutput(uint32_t now, bool systemIssue) {
    const uint32_t elapsed = now - enteredAt_;
    if (systemIssue) {
      // A hardware/service fault always revokes a result already granted or
      // shown. A tap still waiting for a decision survives until its own
      // decision timeout, so a short controller gap does not force a re-tap.
      // Any decision that arrives must still pass the healthy-controller,
      // signature and counter checks before decide() is called.
      if (state_ != AccessState::Checking || elapsed >= kDecisionTimeoutMs) {
        state_ = AccessState::Locked;
      }
      return {false, (now / 500) % 2 == 0, false};
    }
    if (state_ == AccessState::Checking && elapsed >= kDecisionTimeoutMs) {
      state_ = AccessState::Issue;
    } else if ((state_ == AccessState::Approved ||
                state_ == AccessState::Denied) &&
               elapsed >= resultDuration_) {
      state_ = AccessState::Locked;
    }
    switch (state_) {
      case AccessState::Checking:
        return {(elapsed / 500) % 2 == 0, false, false};
      case AccessState::Approved:
        return {false, false, true};
      case AccessState::Denied:
        return {elapsed >= 1200 || (elapsed / 200) % 2 == 0, false, false};
      case AccessState::Issue:
        return {false, (now / 500) % 2 == 0, false};
      default:
        return {true, false, false};
    }
  }

  AccessState state_ = AccessState::Locked;
  uint32_t scanId_ = 0;
  uint32_t enteredAt_ = 0;
  uint32_t resultDuration_ = kResultDurationMs;
  bool identifying_ = false;
  uint32_t identifyAt_ = 0;
};

}  // namespace arbor
