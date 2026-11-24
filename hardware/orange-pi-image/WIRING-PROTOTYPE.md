# Physical wiring (prototype, superseded)

> Early prototype notes. The current reader wiring is in [`firmware/arbor_reader/README.md`](../../firmware/arbor_reader/README.md#wiring) and [docs/HARDWARE-GUIDE.md](../../docs/HARDWARE-GUIDE.md). Kept for the Orange Pi fan wiring.

Disconnect power before changing wiring. Power the PN532 V3 from VIN/5V; its onboard regulator and level shifter keep the PN532 and I²C signal side at 3.3 V logic.

## Choose one PN532 connection profile

The standalone Fieldnote firmware and the Orange Pi gateway prototype use different PN532 interfaces. Pick one profile and set both the switches and wiring to match; do not mix I²C and SPI pins.

### Fieldnote standalone web app (I²C)

Use this profile with `firmware/esp32_nfc_web/esp32_nfc_web.ino`. Set the PN532 switches to I²C mode: **S1 ON, S2 OFF**.

| PN532 | ESP32 | Purpose |
|---|---:|---|
| VCC | VIN / 5V | PN532 V3 supply input |
| GND | GND | Common ground |
| SDA | GPIO 17 | I²C data; GPIO 21 is not used on the deployed board |
| SCL | GPIO 22 | I²C clock |

Leave SCK, MISO, MOSI, SS, IRQ, and RSTO disconnected.

### Orange Pi gateway prototype (SPI)

Set the PN532 interface switches to SPI mode: **S1 OFF, S2 ON**.

| PN532 | ESP32 | Purpose |
|---|---:|---|
| VCC | 3V3 | 3.3 V power |
| GND | GND | Common ground |
| SCK | GPIO 18 | SPI clock |
| MISO | GPIO 19 | SPI data from reader |
| MOSI | GPIO 23 | SPI data to reader |
| SS / SDA | GPIO 5 | SPI chip select |
| IRQ | Not connected initially | Optional interrupt |
| RSTO | Not connected initially | Optional reset output |

## ESP32 to Orange Pi

Use a data-capable USB cable from the ESP32's USB connector to an Orange Pi USB-A port. This supplies the ESP32 and exposes its USB serial interface. Do not connect ESP32 GPIO pins to the Orange Pi header for this path.

## Orange Pi power and network

- Power the Orange Pi with its own regulated 5 V / 3 A USB-C supply.
- Connect RJ45 Ethernet to the deployment network.
- Connect HDMI and a keyboard for first boot and physical verification.

## 5 V three-wire fan

For the GDSTIME 40 mm 5 V three-wire fan (ASIN B07DFWRWM6):

| Fan lead | Orange Pi 40-pin header | Purpose |
|---|---:|---|
| Red | Physical pin 4 | 5 V |
| Black | Physical pin 6 | Ground |
| Yellow | Leave insulated/disconnected initially | Tachometer signal |

Do not force the fan's three-pin plug directly onto the Orange Pi header. Use a correctly keyed adapter or individual insulated female jumpers, and verify red/black polarity before powering the board.

## Current non-goal

No lock, strike, relay, or other actuator is connected in this build. The gateway reports status and remains fail closed until the electrical actuator design and safety path are explicitly approved.
