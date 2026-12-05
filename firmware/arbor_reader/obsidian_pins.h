#pragma once

// OBSIDIAN v0.5.5 main board: ESP32-C3-MINI-1, PN7160, 10 x WS2812B-2020,
// buzzer, USB-C sink with a hardware boot gate. Pin map from the v0.5.5
// design report. Used only when ARBOR_BOARD_OBSIDIAN is set.

#include <stdint.h>

namespace arbor {
namespace obsidian {

constexpr uint8_t kVsysSensePin = 0;   // ADC1_CH0 via 220k/100k: VSYS = pin x 3.2.
constexpr uint8_t kLedDataPin = 1;     // WS2812B chain, D10 (index 0) to D19.
constexpr uint8_t kQwiicSdaPin = 3;    // Never driven: input only.
constexpr uint8_t kNfcSdaPin = 4;      // PN7160 I2C, 4.7k pull-up.
constexpr uint8_t kNfcSclPin = 5;
constexpr uint8_t kUsbLimitedPin = 6;  // HIGH: default-current or unattached source.
constexpr uint8_t kNfcVenPin = 7;      // PN7160 enable, active high, 100k pull-down.
constexpr uint8_t kBuzzerPin = 8;      // Boot strap (must read high) and buzzer.
constexpr uint8_t kQwiicSclPin = 10;   // Never driven: input only.
constexpr uint8_t kNfcIrqPin = 20;     // PN7160 IRQ, active high. Also U0RXD: never enable UART0 RX.
constexpr uint8_t kNfcI2cAddress = 0x28;

}  // namespace obsidian
}  // namespace arbor
