# ARBOR Hardware Guide

**For:** whoever maintains the NFC readers and the Orange Pi gateway  
**Prepared by:** Team ARBOR · RIT Senior Development Project  
**Describes:** reader firmware 1.9.1 (`firmware/arbor_reader/`), gateway code in `deploy/reader/`, and the installed hardware as checked on November 23, 2026

What the backend expects from readers (request signing, heartbeats, reader setup API) is in the [Backend Guide](BACKEND-GUIDE.md#6-readers-and-the-orange-pi-gateway).

## Contents

- [Setting up with an AI agent](#setting-up-with-an-ai-agent) (recommended)
1. [System overview](#1-system-overview)
2. [Parts list](#2-parts-list)
3. [Wiring](#3-wiring)
4. [Door strike and relay: tested vs untested](#4-door-strike-and-relay-tested-vs-untested)
5. [Reader firmware](#5-reader-firmware)
6. [Orange Pi gateway](#6-orange-pi-gateway)
7. [Adding another reader](#7-adding-another-reader)
   - [Moving the readers and gateway to the studio](#moving-the-readers-and-gateway-to-the-studio)
8. [Verification](#8-verification)
9. [Troubleshooting](#9-troubleshooting)
10. [Known gaps](#10-known-gaps)

## Setting up with an AI agent

We recommend doing reader setup with an AI coding agent (Claude Code, Codex, Cursor or similar). Most of the work is command-line steps: finding the USB port, backing up the chip, flashing, setting Wi-Fi, making keys, writing the Pi's configuration and running the checks. A person does the physical parts and anything that needs an account.

| A person | The agent |
|---|---|
| Wires the reader ([§3](#3-wiring)) and plugs it into the agent's computer by USB | Finds the port, checks it's the right chip, backs up the whole chip, flashes 1.9.1 and checks the image against `SHA256SUMS` ([§5](#5-reader-firmware)) |
| Gives the reader a fixed address: a DHCP reservation on the studio router (at RIT, a device registration), by the MAC address the agent reads from the chip. Tells the agent the Wi-Fi network's name | Sets the hostname, and walks the person through the Wi-Fi password: they type it at `provision.py`'s prompt, or save it in a private file for `--password-file` |
| Creates the reader in the website (Reader access → Readers → Add reader → *Advanced manual setup*) and saves the backend secret in a file | Generates the link key, loads it over USB, and writes the Pi's controller config or profile ([§7](#7-adding-another-reader)). The person sets up the agent's SSH access to the Pi |
| Taps cards and watches the LEDs | Runs the checks in [§8](#8-verification) and reads the statuses back |

A prompt to start with:

> Read AGENTS.md and docs/HARDWARE-GUIDE.md, including "Instructions for agents". A [big / mini] reader is plugged into this computer by USB. Back it up, flash firmware 1.9.1 and set it up as a new reader following §7. Tell me each step you need me to do. Never show Wi-Fi passwords or keys.

The 1.9.1 manual sequence in §7 has not yet been run end to end on a brand-new reader, so go one step at a time and check each result.

### Instructions for agents

These apply when the person asks you to set up or repair a reader or the gateway. They're the hardware exception to "never connect to the Orange Pi" in [GET-STARTED.md §7](GET-STARTED.md#7-instructions-for-agents).

- **Back up before writing.** Read the whole chip first (`esptool read-flash`) into `.local/hardware/`, which git ignores, and tell the person where it is. It holds the Wi-Fi password and link key.
- **Check the port first.** Run `esptool --port PORT chip-id` and confirm the chip type matches the board (ESP32 for the big reader, ESP32-C3 for the mini) before writing anything.
- **Use the released images** in `firmware/arbor_reader/dist/1.9.1/` and check them against `SHA256SUMS`. Build from source only if the person asks, with the exact versions in §5. Exception: once the gateway has a studio name and certificate, a mini needs the image built for it ([Moving the readers and gateway to the studio](#moving-the-readers-and-gateway-to-the-studio), step 5); the released mini image only finds the Pi as `arbor.device.rit.edu`.
- **Never print or commit secrets.** Wi-Fi passwords, link keys and reader secrets go into owner-only files (`chmod 600`), never on a command line, in the chat or in git.
- **Wi-Fi: walk the person through it.** Ask for the exact network name and confirm it's 2.4 GHz with a password (§5, "Which networks work"); never assume RIT's networks (`IoT`, `RIT-WiFi`). Then either give them `python3 provision.py --port PORT --ssid "<network>"` to run in their own terminal, where they type the password at the prompt, or, if they'd rather you run it, have them save the password in a one-line file (`chmod 600`) and run it with `--password-file <file>`. Never ask for the password in the chat. Offer to delete the file afterwards, and report the `RESULT_IP=` address.
- **Moving to the studio:** follow [Moving the readers and gateway to the studio](#moving-the-readers-and-gateway-to-the-studio). Run `move_gateway.py plan` and `check` before `apply`, and stop with the person if `check` fails.
- **On the Orange Pi,** change only what the task needs. Don't replace its TLS certificate (the mini's firmware trusts that exact certificate) except as step 5 of the studio move says, and run `install_setup.py` without `--apply` first.
- **Ask before** updating a reader over the air, changing a running reader's link key, or connecting any door strike or relay (untested, [§4](#4-door-strike-and-relay-tested-vs-untested)).
- **Report only what you saw:** the card was read, the Pi answered, the website allowed it, or something physically switched. A card being read doesn't mean the website allowed it.

## 1. System overview

There are two readers and one gateway.

| Device | Hardware | Website name | Network name | Firmware |
|---|---|---|---|---|
| Big reader | ESP32 (ESP-WROOM-32) dev board + PN532 | Collaboratory Building Check-in — Big ESP32 (`arbor-pi-01-prod`) | `nfc-reader.device.rit.edu` | 1.9.0 (last reported Nov 19) |
| Mini reader | ESP32-C3 SuperMini + PN532 | Rachel Equipment Access — C3 Mini | `minireaderarbor.device.rit.edu` | 1.9.1 flashed over USB on Nov 19; it has not reported a version since |
| Gateway | Orange Pi 4 Pro | — | `arbor.device.rit.edu` (129.21.29.18) | Orange Pi 1.0.6 Bookworm, kernel 5.15 |

The Pi calls the big reader; the mini reader calls the Pi:

```mermaid
flowchart TB
    subgraph Big reader
      B[ESP32 + PN532]
    end
    subgraph Mini reader
      M[ESP32-C3 + PN532]
    end
    subgraph Orange Pi gateway
      C[wifi_controller.py]
      G[setup_gateway.py<br/>TLS on :18443]
    end
    C -->|HTTP, HMAC-signed<br/>/api/controller/*| B
    M -->|HTTPS poll, HMAC-signed<br/>/v1/poll| G
    C -->|HMAC-signed| API[ARBOR backend<br/>/api/devices/decision]
    G -->|HMAC-signed| API
```

- **Big reader:** the Pi's controller (`wifi_controller.py`) calls the reader over Wi-Fi, reads its signed state about five times a second, sends a heartbeat every second, forwards taps to the backend, and sends the decision back.
- **Mini reader:** the reader polls the Pi's TLS gateway at `https://arbor.device.rit.edu:18443/v1/poll` every 650 ms. The Pi's public certificate is compiled into the firmware (`direct_trust.h`); the private key stays on the Pi.
- **The reader never decides.** It has no allowlist. Every tap goes to the backend, which checks membership, waiver, training and reservation rules. The reader only shows the result on its LEDs.
- Each link uses its own 32-byte key. Reader ↔ Pi traffic is signed with the reader's link key; Pi ↔ backend traffic is signed with the reader's backend secret. On firmware 1.9 the big reader sends card UIDs sealed to the link key; the mini sends them inside its TLS connection to the Pi.

### State on November 23, 2026

- **Both readers are offline** and have been since November 19, 17:17 UTC.
- The big reader rebooted repeatedly on November 19 between 14:21 and 15:56 UTC (crash, power-on and watchdog resets, weak signal from -68 to -89 dBm). Since November 20, `nfc-reader.device.rit.edu` no longer resolves, so the controller can't find it. RIT removes the DNS record while a registered device is offline.
- Neither reader is plugged into the Pi by USB.
- The Pi itself is up (since November 4) with all its services running.

## 2. Parts list

Photos are the sellers' product images from the team's Amazon orders.

### Reader parts

| | Part | Details |
|---|---|---|
| <img src="assets/hardware/parts/esp32-c3-supermini.jpg" width="220" alt="ESP32-C3 SuperMini, front and back"> | **ESP32-C3 SuperMini** (mini reader) | [Amazon B0FQ9VTL9K](https://www.amazon.com/dp/B0FQ9VTL9K), pack of 5. Single-core RISC-V at 160 MHz, Wi-Fi 4 and Bluetooth 5, USB-C for power and programming, 22 × 18 mm. Board labels `GPIO 0`–`10`, `20`, `21`, `5V`, `3.3`, `G` |
| <img src="assets/hardware/parts/esp32-devkit.jpg" width="220" alt="ESP32 ESP-WROOM-32 30-pin development board"> | **ESP32 development board, ESP-WROOM-32, 30-pin** (big reader) | [Amazon B07WCG1PLV](https://www.amazon.com/dp/B07WCG1PLV). Silkscreen "ESP32 DEVKITV1"; the firmware reports the chip as ESP32-D0WD-V3. Dual-core, Wi-Fi and Bluetooth, micro-USB for power and programming, 52 × 29 mm |
| <img src="assets/hardware/parts/pn532-v3.jpg" width="220" alt="PN532 V3 module with card and key fob"> | **AITRIP PN532 NFC module V3** (both readers) | [Amazon B09BTH8GGJ](https://www.amazon.com/dp/B09BTH8GGJ), pack of 2, each with a white S50 card, a key fob, headers and jumper wires. Supports I²C, SPI and HSU (set by switches S1/S2); on-board level shifter. Reads MIFARE Classic 1k/4k, Ultralight, DESFire and other ISO 14443 cards |
| <img src="assets/hardware/parts/prewired-led.jpg" width="220" alt="Pre-wired micro LED"> | **Evemodel pre-wired 0603 SMD LEDs** (status lights) | [Amazon B091BTV34C](https://www.amazon.com/dp/B091BTV34C), 240 pieces in 8 colors. Forward voltage 3 V, 15 mA typical, 20 mA max, 20 cm wires. **Gold wire is the anode (+), silver is the cathode (−).** One red, one yellow, one green per reader, each through its own series resistor (value not recorded) |
| | Jumper wires | Included with the PN532 kit |
| | USB cables | Data-capable USB-C (mini) and micro-USB (big) cables. Charge-only cables won't flash |
| | Case | 3D-printed. Printable files and a parts list are in [`hardware/case/`](../hardware/case/README.md) (V25 base with V30 lid, and an earlier side-by-side case) |

Keep USB as power only on the big reader in normal use: opening its serial port resets the board.

### Gateway parts

| | Part | Details |
|---|---|---|
| <img src="assets/hardware/parts/orange-pi-4-pro.jpg" width="220" alt="Orange Pi 4 Pro board"> | **Orange Pi 4 Pro, 4 GB** | [Amazon B0GS5BL6Z1](https://www.amazon.com/dp/B0GS5BL6Z1). Allwinner A733 (2 × Cortex-A76 + 6 × Cortex-A55, 2.0 GHz), 4 GB LPDDR5, Gigabit Ethernet, Wi-Fi 6, Bluetooth 5.4, 40-pin header |
| <img src="assets/hardware/parts/microsd-32gb.jpg" width="140" alt="SanDisk Ultra 32GB microSD"> | **SanDisk Ultra 32 GB microSD** (SDSDQUAN-032G-G4A) | [Amazon B00M55C0NS](https://www.amazon.com/dp/B00M55C0NS). Class 10, UHS-I, up to 48 MB/s read |
| | Power supply | Dedicated 5 V / 3 A USB-C |
| | Fan | GDSTIME 40 mm 5 V three-wire fan (ASIN `B07DFWRWM6`): red to header pin 4 (5 V), black to pin 6 (GND), yellow tach wire left unconnected |
| | Network | Wired Ethernet (end0, 129.21.29.18); the Pi is also on campus Wi-Fi (wlan0) |
| | First boot | HDMI display and keyboard |
| | Case | 3D-printed, version 13 ([`hardware/case/orange-pi/`](../hardware/case/README.md#orange-pi-gateway-orange-pi)) |
| | Manual | *Orange Pi 4 Pro A733 User Manual* (v1.4 used here), from Orange Pi's website |

<img src="assets/hardware/parts/orange-pi-4-pro-ports.jpg" width="560" alt="Orange Pi 4 Pro port and connector layout">

### Cards

Any ISO/IEC 14443A card or tag: the S50 cards and fobs that come with the PN532 kit, other MIFARE Classic-compatible cards, NTAG and Ultralight stickers. Once a reader is in service it reads only the card's UID; nothing is written to the card.

## 3. Wiring

Disconnect USB before changing wiring.

**Set the PN532 to I²C mode: switch S1 ON, S2 OFF.** Power it from **3V3** on both readers. The bus runs at 100 kHz to address `0x24`. Leave SCK, MISO, MOSI, SS, IRQ and RSTO unconnected.

| Signal | Big reader (ESP32) | Mini reader (ESP32-C3) |
|---|---|---|
| PN532 VCC | 3V3 | 3V3 |
| PN532 GND | GND | GND |
| PN532 SDA | GPIO 17 | GPIO 0 |
| PN532 SCL | GPIO 22 | GPIO 1 |
| PN532 RSTPDN (reset) | GPIO 19 | GPIO 4 |
| Red LED | GPIO 25 | GPIO 7 |
| Yellow LED | GPIO 26 | GPIO 6 |
| Green LED | GPIO 27 | GPIO 5 |

LEDs are active-high: GPIO → resistor → LED → GND. These assignments are in `firmware/arbor_reader/board_profile.h`; the build picks them automatically from the chip type.

![Mini reader wiring](assets/hardware/wiring-mini.svg)

![Big reader wiring](assets/hardware/wiring-big.svg)

### Notes

- **Big reader SDA is GPIO 17, not the usual GPIO 21.** GPIO 21 measured LOW on this board.
- **Reset wire (RSTPDN).** A PN532 that holds the clock line low can only be cleared by a reset or by cutting its power. The firmware drives this pin open-drain and pulls it low for 50 ms when needed. On the V3 board, check with a meter which header pin actually reaches RSTPDN; the pin labeled `RSTO` may be the chip's reset *output*. Both readers passed the reset self-test on November 18, 2026.
- **Keep the big reader's PN532 on 3V3.** On 5 V, releasing reset caused a current surge that dropped the board off USB and rebooted it.
- **ESP32-C3 pins to avoid:** 2, 8, 9 (boot straps), 11–17 (flash), 18–19 (USB). The firmware refuses to build if a pin is moved onto one of these. With the current wiring, **GPIO 3 and 10** are the only C3 pins left that pass those rules.
- **Optional power switch.** The firmware can also switch the PN532's power through a P-MOSFET or load switch (`-DARBOR_PN532_POWER_PIN=<gpio>`). Neither reader has one fitted.

### LED meanings

| LEDs | Meaning |
|---|---|
| Red steady | Locked, ready for a card |
| Red blinking (500 ms) | Card read; waiting for the backend's decision |
| Green, up to 2 seconds | Backend approved this card for this reader |
| Red flashes three times, then steady | Backend denied this card |
| Yellow blinking | Fault: Wi-Fi down, NFC module down or restarting, no heartbeat from the Pi for 3 s, no decision within 5 s, or a firmware update in progress |
| Red, yellow, green chase, then all on (10 s) | Identify (sent from the Pi) |

A card held on the reader counts once; it must leave the field before it is read again. A green light is never shown just because a UID was read.

## 4. Door strike and relay: tested vs untested

**No door strike, relay, lock or machine-power switch is connected to anything.** For now the green LED stands in for "unlock". Make sure the studio and anyone installing readers know that.

| Item | Status | Evidence |
|---|---|---|
| Card read → backend decision → LED result | **Works, tested on real hardware** | Real taps on October 16, 2026: an active member got green and a check-in; expired and inactive memberships got red, no check-in ([NFC-ACCEPTANCE-2026-10-16.md](NFC-ACCEPTANCE-2026-10-16.md)) |
| Recovery after gateway loss, backend loss, reader reset and USB power cycle; no stale green after recovery | **Works, tested on real hardware** | Same acceptance run ([NFC-LED-PROTOTYPE.md](NFC-LED-PROTOTYPE.md)) |
| PN532 reset wire self-test | **Works, tested on real hardware** | Both readers, November 18, 2026 (`firmware/arbor_reader/README.md`) |
| Time-limited access, revocation, forced re-certification, relay lease logic | **Software only.** Tested with a simulated relay (`deploy/reader/simulate_relay.py`, `RelayLease` in `deploy/reader/access_client.py`) and automated tests | [TIME-LIMITS-RELAY-ACCEPTANCE.md](TIME-LIMITS-RELAY-ACCEPTANCE.md) |
| Relay or strike output pin in the firmware | **Does not exist.** Firmware 1.9.1 has no relay, strike or lock output | `firmware/arbor_reader/` |
| Relay module, strike, power supply, flyback protection, wiring | **Not chosen, not wired, never tested** | — |
| Output polarity, fail-secure vs fail-safe, state at boot and power loss | **Not designed** | — |
| Independent watchdog or interlock if the controller hangs | **Not designed** | — |
| Behavior on denial, revocation, timeout, network loss, reset and power loss with a real actuator | **Never tested** | — |

### Before connecting any actuator

From [NFC-LED-PROTOTYPE.md](NFC-LED-PROTOTYPE.md), all of these are still open:

1. Choose and document the actuator, the machine or door interface, and the wiring. Door strikes and machine power usually need their own supply and a relay or MOSFET driver; an ESP32 pin cannot drive them directly.
2. Define output polarity, the safe state, the state at boot, and an independent watchdog or lease so the output turns off if the controller stops.
3. Show that a valid card enables only the intended door or machine.
4. Show that denial, revocation, timeout, network or backend loss, controller reset and power loss all turn the output off.
5. Show that no old approval re-enables anything after recovery. Record the results with the studio or installer.

Fire and building codes apply to door hardware. Treat this as an installer's job.

## 5. Reader firmware

One source tree, `firmware/arbor_reader/`, builds both readers. Full details are in [`firmware/arbor_reader/README.md`](../firmware/arbor_reader/README.md); this section is the short version.

| | Big | Mini |
|---|---|---|
| Arduino board (FQBN) | `esp32:esp32:esp32` | `esp32:esp32:esp32c3:CDCOnBoot=cdc,FlashMode=dio,PartitionScheme=min_spiffs` |
| Default hostname | `nfc-reader` | `nfc-reader-mini` (set to `minireaderarbor` on campus) |
| Transport | Pi calls the reader | Reader polls the Pi |
| Released image | `dist/1.9.1/arbor-reader-1.9.1-big.bin` | `dist/1.9.1/arbor-reader-1.9.1-mini.bin` |

The prebuilt 1.9.1 images, bootloaders and partition tables are committed in `firmware/arbor_reader/dist/1.9.1/` with a `SHA256SUMS` file.

### Build

```sh
arduino-cli core install esp32:esp32@3.3.12
arduino-cli lib install "ArduinoJson@7.4.3" "Adafruit PN532@1.3.4"
cd firmware/arbor_reader
python3 tools/embed_web.py
python3 tools/build.py
```

Run `embed_web.py` only after editing `web/index.html`; `build.py` builds both boards into `dist/<version>/`.

Use exactly these versions. Host-side tests: `python3 tools/test_firmware.py` (needs ArduinoJson 7 sources), `python3 tools/test_provision.py`, `node tools/test_admin_ui.cjs`, `python3 controller/test_wifi_controller.py`, `python3 tools/test_gateway_trust.py` (needs openssl). `npm run verify` doesn't run these.

### Flash over USB

USB flashing writes only the application and keeps saved Wi-Fi and the link key. **Back up the whole chip first** and keep the backup private: it contains the Wi-Fi password and link key.

For the big reader (`--chip esp32`); for the mini use `--chip esp32c3` and the `-mini` image. The first line makes the private backup (it holds the Wi-Fi password and link keys):

```sh
(umask 077; esptool --chip esp32 --port PORT read-flash 0 0x400000 reader-backup.bin)
esptool --chip esp32 --port PORT erase-region 0xe000 0x2000
esptool --chip esp32 --port PORT write-flash 0x10000 dist/1.9.1/arbor-reader-1.9.1-big.bin
```

- `PORT` is `/dev/cu.usbserial-0001` (big) or `/dev/cu.usbmodem1101` (mini) on a Mac; `/dev/ttyUSB0` / `/dev/ttyACM0` or `/dev/serial/by-id/...` on Linux.
- Erasing `0xe000` (otadata) makes the board boot the slot you just wrote. Skip it and a reader that once took an over-the-air update may keep running the old image.
- A mini still on the default partition layout also needs `mini-partitions.bin` written at `0x8000`, once.
- A board that has never run ARBOR firmware also needs the bootloader and partition table, once. Big: `esptool --chip esp32 --port PORT write-flash 0x1000 dist/1.9.1/big-bootloader.bin 0x8000 dist/1.9.1/big-partitions.bin 0x10000 dist/1.9.1/arbor-reader-1.9.1-big.bin`. Mini: `--chip esp32c3` with `mini-bootloader.bin` at `0x0`, `mini-partitions.bin` at `0x8000` and the mini image at `0x10000`. These are the standard ESP32 and ESP32-C3 offsets; this hasn't been done on a new board yet.
- Check the images first, from `firmware/arbor_reader`: `(cd dist/1.9.1 && sha256sum -c SHA256SUMS)`, or on a Mac `(cd dist/1.9.1 && shasum -a 256 -c SHA256SUMS)`. The brackets keep you in `firmware/arbor_reader`, where the flash and `provision.py` commands are run.
- These commands are for esptool 5 (`pip install esptool`). esptool 4, which the Pi's setup virtualenv pins, spells them with underscores: `read_flash`, `erase_region`, `write_flash`.
- Wait about 5 seconds after flashing before opening the serial port.

### Wi-Fi and hostname

The first form asks for the password; the second reads it from an owner-only file; the third only sets the hostname:

```sh
python3 provision.py --port PORT --ssid "Studio Wi-Fi"
python3 provision.py --port PORT --ssid "Studio Wi-Fi" --password-file wifi.txt
python3 provision.py --port PORT --skip-wifi --hostname minireaderarbor
```

- **Which networks work:** 2.4 GHz with a password (WPA/WPA2-Personal), or an open network. Both reader chips can't use 5 GHz, a sign-in page (common on guest networks) or a login that asks for a username. A router that shows 2.4 and 5 GHz under one name is fine.
- `--ssid` is the network's exact name, capitals and spaces included. There's no default.
- New Wi-Fi details are saved only if they connect; otherwise the reader keeps the old network and retries every 30 seconds, and `provision.py` stops with `WIFI_FAILED`: check the name and password and run it again. On success it prints `RESULT_IP=` with its address. For an open network, press Enter at the password prompt.
- **At RIT,** the hostname must match the reader's RIT device registration (by MAC address), so that `<hostname>.device.rit.edu` resolves and the admin page accepts the name. Elsewhere any name works; use the IP address to reach the admin page, or set `--domain` to your network's local suffix.

### Over-the-air updates (big reader, from the Pi)

```sh
python3 reader_admin.py --config wifi-controller.json ota arbor-reader-1.9.1-big.bin
```

The reader checks the signature, board, chip and checksum, restarts into the new image, and keeps it only if the Pi talks to it within 5 minutes; otherwise it rolls back. Copy `reader_admin.py` and the image into the Pi folder that holds `wifi_controller.py`, and use the config path that `systemctl --user cat arbor-classic-demo-wifi` shows. Over-the-air updates are covered by host tests only; none has been run on a real reader yet. Other commands: `state`, `identify`, `restart`, `maintenance <minutes>`.

### Saved settings (NVS namespace `fieldnote`)

| Key | Holds |
|---|---|
| `wifi` | Wi-Fi network and password |
| `ctlkey` | 32-byte link key shared with the Pi |
| `proto` | Protocol-2 latch |
| `host`, `domain` | Hostname, DNS domain |
| `boots`, `crash`, `crashboot` | Boot counter and last crash |

Don't rename the namespace; existing readers would lose their settings.

## 6. Orange Pi gateway

### What runs on it (checked November 23, 2026)

| Service | Kind | Runs | Source |
|---|---|---|---|
| `arbor-classic-demo-wifi` | user | `~/arbor-class-demo-20261027/wifi_controller.py`: big-reader controller | `firmware/arbor_reader/controller/wifi_controller.py` |
| `arbor-reader-network` | user | `~/arbor-reader-setup-20261030/code/setup_gateway.py`: TLS gateway on :18443 for the mini | `deploy/reader/setup_gateway.py` |
| `arbor-reader-setup` | user | `setup_agent.py`: reader discovery and guided setup for the website | `deploy/reader/setup_agent.py` |
| `arbor-reader-watch` | user | `~/reader-watch/reader_watch.py`: logs the big reader's status every few seconds | **Not in any repository** |
| `arbor-console-sampler` | user | `/opt/arbor-console` `gateway_console.sampler` | **Not in this repository** |
| `arbor-connectivity` | system | `/opt/arbor-gateway/gateway.py` as user `arbor-gateway` | Early gateway; see `hardware/orange-pi-image/` |
| `arbor-reader-bridge` | system | `gateway.reader_bridge`, config in `/etc/arbor-gateway/` | Early gateway |
| `arbor-console` | system | Weston kiosk on the Pi's display | Early gateway |
| `arbor-c3-direct`, `arbor-c3-reader` | user | Earlier mini gateway and controller in `~/arbor-reader-ingest/` | Disabled (checked November 28, 2026); `move_gateway.py` still finds their configs |

- None of the folders on the Pi record a git commit. Versions are known only from the dated folder names.
- `hardware/orange-pi-image/` holds the team's Orange Pi image build (`arborctl`, kiosk, Tailscale remote access). **The Pi in service was not built from it**: it runs Orange Pi 1.0.6 Bookworm with kernel 5.15, and `arborctl` is not installed.
- Private files on the Pi (never copy them into a repository or archive): `gateway.key`, `backend.secret`, `prod-backend.secret`, `reader-link.key`, `classic-reader-link.key`, the TLS key under `arbor-reader-ingest/direct-tls/`, and the reader profiles in `profiles/*.json`.

### Getting in

At RIT, SSH as `orangepi@129.21.29.18` (`arbor.device.rit.edu`) with an SSH key the team has authorized; it's reachable only from RIT's network. At the studio, use its address on the studio network ([Moving the readers and gateway to the studio](#moving-the-readers-and-gateway-to-the-studio), step 1).

### Installing the setup gateway (mini-style readers)

From [reader-guided-setup.md](reader-guided-setup.md#one-time-operator-installation-not-a-normal-administrator-task). This is a one-time operator job.

1. Make sure production has migration `029_reader_guided_setup.sql` and the app role can use the `app_reader_setup_*` tables.
2. Generate a gateway key. Set the backend's `ACCESS_SETUP_GATEWAYS_JSON` to a one-line JSON list, for example `[{"id":"orange-pi-01","name":"Orange Pi gateway","secret":"..."}]` (`move_gateway.py gateway-key` writes it; a lone `{...}` object stops the app from starting, and entries for other gateways stay in the list), and put the same secret in the Pi's owner-only `gateway_secret_file`.
3. On the Pi, as the normal (non-root) user: copy `deploy/reader/`, keep the existing TLS certificate and key, and write a private config based on [`setup-host.example.json`](../deploy/reader/setup-host.example.json):

   ```json
   {
     "backend_url": "https://collaboratory.webdev.gccis.rit.edu",
     "gateway_id": "orange-pi-01",
     "gateway_secret_file": "/home/orangepi/arbor-reader-setup/gateway.key",
     "state_dir": "/home/orangepi/arbor-reader-setup/state",
     "profiles": "/home/orangepi/arbor-reader-setup/profiles",
     "tls_cert": "/home/orangepi/arbor-reader-ingest/direct-tls/server.crt",
     "tls_key": "/home/orangepi/arbor-reader-ingest/direct-tls/server.key",
     "port": 18443
   }
   ```

   If `arbor-c3-direct.service` is active on the Pi, also add `"legacy_config"` with the full path of its existing private config (the config file named on the `ExecStart` line of `systemctl --user cat arbor-c3-direct.service`); the installer refuses to replace that listener without it, and uses it to adopt the mini's existing credentials. Keep `backend_url` and `tls_cert` the same as in that file.

4. From the copied `deploy/reader` folder, make a Python environment for the installer first, because it needs `pyserial` even to check: `python3 -m venv ~/arbor-setup-bootstrap && ~/arbor-setup-bootstrap/bin/python -m pip install -r setup-requirements.txt`. Then `~/arbor-setup-bootstrap/bin/python install_setup.py --config /path/to/private-host.json` checks everything without changing services. Then run it again with `--apply`. It creates a virtualenv (pyserial 3.5, esptool 4.12.0, zeroconf 0.148.0), checks the backend accepts the gateway key **before** switching anything, installs `arbor-reader-network` and `arbor-reader-setup` as user services, and if activation or the TLS check fails, it switches the two setup services off and puts the old `arbor-c3-direct` listener back as it was. For an in-place rebuild, keep a private copy of the working source folder, config and unit files first; if the rebuild fails, restore them, run `systemctl --user daemon-reload` and `systemctl --user enable --now arbor-reader-network arbor-reader-setup`, and repeat the tap check.
5. The Pi user's systemd manager must start at boot (`loginctl enable-linger orangepi`).

**Rebuilding it at the studio (after the move).** If the setup services are still installed, keep their current `--config` file and source folder (the installer refuses a unit whose paths changed), but delete its `"legacy_config"` line first if it has one (the mini's profile is already adopted, and after step 5 the installer otherwise stops with *Preserve the existing firmware TLS trust anchor*); if that was the last entry, also remove the comma now ending the line above, and check the file with `python3 -m json.tool` followed by its path before going on (a stray comma stops the installer, and the gateway at its next restart), and keep the existing gateway key if it still works; after a successful `--apply`, restart `arbor-reader-setup` and `arbor-reader-network` (the setup service reads its key only when it starts) and check **Add reader** lists a plugged-in mini. If the Pi's storage was lost, first set up a new card (it gets a new SSH host key, so at its own screen run `ssh-keygen -lf /etc/ssh/ssh_host_ed25519_key.pub`, and on your computer remove the old entry with `ssh-keygen -R` and the Pi's address, accepting the new key only if its fingerprint matches): the Orange Pi 1.0.6 Bookworm image for the Orange Pi 4 Pro, the `orangepi` user at `/home/orangepi` with SSH access back, `sudo apt update && sudo apt install python3-venv`, `sudo usermod -aG dialout orangepi`, `sudo loginctl enable-linger orangepi` (without it the reader services stop when you sign out and don't start after a power cut), then a reboot. Give it the same fixed address (or name) the studio mini build uses, so the minis find it. Then copy this release's whole `deploy/reader/` folder to the setup service's original working folder, and restore the host config, `gateway.key` and `profiles/` from the private copy made after the move (step 7) at their original paths, and each controller folder and each controller's link-key and secret files at their original full paths. Set the host config, `gateway.key` and the TLS key to mode 600 before running the installer. Let `install_setup.py --apply` create the two setup services (don't restore their old unit files); restore only the big reader's own unit file. Reuse the saved gateway key if the site still accepts it; the pre-move copy names the RIT site, and its profiles are ignored without an error. First restore the studio `server.key` and `server.crt` from the post-move copy to the configured paths (`chmod 600` the key). Don't use the pre-move copy's `server.key` and `server.crt`: those are RIT's, the installer accepts them without an error, and no studio mini will connect. Without the studio key every mini has to be rebuilt and reflashed. For a new installation: the example's values are RIT's. Use the AWS **SiteUrl** for `backend_url`, and the studio certificate and key from step 5 of the move for `tls_cert` and `tls_key` (`/home/orangepi/arbor-reader-ingest/direct-tls-studio/server.crt` and `server.key`); with any other certificate every mini has to be rebuilt and reflashed. Leave `legacy_config` out. For step 2, write the config first (owner-only, and create the folder that will hold `gateway.key`), then run `python3 move_gateway.py gateway-key --config /path/to/private-host.json --no-discovery --out ~/gateway-entry.json` from the copied `deploy/reader` folder and save the entry on the site with `AWS_PROFILE=arbor-agent npm run aws -- secret ACCESS_SETUP_GATEWAYS_JSON < gateway-entry.json`. Afterwards, put back the saved reader profiles, or add each mini again with **Add reader**. For the big readers, put back every controller folder and service file from the refreshed copy, run `systemctl --user daemon-reload`, then `systemctl --user enable --now` with each controller's service name, and check for a new **Allowed** tap from every reader; without that copy, add it again by hand ([§7](#7-adding-another-reader)) under a new Reader ID and switch the old one off, because the website shows a reader secret only once.

**Don't change the TLS certificate on its own.** The mini's firmware trusts the exact certificate it was built with (`arbor.device.rit.edu` in the released image, the studio certificate after the move); a new one goes together with a firmware rebuild and reflash ([firmware README](../firmware/arbor_reader/README.md#changing-the-gateways-name-or-certificate)).

### Big-reader controller

`wifi_controller.py` runs with `--config <file>`:

| Field | Value |
|---|---|
| `reader_url` | At RIT, `http://nfc-reader.device.rit.edu` (the RIT DNS name, not an IP, because campus DHCP moves the reader). At the studio, the reader's reserved IP address, for example `http://192.168.1.31` |
| `reader_link_key_file` | Full path of the file holding the 32-byte link key as hex (same key as the reader's `ctlkey`) |
| `backend_url` | The website's address: `https://collaboratory.webdev.gccis.rit.edu` at RIT, the AWS **SiteUrl** at the studio |
| `backend_reader_id` | The reader's ID in the website (`arbor-pi-01-prod`) |
| `backend_reader_secret_file` | Full path of the file holding that reader's backend secret (`move_gateway.py` refuses a relative one) |
| `status_file` | Full path of the status JSON it writes |
| `require_protocol_2` | Set `true` once every reader runs 1.9 or later |

Update the controller **before** flashing a reader to a new protocol version (see the firmware README's deployment order).

## 7. Adding another reader

### What the website's Add reader flow supports

**Reader access → Readers → Add reader** (admins only) pairs a mini reader (ESP32-C3) plugged into the Pi by USB: it backs up the chip, sets Wi-Fi, creates the reader's keys, and verifies a heartbeat. Steps are in [reader-guided-setup.md](reader-guided-setup.md).

It accepts minis running firmware `1.7.1-c3-*` or `1.9.1` (`deploy/reader/setup_usb.py`). At the studio, flash it with the studio build you saved in step 5 of [the move](#moving-the-readers-and-gateway-to-the-studio) (don't make a new certificate: that would cut off the minis already working). A board that has never run ARBOR also needs `mini-bootloader.bin` at `0x0` and `mini-partitions.bin` at `0x8000`, written together with the mini image at `0x10000` ([§5](#flash-over-usb)); the released image only finds the Pi at RIT. Other versions, and all big readers, are refused with `unsupported_firmware`. **The 1.9.1 path is tested against the firmware's own serial and gateway messages in unit tests (`deploy/reader/test_setup_arbor.py`), but has not yet been run on a real reader.** Check the first guided setup on a real reader with the checks in [§8](#8-verification).

Add big readers by hand (below), or a mini if guided setup fails.

### Manual setup with firmware 1.9.1

We haven't run this sequence end to end on a brand-new reader yet, so check each step as you go.

1. **Build the hardware** (sections 2 and 3). Check the PN532 switches and the 3V3 supply.
2. **At RIT only:** register the device by its Wi-Fi MAC address, choosing a hostname. That gives it `<hostname>.device.rit.edu`. At the studio, skip this and give it a DHCP reservation on the router instead.
3. **Flash 1.9.1** for the right board (section 5). At the studio, a mini needs the studio build from step 5 of the move (with the studio's gateway name), not the released `dist/1.9.1` mini image, which only finds the Pi at RIT.
4. **Set Wi-Fi and the hostname** with `provision.py` (§5; the agent walks the person through the Wi-Fi password).
5. **Create the link key and load it over USB:** `(umask 077; openssl rand -hex 32 > link.key)`, then `python3 provision.py --port PORT --skip-wifi --link-key link.key`. It never prints the key and fails if the reader refuses it. Keep `link.key` as an owner-only file on the Pi: a big reader's controller config points at it; for a mini, its value goes into the profile as `linkKey` (step 7), and the file can then be deleted. Delete any other copies.
6. **Create the reader in the website:** Reader access → Readers → Add reader → *Advanced manual setup*. Choose its building, room and machine. Save the backend secret it shows into an owner-only file on the Pi.
7. **Connect it to the Pi:**
   - *Big-style (Pi calls the reader):* run another copy of `wifi_controller.py` with its own config (section 6) and its own user service. If you start from a copy of the existing reader's config, give the new one its own `reader_link_key_file`, `backend_reader_secret_file` and `status_file` (full paths), its own `backend_reader_id` and its own `reader_url`; sharing those files would overwrite the working reader's secret. Keep the `arbor-` prefix in the service name, so `move_gateway.py` finds its config later:

     ```ini
     # ~/.config/systemd/user/arbor-reader-NAME.service
     [Unit]
     After=network-online.target
     [Service]
     WorkingDirectory=/home/orangepi/FOLDER
     ExecStart=/usr/bin/python3 wifi_controller.py --config /home/orangepi/FOLDER/NAME.json
     Restart=on-failure
     RestartSec=3
     UMask=0077
     [Install]
     WantedBy=default.target
     ```

     Then `systemctl --user daemon-reload && systemctl --user enable --now arbor-reader-NAME`.
   - *Mini-style (reader polls the Pi):* add an owner-only file named `usb-<24 lowercase hex characters>.json` (for example the first 24 characters of `sha256sum` of the reader ID) to the setup gateway's `profiles/` folder. It holds `deviceId` (the file name without `.json`), `readerId` (exactly the **Reader ID** registered in the website), `readerSecret` (the website's one-time secret) and `linkKey` (the key loaded over USB) (both secrets 64 lowercase hex characters, written in the file itself), `backendUrl` (exactly the host config's `backend_url`) and `"activated": true`. A file with any other name or values is ignored without an error. The gateway reads profiles on every poll, so no restart is needed.
8. **Verify** (section 8), then tap a real card.
9. **Refresh the off-Pi private backup** (step 7 of the move) with the new reader's files: a mini's profile, or a big reader's controller folder, config, link-key and secret files, and unit file. A backup from before the addition can't bring this reader back.

## Moving the readers and gateway to the studio

The readers and the Pi were set up on RIT's network and point at the RIT website. When ARBOR moves to the studio's AWS site ([AWS-DEPLOYMENT.md](AWS-DEPLOYMENT.md)), three things change:

| What | At RIT | At the studio | Tool |
|---|---|---|---|
| The website the Pi talks to | `https://collaboratory.webdev.gccis.rit.edu` | The AWS site's **SiteUrl** | `deploy/reader/move_gateway.py` |
| How the mini finds the Pi | `arbor.device.rit.edu`, compiled into its firmware with a pinned certificate | A name or fixed address on the studio's network | `firmware/arbor_reader/tools/gateway_trust.py`, then a rebuild and USB flash |
| How the Pi finds the big reader | `nfc-reader.device.rit.edu` (RIT device DNS) | A fixed address on the studio's network | `move_gateway.py apply --reader-url` |

An AI agent can do all of the computer work. A person carries the hardware, plugs readers in by USB, sets up the studio router, and enters Wi-Fi passwords.

**Before the hardware leaves RIT**

- The team adds the SSH public key of whoever will do the move to the Pi (`~/.ssh/authorized_keys` for `orangepi`), and that person signs in as `orangepi` with their own key from a computer on RIT's network before the Pi is packed. If they can't test it there, the team hands over and tests a login at the Pi's own screen and keyboard instead. Without it nobody can get onto the Pi at the studio.
- The team also hands over the `orangepi` account's password privately and shows it working at the Pi's own screen and keyboard before packing, so there's a way in if the key doesn't work at the studio. Have a screen with an HDMI cable and a USB keyboard ready at the studio for that, or for setting up Wi-Fi.
- Make a private copy of the Pi's current setup (the host config, `gateway.key`, the reader profiles, each controller config and its secret file, and the files named by `tls_cert`, `tls_key` and `legacy_config` if present, each with its full path), so the RIT setup can be put back if needed.
- **Back up each reader's whole chip** over USB before anything changes, on the computer set up as in *The computer for the readers* below, into a private folder: `(mkdir -p -m 700 ~/arbor-reader-backups && cd ~/arbor-reader-backups && umask 077 && esptool --chip esp32 --port PORT read-flash 0 0x400000 big-pre-move.bin)`, or `--chip esp32c3` and `mini-pre-move.bin` for the mini (the brackets keep you in `firmware/arbor_reader` for the flashing that follows), and keep the files private and labeled: they hold RIT's Wi-Fi password and the link keys, and they're the only way to put a reader back exactly as it was. Then flash the big reader with the released 1.9.1 image ([§5](#flash-over-usb); Wi-Fi and the link key are kept): it last reported 1.9.0, and step 2's `provision.py` is written for 1.9.1.
- **Guided reader setup on the Pi:** the Pi's installed setup code dates from October 30, 2026, before the website's **Add reader** flow supported minis on firmware 1.9.1. Before handing over, the team copies this release's `deploy/reader` files over the installed ones (keeping the private host config, `profiles/` and key files), restarts `arbor-reader-network` and `arbor-reader-setup`, and confirms a 1.9.1 mini goes all the way through **Add reader** and records a tap (the mini has been offline since November 19, so first power it up on RIT's Wi-Fi and check its `/api/status` shows `pn532.ready`, `direct_gateway.clock_ready` and recent signed replies; if it can't be brought back at RIT, keep the matching backups and do this test on the AWS site after the move), before stopping the RIT app for the final export (guided setup needs a running site; if the export is already done, check it on the AWS site after the move instead). If they test with the working mini, the new pairing switches off its old reader ID on the RIT site, so afterwards they check the old ID under **Reader access → Readers** and switch it off if it's still on, move its old profile (if still in `profiles/`) out to private storage, and then replace both that mini's pre-move chip backup and the Pi's private setup copy, together, so the rollback matches the site. Seeing the mini listed isn't enough: the list shows a board before its firmware is read, and the old code refuses 1.9.1 only when pairing starts. Until that's confirmed, add minis by hand ([§7](#7-adding-another-reader), *Manual setup with firmware 1.9.1*).
- Pack the Pi with its storage card, its 5 V / 3 A USB-C power supply, an Ethernet cable, both readers, and data-capable USB cables (USB-C for the mini, micro-USB for the big reader).

**The computer for the readers**

A Mac or Linux computer (or an AI agent on one) with the unzipped source package, Python 3.10 or later and OpenSSL. Check with `python3 --version`: a Mac's built-in `python3` is 3.9, too old for esptool 5 (pip then stops with "No matching distribution found for esptool"), so install a current Python from python.org or with `brew install python` and make the environment with it, for example `python3.12 -m venv ~/arbor-tools`. Make a Python virtual environment and install the two tools: `python3 -m venv ~/arbor-tools && . ~/arbor-tools/bin/activate && pip install pyserial "esptool>=5,<6"` (keep the quotes; without them the shell reads `<6` as a file). Run `. ~/arbor-tools/bin/activate` again in each new terminal. For the mini's rebuild (step 5), also install Arduino CLI, then `arduino-cli config init`, `arduino-cli config add board_manager.additional_urls https://espressif.github.io/arduino-esp32/package_esp32_index.json`, `arduino-cli core update-index`, and the core and libraries listed in [§5](#build). Work from `firmware/arbor_reader`. To find a reader's port, unplug and replug it and see which port appears; if none does, try another cable. Close any serial monitor before flashing or setting Wi-Fi. On Linux, a "permission denied" on the port means your user needs serial-port access (the `dialout` group).

**Before you start**

- The AWS site is up ([AWS-DEPLOYMENT.md §2](AWS-DEPLOYMENT.md#2-set-up-with-an-ai-agent-recommended)), with the administrator account made.
- **Readers and the database.** If the RIT records were moved to AWS (`DatabaseSetup` `restore` with the card key), the readers, their secrets and enrolled cards come along and keep working. With a fresh database, each reader is added again in the website (step 4) and cards are enrolled again; `move_gateway.py check` tells you which readers the site doesn't know.
- **The studio router** can give fixed addresses (DHCP reservations, set by each device's MAC address, which the router's client list shows). Use the big reader's **IP address**, not a name your router makes up (such as `nfc-reader.lan`): its admin page answers only to its IP, `<hostname>`, `<hostname>.local` and `<hostname>.device.rit.edu`.
- **Wi-Fi the readers can join:** a 2.4 GHz network with a password (WPA/WPA2-Personal). 5 GHz-only networks, guest networks with a sign-in page and logins that ask for a username don't work ([§5](#wi-fi-and-hostname)). Have the network name and password ready; the person types the password, never the agent.
- **One network for all three.** The readers and the Pi must be on the same network, without guest or client isolation: the Pi calls the big reader, and the mini calls the Pi on port 18443.
- **Internet access:** the Pi needs outbound HTTPS to the AWS site; the readers need the internet time servers (`time.cloudflare.com`, `pool.ntp.org`, `time.google.com`), and the mini won't poll until it has the time. Nothing needs to reach the studio from outside.

**Steps**

1. **Pi on the studio network.** Connect it by Ethernet (best; it takes an address automatically). For Wi-Fi instead, at the Pi's own keyboard and screen run `sudo nmcli --ask dev wifi connect "<network>"`. Find its address in the router's client list (named `arbor` or by its MAC), give it a DHCP reservation, and sign in with `ssh orangepi@<Pi address>` using the key the team authorized before the move. Check from the Pi that the AWS site answers: `curl -sS https://SITE/api/health` shows `"status":"ok"`.
2. **Readers on the studio Wi-Fi.** At the studio, plug each reader into a computer by USB and set its Wi-Fi from the `firmware/arbor_reader` folder with `python3 provision.py --port PORT --ssid "<studio network>"` ([§5](#wi-fi-and-hostname)). The person types the password at the prompt; an agent asks them for the network name and walks them through it, and never sees the password. Each reader prints its new address (`RESULT_IP=`). In the router, give the big reader a DHCP reservation at that address; step 4 needs it. The mini can't reach the Pi yet; step 5 fixes that. A timeout usually means the wrong port, a serial monitor still open, or a power-only cable: check those and run it again. If the big reader still times out, it may still be on 1.9.0: back it up and flash 1.9.1 first.
3. **Gateway key for the AWS site.** Copy `deploy/reader/move_gateway.py` from the source package to the Pi, into the folder that holds `setup_agent.py` (`systemctl --user cat arbor-reader-setup` shows it). From that folder, with that installation's Python:

   ```sh
   PY=../venv/bin/python
   $PY move_gateway.py plan --to https://SITE
   $PY move_gateway.py gateway-key --out ~/gateway-entry.json
   ```

   Copy `gateway-entry.json` privately (for example with `scp` over the studio network) to the computer that runs the AWS tool, and from the package folder that deployed the site run `AWS_PROFILE=arbor-agent npm run aws -- secret ACCESS_SETUP_GATEWAYS_JSON < gateway-entry.json` (in a freshly unzipped folder, first copy in the saved `.local/aws/settings.json`, or run `AWS_PROFILE=arbor-agent npm run aws -- settings` to recover it from the running site). (In Windows PowerShell, which has no `< file`: run `$env:AWS_PROFILE='arbor-agent'`, then `npm run aws -- secret ACCESS_SETUP_GATEWAYS_JSON`, open `gateway-entry.json` in Notepad and paste its one line at the hidden prompt.) (the profile from [AWS-DEPLOYMENT.md §2](AWS-DEPLOYMENT.md#give-the-agent-limited-access); if that access key was deleted after setup, the AWS administrator makes a new one for this job and deletes it after the readers are signed off). That replaces the site's whole gateway list, which is right for the one Pi; with more than one gateway, put all their entries in one list. If the upload or the app restart fails, run it again with the same file; don't run `gateway-key` again, because that makes a new key. Delete the file on both computers once step 4's check passes.
4. **Check, then move the Pi to the AWS site.** In a new terminal on the Pi, first `cd` back to the folder that holds `setup_agent.py` and set `PY=../venv/bin/python` again. Run `$PY move_gateway.py check --to https://SITE` to see which readers the site doesn't know yet. On a fresh database, add them as below, run `check` again, and go on to `apply` only when the gateway and every reader pass.

   For each reader it says the site doesn't know (a fresh database): first make sure what it belongs to exists: a machine is added in the website under **Equipment**, a room in the database ([AWS-DEPLOYMENT.md §7](AWS-DEPLOYMENT.md#new-studio-database); there's no website screen for rooms), and the `Collaboratory` building is already there; then add the reader (**Reader access → Readers → Add reader → Advanced manual setup**, same building, room or machine; in **Reader ID** type the reader's old ID, the name after `reader` in `check`'s output, such as `arbor-pi-01-prod`, and fill in **Reader name** and **Reason for change**), save the secret it shows once into a one-line file on the Pi, then set the three values and run the command, for example:

   ```sh
   READER_CONFIG=/home/orangepi/arbor-class-demo-20261027/controller.json   # the profile or controller file from plan
   READER_ID=arbor-pi-01-prod
   SECRET_FILE=~/new-reader.secret
   $PY move_gateway.py reader --config "$READER_CONFIG" --id "$READER_ID" --secret-file "$SECRET_FILE" --to https://SITE
   ```

   Then delete the secret file.

   If `check` names a reader you no longer have (including one marked *setup not finished*), move its `profiles/usb-….json` file out of the `profiles` folder instead of adding or switching it on.

   Before `apply`, match an `ok` line to every reader you're moving: `check` skips profiles that point at another site, and stopped, disabled controllers. If one is missing, find its config in `plan`'s output and check the controller's service, or the profile's `backendUrl`.

   If a reader says *switched off in the website*, switch it on under **Reader access → Readers**. With the moved RIT records, a reader the site doesn't know means the card key or that reader's secret didn't come across; sort that out rather than adding the reader again. A passing check proves the site accepts the Pi and each reader; the readers themselves are checked in step 6.

   Then apply, with the big reader's controller config path from `plan` and its reserved studio address, inside single quotes, for example `$PY move_gateway.py apply --to https://SITE --reader-url '/home/orangepi/arbor-class-demo-20261027/controller.json=http://192.168.1.31'`. It backs up each file, switches everything at once and runs the check again. If it ends with *Did not come back up*, the files are already switched, so running `apply` again only says there's nothing to change: read the named service's error with `journalctl --user -u <service> -n 50`, fix it, start it with `systemctl --user start <service>`, and confirm `systemctl --user is-active <service>` says `active` before going on. Look at the files `plan` listed under "check by hand"; most are old backups.
5. **Mini reader: new gateway name and certificate.** Keep the studio build (the `--out` folder), the new `direct_trust.h` and `server.crt` with the studio's private files when you're done: every mini you add later needs that same build. Follow [Changing the gateway's name or certificate](../firmware/arbor_reader/README.md#changing-the-gateways-name-or-certificate): make the certificate on the Pi, write the firmware header, build, back up and flash the mini by USB (its Wi-Fi from step 2 is kept), then switch the Pi's gateway to the new certificate. Do the flash and the Pi switch together; in between, the mini blinks yellow.

   *Stopgap without a rebuild:* if the studio router can answer `arbor.device.rit.edu` with the Pi's address (a local DNS entry), the current firmware should keep working, since its certificate names that host and the Pi keeps serving the same certificate. This hasn't been tried, and the mini hasn't reported in since its 1.9.1 flash on November 19, so check it first. Plan the rebuild anyway.
6. **Verify.** Wait at least 45 seconds after the last `move_gateway.py` command: its check also counts as a visit, so the website can show a reader online even when the reader itself isn't. Then go through the table below (on a fresh database, leave the *Allowed card* row for step 7), using each reader's studio IP address (`http://<address>/api/status`) and the AWS site's **Reader access** page. Power each reader off and on once and check it rejoins the Wi-Fi. `reader_admin.py identify` works only for the big reader (its controller config); for the mini, check `direct_gateway` in its `/api/status`.
7. **Cards.** With the moved RIT records, members' cards keep working. With a fresh database, members first need accounts and cards enrolled. Either way, a tap is allowed only for a member who meets that reader's rules: an active membership or pass, the current waivers and policies signed, and any training or booking the reader needs. Enroll each card that isn't assigned yet, once (on either reader): **Reader access → Member cards**, find the member, choose the reader, select **Start card scan** and tap the card, fill in the label and reason, and select **Assign card**. A card that's already assigned can't be assigned again; go straight to testing. Then tap an eligible member's card on each reader and check that a new **Allowed** entry for that reader appears in **Reader access → Tap history**, for both kinds of database.

   Once taps work, make a new private copy of the Pi's setup and keep it off the Pi: the host config, `gateway.key`, `profiles/`, the studio `server.key` and `server.crt`, each controller's folder (`wifi_controller.py` and its config) plus the files its config names in `reader_link_key_file` and `backend_reader_secret_file`, wherever they are, and the `arbor-*.service` files in `~/.config/systemd/user`. The pre-move copy points at RIT and can't rebuild the studio setup.

To undo the whole move: if a team member stopped the RIT app for the final export, they start it again (`docker start` with the container name they noted), remove the pause file with `rm /srv/arbor-full/auto-deploy/PAUSED` so RIT's daily backups and releases carry on, and check `/api/health`. Then write each reader's own pre-move backup back over USB (big reader: `esptool --chip esp32 --port PORT write-flash 0 ~/arbor-reader-backups/big-pre-move.bin`; mini: `esptool --chip esp32c3 --port PORT write-flash 0 ~/arbor-reader-backups/mini-pre-move.bin`), stop the affected services on the Pi, put back the **pre-move** private copy of its setup (the one made before the hardware left RIT, not the one from step 7), and start the services again. The Pi and readers need RIT's network again, and the RIT site must still be running, so this works only before December 12, 2026. Taps made at the studio stay in AWS. To undo a single step, `move_gateway.py` keeps a `.before-move-<time>` backup of each file it changed, and the firmware README explains the certificate rollback. Rolling the mini back to the released image only works at the studio with the stopgap DNS entry above.

## 8. Verification

| Check | How | Expected |
|---|---|---|
| Reader is alive | Open `http://<reader address>/` or `/api/status` from the same network (at RIT, `http://<hostname>.device.rit.edu/` from campus) | Admin page; `"pn532": {"ready": true}` |
| Reader identifies (big reader) | On the Pi, in the folder that holds `wifi_controller.py` (copy `firmware/arbor_reader/controller/reader_admin.py` there first): `python3 reader_admin.py --config <controller config> identify` | LEDs chase for 10 s |
| Pi services | `systemctl --user status arbor-reader-network arbor-reader-setup arbor-classic-demo-wifi` | `active (running)` |
| Pi sees the reader | Controller status file / `profiles/usb-*.status` | `"esp32": {"state": "ready"}`, `"backendReachable": true` |
| Backend sees the reader | Website → **Reader access → Readers**, and each reader's health | *Working* (mini) or *Online* (big), heard from within 45 s. The mini shows *Online* too if the Pi still runs its October 30 setup code (the team didn't update it before packing). Firmware 1.9.1 minis and `wifi_controller.py` don't report a version here, so the firmware shows as —. For the big reader, *Online* only means the Pi is talking to the website; check the controller status file above to confirm the Pi reaches the reader |
| Idle state | Look at the reader | Red steady |
| Allowed card | Tap a card belonging to an active member allowed on that machine | Red blink, then green for up to 2 s; the tap appears under Recent taps |
| Denied card | Tap an unenrolled card, or one whose membership has expired | Red flashes, no green, no check-in |
| Fault handling | Stop the Pi service briefly | Yellow blinking within about 3 s; red again after restart; no green without a new tap |

## 9. Troubleshooting

| Symptom | Likely cause | What to do |
|---|---|---|
| Yellow blinking | No Wi-Fi, no heartbeat from the Pi, PN532 down, or an update uploading | Check the reader's `/api/status` (`pn532.fault`, `pn532.needs_power_cycle`, `wifi_*`; on the mini also `direct_gateway.reason`), then the Pi service and its status file |
| `needs_power_cycle` or the PN532 stays down | PN532 holding the clock line low | Unplug the reader for 5 seconds. With the reset wire fitted it should clear itself |
| `no_power`, `sda_open`, `scl_open` or `i2c_open` | A loose or wrong wire (1.9.1 names it) | Check that wire and the S1/S2 switches |
| Controller log shows `"readerConnected": false` with `"reason": "URLError"` (or `TimeoutError`); in its status file, `esp32` has `"state": "error"` and `reason` is the same | The Pi can't find or reach the address in the controller's `reader_url`: at RIT the reader is offline or its registration lapsed; at the studio it still names `device.rit.edu`, or the reserved IP is wrong, or the reader is off the Wi-Fi | At the studio, set `reader_url` to the reader's IP: from the setup code folder, `../venv/bin/python move_gateway.py apply --to https://SITE --reader-url '/home/orangepi/arbor-class-demo-20261027/controller.json=http://192.168.1.31'` (with the controller config's real path and the reader's reserved address); at RIT, power the reader and check its registration |
| Repeated restarts (`crash`, `other_watchdog`) and weak signal | Poor Wi-Fi at the mounting spot | Move the reader or add coverage; check `wifi_disconnects` and `wifi_last_disconnect_reason` in `/api/status` |
| Reader refuses commands with 401 | It has latched to protocol 2 and the tool sent protocol 1 | Use the 1.9 `wifi_controller.py` / `reader_admin.py` |
| Website Add reader says "This reader needs compatible firmware before automatic setup is available." (code `unsupported_firmware`) | Not a mini running `1.7.1-c3-*` or `1.9.1` (big readers are always manual), or the mini is on 1.9.1 but the Pi still runs its October 30 setup code | Flash 1.9.1 to a mini, or use the manual setup (section 7). If the mini already runs 1.9.1, update the Pi's setup code (§6, *Rebuilding it at the studio*, in place) or use the manual setup |
| Add reader ends with "The connection checks did not pass. The reader has not been enabled." | The mini didn't pass one of the final checks: it never reached the Pi's gateway in time (at the studio it runs the released image instead of the studio build, it has no network time yet, or the Pi serves a different certificate), its card reader chip wasn't ready, or its first report to the website failed | Check `direct_gateway` in the mini's `/api/status`. If signed replies are arriving, check `pn532.ready` there. During pairing, `direct_gateway.reason` can show `backend_unavailable` simply because the new reader is kept switched off until it passes, so check the setup job and the Pi's logs first. After a failed job, `move_gateway.py check` tests the profiles installed now, which may be the previous pairing. The Pi's `arbor-reader-setup` log (`journalctl --user -u arbor-reader-setup -n 50`) covers discovery and setup-job problems (`gateway_unavailable` or `setupFault` lines). If they aren't, check the mini's network time and that it can reach the Pi, and that it runs the studio build (step 5 of the move). Fix that, then run **Add reader** again |
| Mini can't reach the gateway | Port 18443 blocked, the Pi serves a certificate the mini's firmware doesn't trust, or the gateway name in the firmware doesn't resolve to the Pi (off RIT's network, `arbor.device.rit.edu` doesn't resolve) | Check `arbor-reader-network` is running; compare `python3 tools/gateway_trust.py show` with the Pi's certificate; see [Moving the readers and gateway to the studio](#moving-the-readers-and-gateway-to-the-studio) |
| `move_gateway.py check`: *doesn't know this gateway key* / *website refused this reader's ID or secret* | The AWS site lacks the gateway entry; or, for a reader, a fresh database doesn't have it yet, or moved records arrived without it or without the card key | Check the Pi's clock first (`timedatectl`). Then save the entry from the package folder that deployed the site: `AWS_PROFILE=arbor-agent npm run aws -- secret ACCESS_SETUP_GATEWAYS_JSON < gateway-entry.json`. If that file was already deleted, make a new one with `gateway-key` (it replaces the Pi's key), upload it (on Windows, as in step 3), restart `arbor-reader-setup` if the Pi already points at AWS, and run `check`; once it passes, replace `gateway.key` in the off-Pi private backup with the new one, then delete both copies of `gateway-entry.json`. Fresh database: add the reader again in the website. Moved records: check the reader is listed and the card key was copied before adding anything |
| `move_gateway.py check`: *the website answered HTTP 500* for a reader, on moved records | Usually the AWS site doesn't have the original RIT card key, so it can't read the reader's stored secret | Check the app logs (`AWS_PROFILE=arbor-agent npm run aws -- server logs 200`) and that the card key was copied from RIT ([AWS-DEPLOYMENT.md §7](AWS-DEPLOYMENT.md#moving-the-existing-records-from-the-rit-server)) before changing any reader's credentials. For a refused ID or secret, check the Pi's clock first (`timedatectl`): more than 15 seconds off is refused too |
| `move_gateway.py check`: *kept refusing the check as a repeat of the Pi's own poll (HTTP 409)* | The check retries a collision with the Pi's setup service by itself, so a lasting one means the Pi's clock went backwards | Check `timedatectl` shows the clock synchronized, wait a minute and run `check` again |
| Writing to the serial port reboots the big reader | DTR/RTS auto-reset on the ESP32 dev board | Expected. Use USB as power only in normal operation |
| Flashed image doesn't run | Board is booting the other OTA slot | Erase `otadata` (`0xe000`, `0x2000`) and flash again |

## 10. Known gaps

- **No actuator design or test** (section 4).
- **Website setup for 1.9.1 minis is untested on hardware; big readers are manual** (section 7).
- **The 1.7.1-c3-checkin source is lost.** The only copy is a full-flash backup the team keeps privately, because it also holds that reader's Wi-Fi password and link key. It isn't needed for 1.9.1; ask the team before December 12, 2026 if you want it.
- **Some Pi code isn't in any repository:** `reader-watch` and `/opt/arbor-console`. Copy them off the Pi before it is reimaged.
- **No recorded resistor values, wiring photos or physical bill of materials** beyond the part numbers above.
- **No acceptance proof files in the repository.** Four proof JSON files are on the Pi (`~/arbor-mini-setup-20261028/*/backup-proof.json`, `~/arbor-reader-setup-20261030/state/*/backup-proof.json`, `~/arbor-reader-ingest/direct-identity-proof.json`); the October reboot-trial files weren't found.
- **Both readers are offline** as of November 23 (section 1).
- **Over-the-air updates and the manual setup in §7 haven't been run on real hardware.**
- **The move to the studio hasn't been done on hardware.** On November 28, 2026, `move_gateway.py plan` and `check` ran read-only on the real Pi against a test AWS site, and signed reader and gateway messages from the Pi were accepted there and recorded (a tap showed in the site's tap history). The mini firmware was built with a new test certificate, but no reader has been reflashed with one.
- **The mini's certificate is dated to expire on October 16, 2027.** The 1.9.1 firmware most likely ignores the date (its TLS library is built without date checks), but that hasn't been tried; replace the certificate before then ([firmware README](../firmware/arbor_reader/README.md#changing-the-gateways-name-or-certificate)).
