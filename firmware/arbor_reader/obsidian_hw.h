#pragma once

// OBSIDIAN v0.5.5 peripheral drivers: the WS2812B bar, the buzzer, the VSYS
// sense input, USB_LIMITED and the parked Qwiic pins. Device only; the rules
// they apply are in obsidian_policy.h and tested on the host.

#include <Arduino.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_rom_gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "soc/gpio_sig_map.h"

#include "obsidian_pins.h"
#include "obsidian_policy.h"

namespace arbor {
namespace obsidian {

namespace detail {

// Two tasks (the NFC loop and the web/status side) may drive the same
// peripheral; a null mutex (before begin) locks nothing.
class Lock {
 public:
  explicit Lock(SemaphoreHandle_t mutex) : mutex_(mutex) {
    if (mutex_) xSemaphoreTake(mutex_, portMAX_DELAY);
  }
  ~Lock() {
    if (mutex_) xSemaphoreGive(mutex_);
  }
  Lock(const Lock &) = delete;
  Lock &operator=(const Lock &) = delete;

 private:
  SemaphoreHandle_t mutex_;
};

// Created from setup() (begin/shutdown) before any second task exists.
inline bool ensureMutex(SemaphoreHandle_t &mutex) {
  if (!mutex) mutex = xSemaphoreCreateMutex();
  return mutex != nullptr;
}

}  // namespace detail

// ---- LED bar: 10 x WS2812B-2020 on GPIO1 -----------------------------------

class LedBar {
 public:
  // 10 MHz RMT tick = 100 ns. WS2812B: 0 = 300 ns high / 900 ns low,
  // 1 = 700 ns / 500 ns, 1.2 us per bit = 800 kbit/s.
  static constexpr uint32_t kRmtHz = 10000000;
  static constexpr uint16_t kZeroHigh = 3, kZeroLow = 9;
  static constexpr uint16_t kOneHigh = 7, kOneLow = 5;
  // A low symbol after every frame: 2 x 160 us = 320 us >= the 300 us latch
  // (WS2812B V5 parts need about 280 us), so back-to-back frames never merge.
  static constexpr uint16_t kLatchHalfTicks = 1600;
  // Identical frames are skipped but resent this often, so an LED upset by
  // ESD or a VSYS dip recovers within a second.
  static constexpr uint32_t kRefreshMs = 1000;

  bool begin() {
    if (!detail::ensureMutex(mutex_)) return false;
    detail::Lock lock(mutex_);
    if (shutdown_) return false;
    if (!startRmt()) return false;
    // The LEDs run from VSYS, so they keep whatever they showed across an
    // ESP32 reset. Clear them before anything else is shown.
    const BarFrame dark{};
    if (!send(dark)) return false;
    remember(dark, 0);
    return true;
  }

  // Always clips to `cap` here, whatever the caller already did: this is the
  // hard limit that keeps VSYS inside the 1028 mA budget.
  bool show(const BarFrame &frame, uint8_t cap) {
    BarFrame clipped = frame;
    const uint8_t lit = enforceCap(clipped, cap);
    detail::Lock lock(mutex_);
    if (!ready_ || shutdown_) return false;
    if (memcmp(&clipped, &last_, sizeof(BarFrame)) == 0 &&
        millis() - lastSentMs_ < kRefreshMs) {
      return true;
    }
    if (!send(clipped)) return false;  // Nothing went out; the old frame stands.
    remember(clipped, lit);
    return true;
  }

  // Call whenever the cap drops (field on, buzzer on): re-sends the frame
  // on the bar clipped to the new cap if it lights more than that.
  bool reapply(uint8_t cap) {
    detail::Lock lock(mutex_);
    if (!ready_ || shutdown_ || lit_ <= cap) return lit_ <= cap;
    BarFrame clipped = last_;
    const uint8_t lit = enforceCap(clipped, cap);
    if (!send(clipped)) return false;
    remember(clipped, lit);
    return true;
  }

  // USB_LIMITED: one all-zero frame, then GPIO1 held low for good. Works
  // without begin(), so it can run first thing at a limited boot.
  void shutdown() {
    detail::ensureMutex(mutex_);
    detail::Lock lock(mutex_);
    if (shutdown_) return;
    shutdown_ = true;
    if (startRmt()) {
      const BarFrame dark{};
      send(dark);
      rmtDeinit(kLedDataPin);
    }
    ready_ = false;
    lit_ = 0;
    // Output register low before the driver is enabled, so the pin never
    // floats or pulses high on the way to being held low.
    gpio_set_level(static_cast<gpio_num_t>(kLedDataPin), 0);
    pinMode(kLedDataPin, OUTPUT);
    digitalWrite(kLedDataPin, LOW);
  }

  uint8_t lit() const { return lit_; }
  bool isShutdown() const { return shutdown_; }

 private:
  static constexpr size_t kSymbols = kBarLeds * 24 + 1;

  bool startRmt() {
    if (ready_) return true;
    ready_ = rmtInit(kLedDataPin, RMT_TX_MODE, RMT_MEM_NUM_BLOCKS_2, kRmtHz) &&
             rmtSetEOT(kLedDataPin, LOW);
    return ready_;
  }

  static rmt_data_t symbol(uint16_t high, uint16_t low, uint8_t level0) {
    rmt_data_t s;
    s.val = 0;
    s.level0 = level0;
    s.duration0 = high;
    s.level1 = 0;
    s.duration1 = low;
    return s;
  }

  // Caller holds the lock. GRB, most significant bit first.
  bool send(const BarFrame &frame) {
    size_t n = 0;
    for (uint8_t i = 0; i < kBarLeds; ++i) {
      const uint8_t bytes[3] = {frame.px[i].g, frame.px[i].r, frame.px[i].b};
      for (const uint8_t byte : bytes) {
        for (int bit = 7; bit >= 0; --bit) {
          const bool one = (byte >> bit) & 1;
          symbols_[n++] = one ? symbol(kOneHigh, kOneLow, 1) : symbol(kZeroHigh, kZeroLow, 1);
        }
      }
    }
    // Both halves low and non-zero: a zero duration would end the RMT frame.
    symbols_[n++] = symbol(kLatchHalfTicks, kLatchHalfTicks, 0);
    return rmtWrite(kLedDataPin, symbols_, n, RMT_WAIT_FOR_EVER);
  }

  void remember(const BarFrame &frame, uint8_t lit) {
    last_ = frame;
    lit_ = lit;
    lastSentMs_ = millis();
  }

  SemaphoreHandle_t mutex_ = nullptr;
  rmt_data_t symbols_[kSymbols];
  BarFrame last_{};
  uint32_t lastSentMs_ = 0;
  volatile uint8_t lit_ = 0;
  volatile bool ready_ = false;
  volatile bool shutdown_ = false;
};

// ---- Buzzer on GPIO8 --------------------------------------------------------
//
// GPIO8 is a boot strap that must read high, and it reaches the Q4 gate
// through C45, so every falling edge is a click until R45/C45 decay (2.2 ms).
// The pin therefore idles as a plain GPIO driven high, and is handed to LEDC
// only while a tone plays. LEDC drives it inverted, so LEDC's idle (duty 0,
// output low) is a high pin and duty 128/256 keeps it low for at most half
// of each 250 us period.
//
// This uses the ESP-IDF LEDC driver directly, on a channel and timer the
// Arduino ledc* wrappers are not using here. Never call pinMode() or ledc*()
// on GPIO8: the Arduino peripheral manager would reclaim the pin and drop
// the inverted routing. Wire.begin() with no pins also defaults SDA to GPIO8
// on the ESP32-C3 variant, so always pass the PN7160 pins.
//
// Reset: the GPIO matrix releases the pin to input, where R14 holds it high,
// so no reset path makes a falling edge. The sketch does not sleep; if it
// ever does, hold GPIO8 high with gpio_hold_en() first.

class Buzzer {
 public:
  static constexpr ledc_mode_t kMode = LEDC_LOW_SPEED_MODE;
  static constexpr ledc_timer_t kTimer = LEDC_TIMER_3;
  static constexpr ledc_channel_t kChannel = LEDC_CHANNEL_5;

  bool begin() {
    if (!detail::ensureMutex(mutex_)) return false;
    detail::Lock lock(mutex_);
    if (ready_) return true;
    // Level before direction: R14 already holds the pin high, so enabling
    // the driver at a high level adds no edge.
    gpio_set_level(pin(), 1);
    gpio_set_direction(pin(), GPIO_MODE_OUTPUT);

    ledc_timer_config_t timer = {};
    timer.speed_mode = kMode;
    timer.duty_resolution = static_cast<ledc_timer_bit_t>(kBuzzerResolutionBits);
    timer.timer_num = kTimer;
    timer.freq_hz = kBuzzerHz;
    timer.clk_cfg = LEDC_AUTO_CLK;
    if (ledc_timer_config(&timer) != ESP_OK) return false;

    // ledc_channel_config routes the pin to LEDC at once. With duty 0 and
    // the output inverted, the pin stays high through that switch.
    ledc_channel_config_t channel = {};
    channel.gpio_num = kBuzzerPin;
    channel.speed_mode = kMode;
    channel.channel = kChannel;
    channel.intr_type = LEDC_INTR_DISABLE;
    channel.timer_sel = kTimer;
    channel.duty = 0;
    channel.hpoint = 0;
    channel.flags.output_invert = 1;
    const esp_err_t err = ledc_channel_config(&channel);
    releaseHigh();  // Idle as plain GPIO high whether or not LEDC came up.
    if (err != ESP_OK) return false;
    ready_ = true;
    return true;
  }

  // Policy (field off, not USB-limited) is the caller's job, via BuzzerGate.
  bool toneOn() {
    detail::Lock lock(mutex_);
    if (!ready_) return false;
    if (on_) return true;
    // LEDC sits at duty 0 (pin high once inverted), so routing it to the pin
    // adds no edge. The same call ledc_channel_config makes, with inversion.
    esp_rom_gpio_connect_out_signal(kBuzzerPin, LEDC_LS_SIG_OUT0_IDX + kChannel, true, false);
    if (ledc_set_duty(kMode, kChannel, kBuzzerDuty) != ESP_OK ||
        ledc_update_duty(kMode, kChannel) != ESP_OK) {
      ledc_set_duty(kMode, kChannel, 0);
      ledc_update_duty(kMode, kChannel);
      releaseHigh();
      return false;
    }
    on_ = true;
    return true;
  }

  void toneOff() {
    detail::Lock lock(mutex_);
    if (!on_) return;
    // Duty 0 latches at the end of the current period; the pin does not wait
    // for it. Handing it back to GPIO high at once can only cut a low half
    // short (a rising edge), never add a falling one.
    ledc_set_duty(kMode, kChannel, 0);
    ledc_update_duty(kMode, kChannel);
    releaseHigh();
    on_ = false;
  }

  bool on() const { return on_; }

 private:
  static gpio_num_t pin() { return static_cast<gpio_num_t>(kBuzzerPin); }

  // Output register high first, then the pin switched from LEDC to it, so
  // there is no instant where the GPIO path could drive it low.
  static void releaseHigh() {
    gpio_set_level(pin(), 1);
    esp_rom_gpio_connect_out_signal(kBuzzerPin, SIG_GPIO_OUT_IDX, false, false);
    gpio_set_direction(pin(), GPIO_MODE_OUTPUT);
  }

  SemaphoreHandle_t mutex_ = nullptr;
  volatile bool ready_ = false;
  volatile bool on_ = false;
};

// ---- VSYS sense on GPIO0 (ADC1_CH0) -----------------------------------------

// Average of 16 calibrated reads at 11 dB (ADC_11db here; ESP-IDF 5 calls
// it ADC_ATTEN_DB_12). Returns 0 if any read fails, which classifyVsysPin()
// reports as no reading: a running board can never see 0 V on this pin.
// Call from one task only.
inline uint32_t readVsysPinMillivolts() {
  static bool configured = false;
  if (!configured) {
    // The core makes the pin an ADC channel on its first read, and only an
    // ADC channel accepts a per-pin attenuation. 11 dB is also the core's
    // default, which its calibration curve is built for.
    analogReadMilliVolts(kVsysSensePin);
    analogSetPinAttenuation(kVsysSensePin, ADC_11db);
    configured = true;
  }
  constexpr uint32_t kReads = 16;
  uint32_t sum = 0;
  for (uint32_t i = 0; i < kReads; ++i) {
    const uint32_t mv = analogReadMilliVolts(kVsysSensePin);
    if (mv == 0) return 0;
    sum += mv;
  }
  return (sum + kReads / 2) / kReads;
}

// ---- USB_LIMITED on GPIO6 ---------------------------------------------------

// HIGH = default-current or unattached source. The source detector drives
// the line, so no internal pull.
inline bool readUsbLimitedPin() {
  static bool configured = false;
  if (!configured) {
    pinMode(kUsbLimitedPin, INPUT);
    configured = true;
  }
  return digitalRead(kUsbLimitedPin) == HIGH;
}

// ---- Qwiic ------------------------------------------------------------------

// Not used by ARBOR. R51/R52 pull both lines to 3V3; driving them push-pull
// could back-power an unpowered module, so they stay high-Z inputs.
inline void parkQwiicPins() {
  pinMode(kQwiicSdaPin, INPUT);
  pinMode(kQwiicSclPin, INPUT);
}

}  // namespace obsidian
}  // namespace arbor
