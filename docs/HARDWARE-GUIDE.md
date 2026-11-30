# ARBOR Hardware Guide

**For:** whoever maintains the NFC readers and the Orange Pi gateway  
**Prepared by:** Team ARBOR · RIT Senior Development Project  
**Describes:** reader firmware 1.9.1 (`firmware/arbor_reader/`), the big-reader controller in `firmware/arbor_reader/controller/`, the gateway tools in `deploy/reader/`, and the installed hardware

What the backend expects from readers (request signing, heartbeats, reader setup API) is in the [Backend Guide](BACKEND-GUIDE.md#6-readers-and-the-orange-pi-gateway).

## Contents

- [Setting up with an AI agent](#setting-up-with-an-ai-agent) (recommended)
1. [System overview](#1-system-overview)
2. [Parts list](#2-parts-list)
3. [Wiring](#3-wiring)
4. [Tested on the real reader](#4-tested-on-the-real-reader)
5. [Reader firmware](#5-reader-firmware)
6. [Orange Pi gateway](#6-orange-pi-gateway)
7. [Adding another reader](#7-adding-another-reader)
   - [Moving the readers and gateway to the studio](#moving-the-readers-and-gateway-to-the-studio)
8. [Verification](#8-verification)
9. [Troubleshooting](#9-troubleshooting)

## Setting up with an AI agent

We recommend doing reader setup with an AI coding agent (Claude Code, Codex, Cursor or similar). Most of the work is command-line steps: finding the USB port, backing up the chip, flashing, setting Wi-Fi, making keys, writing the Pi's configuration and running the checks. A person does the physical parts and anything that needs an account.

| A person | The agent |
|---|---|
| Wires the reader ([§3](#3-wiring)) and plugs it into the agent's computer by USB | Finds the port, checks it's the right chip, backs up the whole chip, flashes 1.9.1 and checks the image against `SHA256SUMS` ([§5](#5-reader-firmware)) |
| Gives the reader a fixed address: a DHCP reservation on the studio router (at RIT, a device registration), by the MAC address the agent reads from the chip. Tells the agent the Wi-Fi network's name | Sets the hostname, and walks the person through the Wi-Fi password: they type it at `provision.py`'s prompt, or save it in a private file for `--password-file` |
| Creates the reader in the website (Reader access → Readers → Add reader → *Advanced manual setup*) and saves the backend secret in a file | Generates the link key, loads it over USB, and writes the Pi's controller config and service ([§7](#7-adding-another-reader)). The person sets up the agent's SSH access to the Pi |
| Taps cards and watches the LEDs | Runs the checks in [§8](#8-verification) and reads the statuses back |

A prompt to start with:

> Read AGENTS.md and docs/HARDWARE-GUIDE.md, including "Instructions for agents". A big reader is plugged into this computer by USB. Back it up, flash firmware 1.9.1 and set it up as a new reader following §7. Tell me each step you need me to do. Never show Wi-Fi passwords or keys.

Go one step at a time and check each result before the next.

### Instructions for agents

These apply when the person asks you to set up or repair a reader or the gateway. They're the hardware exception to "never connect to the Orange Pi" in [GET-STARTED.md §7](GET-STARTED.md#7-instructions-for-agents).

- **Back up before writing.** Read the whole chip first (`esptool read-flash`) into `.local/hardware/`, which git ignores, and tell the person where it is. It holds the Wi-Fi password and link key.
- **Check the port first.** Run `esptool --port PORT chip-id` and confirm the chip is an ESP32 before writing anything.
- **Use the released images** in `firmware/arbor_reader/dist/1.9.1/` and check them against `SHA256SUMS`. Build from source only if the person asks, with the exact versions in §5.
- **Never print or commit secrets.** Wi-Fi passwords, link keys and reader secrets go into owner-only files (`chmod 600`), never on a command line, in the chat or in git.
- **Wi-Fi: walk the person through it.** Ask for the exact network name and confirm it's 2.4 GHz with a password (§5, "Which networks work"); never assume RIT's networks (`IoT`, `RIT-WiFi`). Then either give them `python3 provision.py --port PORT --ssid "<network>"` to run in their own terminal, where they type the password at the prompt, or, if they'd rather you run it, have them save the password in a one-line file (`chmod 600`) and run it with `--password-file <file>`. Never ask for the password in the chat. Offer to delete the file afterwards, and report the `RESULT_IP=` address.
- **Moving to the studio:** follow [Moving the readers and gateway to the studio](#moving-the-readers-and-gateway-to-the-studio). Run `move_gateway.py plan` and `check` before `apply`, and stop with the person if `check` fails.
- **On the Orange Pi,** change only what the task needs.
- **Ask before** updating a reader over the air, or changing a running reader's link key.
- **Report only what you saw:** the card was read, the Pi answered, the website allowed it. A card being read doesn't mean the website allowed it.

## 1. System overview

Each reader is an ESP32 development board with a PN532 NFC module and three LEDs. One Orange Pi gateway sits between the readers and the website.

| Device | Hardware | Website name | Network name | Firmware |
|---|---|---|---|---|
| Big reader | ESP32 (ESP-WROOM-32) dev board + PN532 | Collaboratory Building Check-in — Big ESP32 (`arbor-pi-01-prod`) | `nfc-reader.device.rit.edu` | 1.9.1 |
| Gateway | Orange Pi 4 Pro | — | `arbor.device.rit.edu` (129.21.29.18) | Orange Pi 1.0.6 Bookworm, kernel 5.15 |

The team also built an ESP32-C3 "mini" reader for development. Its firmware is in the same source tree; it isn't part of the studio setup.

```mermaid
flowchart TB
    subgraph Reader
      B[ESP32 + PN532]
    end
    subgraph Orange Pi gateway
      C[wifi_controller.py]
    end
    C -->|HTTP, HMAC-signed<br/>/api/controller/*| B
    C -->|HMAC-signed| API[ARBOR backend<br/>/api/devices/decision]
```

- **The Pi calls the reader.** The Pi's controller (`wifi_controller.py`, one copy per reader) calls the reader over Wi-Fi, reads its signed state about five times a second, sends a heartbeat every second, forwards taps to the backend, and sends the decision back.
- **The reader never decides.** It has no allowlist. Every tap goes to the backend, which checks membership, waiver, training and reservation rules. The reader only shows the result on its LEDs.
- Each link uses its own 32-byte key. Reader ↔ Pi traffic is signed with the reader's link key, and card UIDs are sealed to it; Pi ↔ backend traffic is signed with the reader's backend secret.

### Current state

<!-- BIG-READER-STATE -->

## 2. Parts list

Photos are the sellers' product images from the team's Amazon orders.

### Reader parts

| | Part | Details |
|---|---|---|
| <img src="assets/hardware/parts/esp32-devkit.jpg" width="220" alt="ESP32 ESP-WROOM-32 30-pin development board"> | **ESP32 development board, ESP-WROOM-32, 30-pin** | [Amazon B07WCG1PLV](https://www.amazon.com/dp/B07WCG1PLV). Silkscreen "ESP32 DEVKITV1"; the firmware reports the chip as ESP32-D0WD-V3. Dual-core, Wi-Fi and Bluetooth, micro-USB for power and programming, 52 × 29 mm |
| <img src="assets/hardware/parts/pn532-v3.jpg" width="220" alt="PN532 V3 module with card and key fob"> | **AITRIP PN532 NFC module V3** | [Amazon B09BTH8GGJ](https://www.amazon.com/dp/B09BTH8GGJ), pack of 2, each with a white S50 card, a key fob, headers and jumper wires. Supports I²C, SPI and HSU (set by switches S1/S2); on-board level shifter. Reads MIFARE Classic 1k/4k, Ultralight, DESFire and other ISO 14443 cards |
| <img src="assets/hardware/parts/prewired-led.jpg" width="220" alt="Pre-wired micro LED"> | **Evemodel pre-wired 0603 SMD LEDs** (status lights) | [Amazon B091BTV34C](https://www.amazon.com/dp/B091BTV34C), 240 pieces in 8 colors. Forward voltage 3 V, 15 mA typical, 20 mA max, 20 cm wires. **Gold wire is the anode (+), silver is the cathode (−).** One red, one yellow, one green per reader |
| | **100 Ω resistors** | One per LED, three per reader, in series between the GPIO pin and the LED |
| | Jumper wires | Included with the PN532 kit |
| | USB cable | Data-capable micro-USB cable. Charge-only cables won't flash |
| | Case | 3D-printed. Printable files and a parts list are in [`hardware/case/`](../hardware/case/README.md) (V25 base with V30 lid, and an earlier side-by-side case) |

Keep USB as power only in normal use: opening the reader's serial port resets the board.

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

**Set the PN532 to I²C mode: switch S1 ON, S2 OFF.** Power it from **3V3**. The bus runs at 100 kHz to address `0x24`. Leave SCK, MISO, MOSI, SS, IRQ and RSTO unconnected.

| Signal | ESP32 pin |
|---|---|
| PN532 VCC | 3V3 |
| PN532 GND | GND |
| PN532 SDA | GPIO 17 |
| PN532 SCL | GPIO 22 |
| PN532 RSTPDN (reset) | GPIO 19 |
| Red LED | GPIO 25 |
| Yellow LED | GPIO 26 |
| Green LED | GPIO 27 |

LEDs are active-high: GPIO → 100 Ω resistor → LED anode (gold wire) → LED cathode (silver wire) → GND. These assignments are in `firmware/arbor_reader/board_profile.h`; the build picks them automatically from the chip type.

![Reader wiring](assets/hardware/wiring-big.svg)

### Notes

- **SDA is GPIO 17, not the usual GPIO 21.** GPIO 21 measured LOW on this board.
- **Reset wire (RSTPDN).** A PN532 that holds the clock line low can only be cleared by a reset or by cutting its power. The firmware drives this pin open-drain and pulls it low for 50 ms when needed. On the V3 board, check with a meter which header pin actually reaches RSTPDN; the pin labeled `RSTO` may be the chip's reset *output*. Prove the wire with the reset self-test in the [firmware README](../firmware/arbor_reader/README.md) before relying on it.
- **Keep the PN532 on 3V3.** On 5 V, releasing reset caused a current surge that dropped the board off USB and rebooted it.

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

## 4. Tested on the real reader

<!-- BIG-READER-TEST-RESULTS -->

## 5. Reader firmware

One source tree, `firmware/arbor_reader/`, builds the reader. Full details are in [`firmware/arbor_reader/README.md`](../firmware/arbor_reader/README.md); this section is the short version.

| | |
|---|---|
| Arduino board (FQBN) | `esp32:esp32:esp32` |
| Default hostname | `nfc-reader` |
| Released image | `dist/1.9.1/arbor-reader-1.9.1-big.bin` |

The prebuilt 1.9.1 images, bootloader and partition table are committed in `firmware/arbor_reader/dist/1.9.1/` with a `SHA256SUMS` file.

### Build

```sh
arduino-cli core install esp32:esp32@3.3.12
arduino-cli lib install "ArduinoJson@7.4.3" "Adafruit PN532@1.3.4"
cd firmware/arbor_reader
python3 tools/embed_web.py
python3 tools/build.py
```

Run `embed_web.py` only after editing `web/index.html`; `build.py` builds the images into `dist/<version>/`.

Use exactly these versions. Host-side tests: `python3 tools/test_firmware.py` (needs ArduinoJson 7 sources), `python3 tools/test_provision.py`, `node tools/test_admin_ui.cjs`, `python3 controller/test_wifi_controller.py`. `npm run verify` doesn't run these.

### Flash over USB

USB flashing writes only the application and keeps saved Wi-Fi and the link key. **Back up the whole chip first** and keep the backup private: it contains the Wi-Fi password and link key. The first line makes the backup:

```sh
(umask 077; esptool --chip esp32 --port PORT read-flash 0 0x400000 reader-backup.bin)
esptool --chip esp32 --port PORT erase-region 0xe000 0x2000
esptool --chip esp32 --port PORT write-flash 0x10000 dist/1.9.1/arbor-reader-1.9.1-big.bin
```

- `PORT` is `/dev/cu.usbserial-0001` on a Mac; `/dev/ttyUSB0` or `/dev/serial/by-id/...` on Linux.
- Erasing `0xe000` (otadata) makes the board boot the slot you just wrote. Skip it and a reader that once took an over-the-air update may keep running the old image.
- A board that has never run ARBOR firmware also needs the bootloader and partition table, once: `esptool --chip esp32 --port PORT write-flash 0x1000 dist/1.9.1/big-bootloader.bin 0x8000 dist/1.9.1/big-partitions.bin 0x10000 dist/1.9.1/arbor-reader-1.9.1-big.bin`.
- Check the images first, from `firmware/arbor_reader`: `(cd dist/1.9.1 && sha256sum -c SHA256SUMS)`, or on a Mac `(cd dist/1.9.1 && shasum -a 256 -c SHA256SUMS)`. The brackets keep you in `firmware/arbor_reader`, where the flash and `provision.py` commands are run.
- These commands are for esptool 5 (`pip install esptool`). esptool 4 spells them with underscores: `read_flash`, `erase_region`, `write_flash`.
- Wait about 5 seconds after flashing before opening the serial port.

### Wi-Fi and hostname

The first form asks for the password; the second reads it from an owner-only file; the third only sets the hostname:

```sh
python3 provision.py --port PORT --ssid "Studio Wi-Fi"
python3 provision.py --port PORT --ssid "Studio Wi-Fi" --password-file wifi.txt
python3 provision.py --port PORT --skip-wifi --hostname nfc-reader-2
```

- **Which networks work:** 2.4 GHz with a password (WPA/WPA2-Personal), or an open network. The ESP32 can't use 5 GHz, a sign-in page (common on guest networks) or a login that asks for a username. A router that shows 2.4 and 5 GHz under one name is fine.
- `--ssid` is the network's exact name, capitals and spaces included. There's no default.
- New Wi-Fi details are saved only if they connect; otherwise the reader keeps the old network and retries every 30 seconds, and `provision.py` stops with `WIFI_FAILED`: check the name and password and run it again. On success it prints `RESULT_IP=` with its address. For an open network, press Enter at the password prompt.
- **At RIT,** the hostname must match the reader's RIT device registration (by MAC address), so that `<hostname>.device.rit.edu` resolves and the admin page accepts the name. Elsewhere any name works; use the IP address to reach the admin page, or set `--domain` to your network's local suffix.

### Over-the-air updates (from the Pi)

```sh
python3 reader_admin.py --config wifi-controller.json ota arbor-reader-1.9.1-big.bin
```

The reader checks the signature, board, chip and checksum, restarts into the new image, and keeps it only if the Pi talks to it within 5 minutes; otherwise it rolls back. Copy `reader_admin.py` (from `firmware/arbor_reader/controller/`) and the image into the Pi folder that holds `wifi_controller.py`, and use the config path that `systemctl --user cat` shows for that reader's controller service. Other commands: `state`, `identify`, `restart`, `maintenance <minutes>`.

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

### What runs on it

| Service | Kind | Runs | Source |
|---|---|---|---|
| `arbor-classic-demo-wifi` | user | `~/arbor-class-demo-20261027/wifi_controller.py`: the reader's controller | `firmware/arbor_reader/controller/wifi_controller.py` |
| `arbor-reader-watch` | user | `~/reader-watch/reader_watch.py`: logs the reader's status every few seconds | On the Pi only |
| `arbor-console-sampler` | user | `/opt/arbor-console` `gateway_console.sampler` | On the Pi only |
| `arbor-connectivity` | system | `/opt/arbor-gateway/gateway.py` as user `arbor-gateway` | Early gateway; see `hardware/orange-pi-image/` |
| `arbor-reader-bridge` | system | `gateway.reader_bridge`, config in `/etc/arbor-gateway/` | Early gateway |
| `arbor-console` | system | Weston kiosk on the Pi's display | Early gateway |
| `arbor-reader-network`, `arbor-reader-setup`, `arbor-c3-direct`, `arbor-c3-reader` | user | Services for the development mini reader | Not part of the studio setup. `arbor-c3-*` are already disabled; the other two are switched off in step 2 of the move |

- None of the folders on the Pi record a git commit. Versions are known only from the dated folder names.
- `reader-watch` and `/opt/arbor-console` exist only on the Pi. Copy both off the Pi before it is ever reimaged.
- `hardware/orange-pi-image/` holds the team's Orange Pi image build (`arborctl`, kiosk, Tailscale remote access). **The Pi in service was not built from it**: it runs Orange Pi 1.0.6 Bookworm with kernel 5.15, and `arborctl` is not installed.
- Private files on the Pi (never copy them into a repository or archive): `classic-reader-link.key`, `reader-link.key`, `backend.secret`, `prod-backend.secret`, and any other file a controller config names in `reader_link_key_file` or `backend_reader_secret_file`.

### Getting in

At RIT, SSH as `orangepi@129.21.29.18` (`arbor.device.rit.edu`) with an SSH key the team has authorized; it's reachable only from RIT's network. At the studio, use its address on the studio network ([Moving the readers and gateway to the studio](#moving-the-readers-and-gateway-to-the-studio), step 1).

### Reader controller

`wifi_controller.py` runs with `--config <file>`, one copy and one user service per reader:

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

### Rebuilding the Pi at the studio

If the Pi's storage card is lost or fails after the move, rebuild it from the private copy made in step 6 of the move:

1. Write the Orange Pi 1.0.6 Bookworm image for the Orange Pi 4 Pro to a new card and boot it with a screen and keyboard. Create the `orangepi` user at `/home/orangepi` and put the maintainer's SSH key back in `~/.ssh/authorized_keys`.
2. The new card has a new SSH host key. At the Pi's own screen run `ssh-keygen -lf /etc/ssh/ssh_host_ed25519_key.pub`; on your computer remove the old entry with `ssh-keygen -R` and the Pi's address, and accept the new key only if its fingerprint matches.
3. Run `sudo apt update && sudo apt install python3-venv`, then `sudo loginctl enable-linger orangepi` (without it the reader services stop when you sign out and don't start after a power cut), then reboot.
4. Give the Pi the same reserved address on the studio router it had before.
5. Restore each controller folder (`wifi_controller.py` and its config) and the files its config names in `reader_link_key_file` and `backend_reader_secret_file`, at their original full paths, and the `arbor-*.service` files into `~/.config/systemd/user`. Set the key and secret files to mode 600.
6. Run `systemctl --user daemon-reload`, then `systemctl --user enable --now` with each controller's service name.
7. Check for a new **Allowed** tap from every reader ([§8](#8-verification)).

Without that copy, add each reader again by hand ([§7](#7-adding-another-reader)) under a new Reader ID and switch the old one off, because the website shows a reader secret only once.

## 7. Adding another reader

Add each new reader by hand with these steps. In the website it's **Reader access → Readers → Add reader → *Advanced manual setup***.

### Manual setup with firmware 1.9.1

1. **Build the hardware** (sections 2 and 3). Check the PN532 switches and the 3V3 supply.
2. **At RIT only:** register the device by its Wi-Fi MAC address, choosing a hostname. That gives it `<hostname>.device.rit.edu`. At the studio, skip this and give it a DHCP reservation on the router instead.
3. **Flash 1.9.1** (section 5), including the bootloader and partition table on a board that has never run ARBOR.
4. **Set Wi-Fi and the hostname** with `provision.py` (§5; the agent walks the person through the Wi-Fi password).
5. **Create the link key and load it over USB:** `(umask 077; openssl rand -hex 32 > link.key)`, then `python3 provision.py --port PORT --skip-wifi --link-key link.key`. It never prints the key and fails if the reader refuses it. Copy `link.key` to the Pi as an owner-only file (`chmod 600`); the controller config in step 7 points at it. Delete any other copies.
6. **Create the reader in the website:** Reader access → Readers → Add reader → *Advanced manual setup*. Choose its building, room and machine. Save the backend secret it shows into an owner-only file on the Pi.
7. **Connect it to the Pi:** run another copy of `wifi_controller.py` with its own config (section 6) and its own user service. If you start from a copy of the existing reader's config, give the new one its own `reader_link_key_file`, `backend_reader_secret_file` and `status_file` (full paths), its own `backend_reader_id` and its own `reader_url`; sharing those files would overwrite the working reader's secret. Keep the `arbor-` prefix in the service name, so `move_gateway.py` finds its config later:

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
8. **Verify** (section 8), then tap a real card.
9. **Refresh the off-Pi private copy** (step 6 of the move) with the new reader's controller folder, config, link-key and secret files, and unit file. A copy from before the addition can't bring this reader back.

## Moving the readers and gateway to the studio

The readers and the Pi were set up on RIT's network and point at the RIT website. When ARBOR moves to the studio's AWS site ([AWS-DEPLOYMENT.md](AWS-DEPLOYMENT.md)), two things change:

| What | At RIT | At the studio | Tool |
|---|---|---|---|
| The website the Pi talks to | `https://collaboratory.webdev.gccis.rit.edu` | The AWS site's **SiteUrl** | `deploy/reader/move_gateway.py` |
| How the Pi finds each reader | `nfc-reader.device.rit.edu` (RIT device DNS) | A fixed address on the studio's network | `move_gateway.py apply --reader-url` |

An AI agent can do all of the computer work. A person carries the hardware, plugs readers in by USB, sets up the studio router, and enters Wi-Fi passwords.

**Before the hardware leaves RIT**

- The team adds the SSH public key of whoever will do the move to the Pi (`~/.ssh/authorized_keys` for `orangepi`), and that person signs in as `orangepi` with their own key from a computer on RIT's network before the Pi is packed. If they can't test it there, the team hands over and tests a login at the Pi's own screen and keyboard instead. Without it nobody can get onto the Pi at the studio.
- The team also hands over the `orangepi` account's password privately and shows it working at the Pi's own screen and keyboard before packing, so there's a way in if the key doesn't work at the studio. Have a screen with an HDMI cable and a USB keyboard ready at the studio for that, or for setting up Wi-Fi.
- Make a private copy of the Pi's current setup (each controller config and the link-key and secret files it names, and the `arbor-*.service` files, each with its full path), so a step that goes wrong can be put back.
- **Back up each reader's whole chip** over USB before anything changes, on the computer set up as in *The computer for the readers* below, into a private folder: `(mkdir -p -m 700 ~/arbor-reader-backups && cd ~/arbor-reader-backups && umask 077 && esptool --chip esp32 --port PORT read-flash 0 0x400000 reader-pre-move.bin)` (the brackets keep you in `firmware/arbor_reader` for the flashing that follows). Keep the files private and labeled: they hold RIT's Wi-Fi password and the link keys, and they're the only way to put a reader back exactly as it was.
- Pack the Pi with its storage card, its 5 V / 3 A USB-C power supply, an Ethernet cable, the readers, and data-capable micro-USB cables.

**The computer for the readers**

A Mac or Linux computer (or an AI agent on one) with the unzipped source package, Python 3.10 or later and OpenSSL. Check with `python3 --version`: a Mac's built-in `python3` is 3.9, too old for esptool 5 (pip then stops with "No matching distribution found for esptool"), so install a current Python from python.org or with `brew install python` and make the environment with it, for example `python3.12 -m venv ~/arbor-tools`. Make a Python virtual environment and install the two tools: `python3 -m venv ~/arbor-tools && . ~/arbor-tools/bin/activate && pip install pyserial "esptool>=5,<6"` (keep the quotes; without them the shell reads `<6` as a file). Run `. ~/arbor-tools/bin/activate` again in each new terminal. Work from `firmware/arbor_reader`. To find a reader's port, unplug and replug it and see which port appears; if none does, try another cable. Close any serial monitor before flashing or setting Wi-Fi. On Linux, a "permission denied" on the port means your user needs serial-port access (the `dialout` group).

**Before you start**

- The AWS site is up ([AWS-DEPLOYMENT.md §2](AWS-DEPLOYMENT.md#2-set-up-with-an-ai-agent-recommended)), with the administrator account made.
- **Readers and the database.** The AWS site starts with a new database (the RIT site only held demonstration data), so each reader is added again in the website (step 4) and cards are enrolled again; `move_gateway.py check` tells you which readers the site doesn't know.
- **The studio router** can give fixed addresses (DHCP reservations, set by each device's MAC address, which the router's client list shows). Use each reader's **IP address**, not a name your router makes up (such as `nfc-reader.lan`): its admin page answers only to its IP, `<hostname>`, `<hostname>.local` and `<hostname>.device.rit.edu`.
- **Wi-Fi the readers can join:** a 2.4 GHz network with a password (WPA/WPA2-Personal). 5 GHz-only networks, guest networks with a sign-in page and logins that ask for a username don't work ([§5](#wi-fi-and-hostname)). Have the network name and password ready; the person types the password, never the agent.
- **One network for the Pi and the readers,** without guest or client isolation: the Pi calls each reader.
- **Internet access:** the Pi needs outbound HTTPS to the AWS site; the readers need the internet time servers (`time.cloudflare.com`, `pool.ntp.org`, `time.google.com`). Nothing needs to reach the studio from outside.

**Steps**

1. **Pi on the studio network.** Connect it by Ethernet (best; it takes an address automatically). For Wi-Fi instead, at the Pi's own keyboard and screen run `sudo nmcli --ask dev wifi connect "<network>"`. Find its address in the router's client list (named `arbor` or by its MAC), give it a DHCP reservation, and sign in with `ssh orangepi@<Pi address>` using the key the team authorized before the move. Check from the Pi that the AWS site answers: `curl -sS https://SITE/api/health` shows `"status":"ok"`.
2. **Switch off the development mini's services** on the Pi: `systemctl --user disable --now arbor-reader-network arbor-reader-setup`. The studio doesn't use them, and with them off `move_gateway.py` checks only the reader controllers.
3. **Readers on the studio Wi-Fi.** At the studio, plug each reader into a computer by USB and set its Wi-Fi from the `firmware/arbor_reader` folder with `python3 provision.py --port PORT --ssid "<studio network>"` ([§5](#wi-fi-and-hostname)). The person types the password at the prompt; an agent asks them for the network name and walks them through it, and never sees the password. Each reader prints its new address (`RESULT_IP=`). In the router, give each reader a DHCP reservation at that address; step 4 needs it. A timeout usually means the wrong port, a serial monitor still open, or a power-only cable: check those and run it again.
4. **Check, then move the Pi to the AWS site.** From the unzipped source package on your computer, copy the reader tools to the Pi: `scp -r deploy/reader orangepi@<Pi address>:arbor-move`. On the Pi, `cd ~/arbor-move`, then see what would change and which readers the site doesn't know yet:

   ```sh
   python3 move_gateway.py plan --to https://SITE
   python3 move_gateway.py check --to https://SITE
   ```

   For each reader it says the site doesn't know: first make sure what it belongs to exists: a machine is added in the website under **Equipment**, a room in the database ([AWS-DEPLOYMENT.md §7](AWS-DEPLOYMENT.md#7-the-studio-database); there's no website screen for rooms), and the `Collaboratory` building is already there; then add the reader (**Reader access → Readers → Add reader → Advanced manual setup**, same building, room or machine; in **Reader ID** type the reader's old ID, the name after `reader` in `check`'s output, such as `arbor-pi-01-prod`, and fill in **Reader name** and **Reason for change**), save the secret it shows once into a one-line file on the Pi, then set the three values and run the command, for example:

   ```sh
   READER_CONFIG=/home/orangepi/arbor-class-demo-20261027/controller.json   # the controller file from plan
   READER_ID=arbor-pi-01-prod
   SECRET_FILE=~/new-reader.secret
   python3 move_gateway.py reader --config "$READER_CONFIG" --id "$READER_ID" --secret-file "$SECRET_FILE" --to https://SITE
   ```

   Then delete the secret file. Run `check` again and go on to `apply` only when every reader passes. Before `apply`, match an `ok` line to every reader you're moving: `check` skips stopped, disabled controllers. If one is missing, find its config in `plan`'s output and check the controller's service.

   If a reader says *switched off in the website*, switch it on under **Reader access → Readers**. A passing check proves the site accepts each reader; the readers themselves are checked in step 5.

   Then apply, with each controller config path from `plan` and that reader's reserved studio address, inside single quotes, for example `python3 move_gateway.py apply --to https://SITE --reader-url '/home/orangepi/arbor-class-demo-20261027/controller.json=http://192.168.1.31'`. It backs up each file, switches everything at once and runs the check again. If it ends with *Did not come back up*, the files are already switched, so running `apply` again only says there's nothing to change: read the named service's error with `journalctl --user -u <service> -n 50`, fix it, start it with `systemctl --user start <service>`, and confirm `systemctl --user is-active <service>` says `active` before going on. Look at the files `plan` listed under "check by hand"; most are old backups.
5. **Verify.** Wait at least 45 seconds after the last `move_gateway.py` command: its check also counts as a visit, so the website can show a reader online even when the reader itself isn't. Then go through the table in [§8](#8-verification) (leave the *Allowed card* row for step 6), using each reader's studio IP address (`http://<address>/api/status`) and the AWS site's **Reader access** page. Power each reader off and on once and check it rejoins the Wi-Fi.
6. **Cards.** Members first need accounts on the new site and their cards enrolled there. A tap is allowed only for a member who meets that reader's rules: an active membership or pass, the current waivers and policies signed, and any training or booking the reader needs. Enroll each card that isn't assigned yet, once (on any reader): **Reader access → Member cards**, find the member, choose the reader, select **Start card scan** and tap the card, fill in the label and reason, and select **Assign card**. A card that's already assigned can't be assigned again; go straight to testing. Then tap an eligible member's card on each reader and check that a new **Allowed** entry for that reader appears in **Reader access → Tap history**.

   Once taps work, make a new private copy of the Pi's setup and keep it off the Pi: each controller's folder (`wifi_controller.py` and its config) plus the files its config names in `reader_link_key_file` and `backend_reader_secret_file`, wherever they are, and the `arbor-*.service` files in `~/.config/systemd/user`. The pre-move copy points at RIT and can't rebuild the studio setup.

There's no going back to the RIT setup: the RIT site isn't running and the Pi and readers won't be on RIT's network again. If a step goes wrong, undo that step: `move_gateway.py` keeps a `.before-move-<time>` backup of each file it changed (stop the services that use them first, and for a file changed more than once restore the earliest), and each reader's pre-move chip backup can be written back over USB if a flash fails (`esptool --chip esp32 --port PORT write-flash 0 ~/arbor-reader-backups/reader-pre-move.bin`; this also puts back RIT's Wi-Fi, so set the studio Wi-Fi again with step 3).

## 8. Verification

| Check | How | Expected |
|---|---|---|
| Reader is alive | Open `http://<reader address>/` or `/api/status` from the same network (at RIT, `http://<hostname>.device.rit.edu/` from campus) | Admin page; `"pn532": {"ready": true}` |
| Reader identifies | On the Pi, in the folder that holds `wifi_controller.py` (copy `firmware/arbor_reader/controller/reader_admin.py` there first): `python3 reader_admin.py --config <controller config> identify` | LEDs chase for 10 s |
| Pi services | `systemctl --user status` with each controller's service name (at RIT, `arbor-classic-demo-wifi`) | `active (running)` |
| Pi sees the reader | The controller's status file (`status_file` in its config) | `"esp32": {"state": "ready"}`, `"backendReachable": true` |
| Backend sees the reader | Website → **Reader access → Readers**, and each reader's health | *Online*, heard from within 45 s. The controller doesn't report a firmware version, so the firmware shows as —. *Online* only means the Pi is talking to the website; check the controller status file above to confirm the Pi reaches the reader |
| Idle state | Look at the reader | Red steady |
| Allowed card | Tap a card belonging to an active member allowed on that machine | Red blink, then green for up to 2 s; the tap appears under Recent taps |
| Denied card | Tap an unenrolled card, or one whose membership has expired | Red flashes, no green, no check-in |
| Fault handling | Stop the controller service briefly | Yellow blinking within about 3 s; red again after restart; no green without a new tap |

## 9. Troubleshooting

| Symptom | Likely cause | What to do |
|---|---|---|
| Yellow blinking | No Wi-Fi, no heartbeat from the Pi, PN532 down, or an update uploading | Check the reader's `/api/status` (`pn532.fault`, `pn532.needs_power_cycle`, `wifi_*`), then the Pi's controller service and its status file |
| `needs_power_cycle` or the PN532 stays down | PN532 holding the clock line low | Unplug the reader for 5 seconds. With the reset wire fitted it should clear itself |
| `no_power`, `sda_open`, `scl_open` or `i2c_open` | A loose or wrong wire (1.9.1 names it) | Check that wire and the S1/S2 switches |
| Controller log shows `"readerConnected": false` with `"reason": "URLError"` (or `TimeoutError`); in its status file, `esp32` has `"state": "error"` and `reason` is the same | The Pi can't find or reach the address in the controller's `reader_url`: at RIT the reader is offline or its registration lapsed; at the studio it still names `device.rit.edu`, or the reserved IP is wrong, or the reader is off the Wi-Fi | At the studio, set `reader_url` to the reader's IP: from `~/arbor-move` on the Pi (step 4 of the move), `python3 move_gateway.py apply --to https://SITE --reader-url '/home/orangepi/arbor-class-demo-20261027/controller.json=http://192.168.1.31'` (with the controller config's real path and the reader's reserved address); at RIT, power the reader and check its registration |
| Repeated restarts (`crash`, `other_watchdog`) and weak signal | Poor Wi-Fi at the mounting spot | Move the reader or add coverage; check `wifi_disconnects` and `wifi_last_disconnect_reason` in `/api/status` |
| Reader refuses commands with 401 | It has latched to protocol 2 and the tool sent protocol 1 | Use the 1.9 `wifi_controller.py` / `reader_admin.py` |
| `move_gateway.py check`: *website refused this reader's ID or secret* | The new database doesn't have this reader yet, or the secret file doesn't match | Check the Pi's clock first (`timedatectl`). Then add the reader again in the website and run `move_gateway.py reader` (step 4 of the move) |
| Writing to the serial port reboots the reader | DTR/RTS auto-reset on the ESP32 dev board | Expected. Use USB as power only in normal operation |
| Flashed image doesn't run | Board is booting the other OTA slot | Erase `otadata` (`0xe000`, `0x2000`) and flash again |
