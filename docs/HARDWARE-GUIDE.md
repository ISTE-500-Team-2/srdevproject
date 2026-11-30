# ARBOR Hardware Guide

**For:** whoever builds, sets up and looks after the card readers and the Orange Pi gateway  
**Prepared by:** Team ARBOR · RIT Senior Development Project  
**Covers:** reader firmware 1.9.1 (`firmware/arbor_reader/`), the reader controller (`firmware/arbor_reader/controller/`) and the move tool (`deploy/reader/move_gateway.py`)

How the website handles reader requests is in the [Backend Guide](BACKEND-GUIDE.md#6-readers-and-the-orange-pi-gateway).

## Contents

- [Setting up with an AI agent](#setting-up-with-an-ai-agent)
1. [How it works](#1-how-it-works)
2. [Parts list](#2-parts-list)
3. [Wiring](#3-wiring)
4. [LED meanings](#4-led-meanings)
5. [Reader firmware](#5-reader-firmware)
6. [Orange Pi gateway](#6-orange-pi-gateway)
7. [Adding a reader](#7-adding-a-reader)
   - [Moving the readers and gateway to the studio](#moving-the-readers-and-gateway-to-the-studio)
8. [Checking a reader](#8-checking-a-reader)
9. [Troubleshooting](#9-troubleshooting)
10. [Obsidian board](#10-obsidian-board)

## Setting up with an AI agent

We recommend doing reader setup with an AI coding agent (Claude Code, Codex or similar) on the computer the reader is plugged into. Most of the work is command-line steps. A person does the wiring, the router, the Wi-Fi password and the website; the agent does the rest.

A prompt to start with:

> Read AGENTS.md and docs/HARDWARE-GUIDE.md. A reader is plugged into this computer by USB. Set it up as a new reader following section 7, one step at a time, and tell me each step you need me to do. Never show Wi-Fi passwords or keys.

### Instructions for agents

These rules apply when the person asks you to set up or repair a reader or the gateway. This is the hardware exception to "never connect to the Orange Pi" in [GET-STARTED.md §7](GET-STARTED.md#7-instructions-for-agents).

- **Back up the whole chip before writing anything**, into `.local/hardware/` (git ignores it), and tell the person where the backup is. It holds the Wi-Fi password and the link key.
- **Check the port first:** `esptool --port PORT chip-id` must report an ESP32 (an ESP32-C3 for the Obsidian board, §10).
- **Flash only the released images** in `firmware/arbor_reader/dist/1.9.1/`, after checking them against `SHA256SUMS`.
- **Keep secrets out of sight.** Wi-Fi passwords, link keys and reader secrets go in owner-only files (`chmod 600`), never on a command line, in the chat or in git. The person types the Wi-Fi password at `provision.py`'s prompt, or saves it in a file for `--password-file`.
- **On the Pi, change only what the task needs.** Ask before an over-the-air update or changing a running reader's link key.
- **Report only what you saw.** A card being read, the Pi answering and the website allowing the tap are separate results.

## 1. How it works

Each reader is an ESP32 development board with a PN532 NFC module and three LEDs. The Orange Pi gateway runs one controller program per reader. The controller talks to its reader over Wi-Fi and asks the website whether each card is allowed.

```mermaid
flowchart LR
    R[Reader<br/>ESP32 + PN532] <-->|Wi-Fi, signed| C[Orange Pi<br/>wifi_controller.py]
    C -->|HTTPS, signed| W[ARBOR website<br/>/api/devices/decision]
```

- **The website decides.** The reader keeps no list of cards. Every tap goes to the website, which checks the member's membership, waivers, training and bookings. The reader only shows the result.
- **Every message is signed.** The reader and the Pi share a 32-byte link key. The Pi and the website share a reader secret, which the website shows once when the reader is added.
- **The Pi calls the reader**, so the reader needs a fixed address on the network.

| Device | Website name | Network name at RIT |
|---|---|---|
| Reader | Collaboratory Building Check-in (`arbor-pi-01-prod`) | `nfc-reader.device.rit.edu` |
| Gateway | — | `arbor.device.rit.edu` (129.21.29.18) |

Readers can also be built on the team's own circuit board, Obsidian (§10), which works the same way. The team also built a smaller ESP32-C3 reader during development; it isn't part of the studio setup.

## 2. Parts list

### Reader

| | Part | Details |
|---|---|---|
| <img src="assets/hardware/parts/esp32-devkit.jpg" width="200" alt="ESP32 ESP-WROOM-32 30-pin development board"> | **ESP32 development board, ESP-WROOM-32, 30-pin** | [Amazon B07WCG1PLV](https://www.amazon.com/dp/B07WCG1PLV). Labeled "ESP32 DEVKITV1". Micro-USB for power and programming |
| <img src="assets/hardware/parts/pn532-v3.jpg" width="200" alt="PN532 V3 module with card and key fob"> | **AITRIP PN532 NFC module V3** | [Amazon B09BTH8GGJ](https://www.amazon.com/dp/B09BTH8GGJ), pack of 2, each with a card, a key fob, headers and jumper wires |
| <img src="assets/hardware/parts/prewired-led.jpg" width="200" alt="Pre-wired micro LED"> | **Evemodel pre-wired 0603 LEDs** | [Amazon B091BTV34C](https://www.amazon.com/dp/B091BTV34C). One red, one yellow and one green per reader. The gold wire is + (anode), the silver wire is − (cathode) |
| | **100 Ω resistors** | Three per reader, one in series with each LED |
| | Micro-USB cable and USB power adapter | The cable must carry data. Charge-only cables can't flash the board |
| | Case | 3D-printed: V25 base and V30 lid in [`hardware/case/esp32-reader/`](../hardware/case/README.md). The lid's logo prints separately in three colors. The files are fit prototypes, so check them against your boards before printing a batch |

### Gateway

| | Part | Details |
|---|---|---|
| <img src="assets/hardware/parts/orange-pi-4-pro.jpg" width="200" alt="Orange Pi 4 Pro board"> | **Orange Pi 4 Pro, 4 GB** | [Amazon B0GS5BL6Z1](https://www.amazon.com/dp/B0GS5BL6Z1) |
| <img src="assets/hardware/parts/microsd-32gb.jpg" width="120" alt="SanDisk Ultra 32GB microSD"> | **SanDisk Ultra 32 GB microSD** | [Amazon B00M55C0NS](https://www.amazon.com/dp/B00M55C0NS). Holds the Pi's system and settings |
| | Power supply | 5 V / 3 A USB-C |
| | Fan | GDSTIME 40 mm 5 V fan (ASIN `B07DFWRWM6`): red to header pin 4, black to pin 6, yellow wire unused. Use separate jumper sockets; its 3-pin plug doesn't fit the header the right way |
| | Case | 3D-printed, version 13, in [`hardware/case/orange-pi/`](../hardware/case/README.md#orange-pi-gateway-orange-pi) |

### Cards

Any ISO 14443A card or tag works: the cards and fobs that come with the PN532, MIFARE Classic cards, and NTAG or Ultralight stickers. The reader only reads the card's ID and never writes to it.

## 3. Wiring

Unplug USB before changing any wiring. Set the PN532's switches to I²C mode: **S1 ON, S2 OFF**.

| PN532 or LED | ESP32 pin | Printed on the board |
|---|---|---|
| VCC | 3V3 | `3V3` |
| GND | GND | `GND` |
| SDA | GPIO 17 | `TX2` |
| SCL | GPIO 22 | `D22` |
| RSTPDN (the PN532's reset input) | GPIO 19 | `D19` |
| Red LED | GPIO 25 | `D25` |
| Yellow LED | GPIO 26 | `D26` |
| Green LED | GPIO 27 | `D27` |

Wire each LED as pin → 100 Ω resistor → gold wire (+) → LED → silver wire (−) → GND. Leave the PN532's other pins unconnected.

![Reader wiring](assets/hardware/wiring-big.svg)

- **SDA is GPIO 17 (`TX2`), not the usual GPIO 21.** GPIO 21 read LOW on these boards.
- **Power the PN532 from 3V3, not 5 V.** On 5 V, the PN532 drew a surge when it came out of reset, and the ESP32 rebooted.
- **The reset wire lets the reader recover a stuck PN532 by itself.** On the V3 board, use a meter to find the header pin that reaches the chip's RSTPDN; the pin labeled `RSTO` is a different signal. To prove the wire, open the serial port with `python3 -m serial.tools.miniterm PORT 115200` (this restarts the reader), wait for it to finish starting, paste `{"type":"test_pn532_reset"}` and press Enter. It should print `PN532_RESET_TEST ... result=pass`.

## 4. LED meanings

| LEDs | Meaning |
|---|---|
| Red, steady | Ready for a card |
| Red, blinking | Card read, waiting for the website |
| Green, up to 2 seconds | Allowed |
| Red, three flashes | Refused |
| Yellow, blinking | Fault: no Wi-Fi, no contact with the Pi, the Pi can't reach the website or the website refuses this reader (wrong secret, or switched off), the PN532 is down, no answer within 5 seconds, or an update in progress |
| Red, yellow, green in turn, then all on, for 10 seconds | Identify, sent from the Pi. A tap cancels it |

A card held on the reader counts once. It has to leave and come back to be read again.

## 5. Reader firmware

The released firmware is in `firmware/arbor_reader/dist/1.9.1/`. Run the commands below from `firmware/arbor_reader/` in the unzipped source package. `PORT` is the reader's USB port, and backups and keys go in `../../.local/hardware/`, which git ignores:

```sh
mkdir -p -m 700 ../../.local/hardware
```

### Tools

On a Mac or Linux computer with Python 3.10 or later (a Mac's built-in Python is too old; install one from python.org or with `brew install python`):

```sh
python3 -m venv ~/arbor-tools
. ~/arbor-tools/bin/activate
pip install pyserial "esptool>=5,<6"
```

Run `. ~/arbor-tools/bin/activate` again in each new terminal. To find the reader's port, run `ls /dev/cu.*` (Mac) or `ls /dev/ttyUSB*` (Linux) before and after plugging it in; the new entry is the port, such as `/dev/cu.usbserial-0001` or `/dev/ttyUSB0`. On Linux, "permission denied" means your user needs to be in the `dialout` group. Close any serial monitor before flashing.

### Flash over USB

Check the files (on Linux, `sha256sum -c SHA256SUMS`), back up the chip under a name for this reader, then flash:

```sh
(cd dist/1.9.1 && shasum -a 256 -c SHA256SUMS)
(umask 077; esptool --chip esp32 --port PORT read-flash 0 0x400000 ../../.local/hardware/READER-backup.bin)
esptool --chip esp32 --port PORT erase-region 0xe000 0x2000
esptool --chip esp32 --port PORT write-flash 0x10000 dist/1.9.1/arbor-reader-1.9.1-big.bin
```

- On a new board, replace the last line with `esptool --chip esp32 --port PORT write-flash 0x1000 dist/1.9.1/big-bootloader.bin 0x8000 dist/1.9.1/big-partitions.bin 0x10000 dist/1.9.1/arbor-reader-1.9.1-big.bin`, which adds the bootloader and partition table.
- Flashing keeps the saved Wi-Fi and link key. The backup holds both, so keep it private.
- Erasing `0xe000` makes the board start the image you just wrote, not an older one from an over-the-air update.
- Wait 5 seconds after flashing before opening the port again.

### Wi-Fi and name

```sh
python3 provision.py --port PORT --ssid "Studio Wi-Fi"
python3 provision.py --port PORT --skip-wifi --hostname nfc-reader-2
```

The first command asks for the password, or reads it from an owner-only file (`chmod 600`) with `--password-file FILE`. The second is optional: it gives the reader its own name, so you can tell readers apart in the router's client list. The reader saves the new network only if it connects. On success it prints `RESULT_IP=` and its address; on failure, `WIFI_FAILED`.

The reader needs a **2.4 GHz network with a password** (WPA/WPA2-Personal). It can't join 5 GHz-only networks, guest networks with a sign-in page, or networks that ask for a username.

At RIT, the name has to match the reader's RIT device registration. At the studio, any name works, and you reach the reader by its IP address.

### Over-the-air updates

From the Pi, in the folder that holds the reader's `wifi_controller.py`, with `reader_admin.py` (from `firmware/arbor_reader/controller/`) and the image copied there. `CONTROLLER_CONFIG` is the full path of the reader's controller config (§6):

```sh
python3 reader_admin.py --config CONTROLLER_CONFIG ota arbor-reader-1.9.1-big.bin
```

Leave the controller service running. The upload takes 10–20 seconds, with the yellow LED blinking. The reader then restarts into the new image and keeps it once the controller reaches it within 5 minutes; otherwise it goes back to the old one. The tool reports `Verified` or `Rolled back`. The same tool also does `state`, `identify`, `restart` and `maintenance MINUTES`.

### Build

Building from source needs Arduino CLI with exactly this core and these libraries. Build into a separate folder so the released images stay untouched:

```sh
arduino-cli core install esp32:esp32@3.3.12
arduino-cli lib install "ArduinoJson@7.4.3" "Adafruit PN532@1.3.4"
python3 tools/build.py --out ~/arbor-build big
```

Run `python3 tools/embed_web.py` first if you changed `web/index.html`. Tests: `python3 tools/test_firmware.py` (it uses clang++; with only g++ installed, run `CXX=g++ python3 tools/test_firmware.py`), `python3 tools/test_provision.py`, `node tools/test_admin_ui.cjs` and `python3 controller/test_wifi_controller.py`. The [firmware README](../firmware/arbor_reader/README.md) has the details.

## 6. Orange Pi gateway

### Getting in

At RIT: `ssh orangepi@129.21.29.18` with an SSH key the team has added, from RIT's network. At the studio: `ssh orangepi@<Pi address>`. You can also sign in at the Pi's own screen and keyboard with the `orangepi` password, which the team hands over privately.

### What runs on it

Each reader has a controller (`wifi_controller.py` with its own config file), run as a user service whose name starts with `arbor-`. At RIT, the reader's controller is `arbor-classic-demo-wifi`, in `~/arbor-class-demo-20261027/`.

The Pi also runs some services left over from development:
- `arbor-reader-watch` and `arbor-console-sampler` log the reader's status, and `arbor-console` drives the Pi's screen. Their code (`~/reader-watch` and `/opt/arbor-console`) is only on the Pi, so copy it off before reimaging the card.
- `arbor-connectivity` and `arbor-reader-bridge` are an earlier version of the gateway.
- `arbor-reader-network` and `arbor-reader-setup` belong to the development reader and are switched off during the move.

Only the last two matter for the move: they have to be off before `move_gateway.py` runs.

### Controller config

Each controller is a folder with `wifi_controller.py` (from `firmware/arbor_reader/controller/`) and a config file, for example `/home/orangepi/reader-entrance/entrance.json`:

```json
{
  "reader_url": "http://192.168.1.31",
  "reader_link_key_file": "/home/orangepi/reader-entrance/link.key",
  "backend_url": "https://SITE",
  "backend_reader_id": "entrance",
  "backend_reader_secret_file": "/home/orangepi/reader-entrance/backend.secret",
  "status_file": "/home/orangepi/reader-entrance/status.json",
  "require_protocol_2": true
}
```

| Field | Value |
|---|---|
| `reader_url` | The reader's address: `http://nfc-reader.device.rit.edu` at RIT, its reserved IP at the studio (for example `http://192.168.1.31`) |
| `reader_link_key_file` | Full path of the file holding the link key |
| `backend_url` | The website, `https://` with no path: `https://collaboratory.webdev.gccis.rit.edu` at RIT, the AWS **SiteUrl** at the studio |
| `backend_reader_id` | The reader's ID in the website |
| `backend_reader_secret_file` | Full path of the file holding the reader secret |
| `status_file` | Full path of the status file it writes |
| `require_protocol_2` | `true` |

The key and secret files are private: mode 600, never copied into a repository or a message.

### If the Pi's card fails

You need the private copy of the Pi's setup made after the move (step 7 of the move).

1. Write the Orange Pi 1.0.6 Bookworm image for the Orange Pi 4 Pro to a new card, boot it with a screen and keyboard, and create the `orangepi` user.
2. Add the maintainer's SSH key to `~/.ssh/authorized_keys`. The Pi now has a new host key: on your computer, run `ssh-keygen -R <Pi address>` before you connect, and check that the fingerprint you're shown matches `ssh-keygen -lf /etc/ssh/ssh_host_ed25519_key.pub` on the Pi's screen.
3. Run `sudo loginctl enable-linger orangepi`, so the reader services start at boot without anyone signing in.
4. Give the Pi its old reserved address on the router.
5. Put back each controller folder, its key and secret files (at the same full paths, mode 600), and the `arbor-*.service` files in `~/.config/systemd/user/`.
6. Run `systemctl --user daemon-reload`, then `systemctl --user enable --now` with each service name.
7. Tap an allowed card on every reader.

Without the copy, set each reader up again (§7) under a new reader ID, and switch the old one off in the website.

## 7. Adding a reader

### Manual setup with firmware 1.9.1

1. **Build it** (sections 2 and 3).
2. **Flash 1.9.1** over USB (§5), with the bootloader and partition table if the board is new.
3. **Join the Wi-Fi** with `provision.py` (§5). Give the reader a fixed address: a DHCP reservation on the router, by the MAC address the router lists. At RIT, register the device instead.
4. **Make and load the link key:**

   ```sh
   (umask 077; openssl rand -hex 32 > ../../.local/hardware/link.key)
   python3 provision.py --port PORT --skip-wifi --link-key ../../.local/hardware/link.key
   ```

   On the Pi, make a folder for the reader (`mkdir -m 700 ~/reader-NAME`, with a short name of your choice). Copy `link.key` into it, set it to mode 600, and delete every other copy.
5. **Add the reader in the website:** **Reader access → Readers → Add reader → Advanced manual setup**. Give it an ID, a name, where it is (the building for check-in, or a machine) and a reason, which goes in the change log. The website shows the reader secret once: on the Pi, in the reader's folder, run `(umask 077; cat > backend.secret)`, paste the secret, press Enter, then Ctrl-D.
6. **Give it a controller on the Pi.** Put `wifi_controller.py` in the reader's folder with a config like the example in §6, using this reader's address, ID and files. Every reader needs its own files; sharing them breaks the other reader. Add a service, with your name in place of `NAME`:

   ```ini
   # ~/.config/systemd/user/arbor-reader-NAME.service
   [Service]
   WorkingDirectory=/home/orangepi/reader-NAME
   ExecStart=/usr/bin/python3 wifi_controller.py --config /home/orangepi/reader-NAME/NAME.json
   Restart=on-failure
   RestartSec=3
   UMask=0077
   [Install]
   WantedBy=default.target
   ```

   Then run `systemctl --user daemon-reload && systemctl --user enable --now arbor-reader-NAME`.
7. **Check it** (§8) and tap a card.
8. **Update the private copy** of the Pi's setup (step 7 of the move) with the new folder and service.

### Moving the readers and gateway to the studio

At RIT, the Pi talks to the RIT website and finds the reader by its RIT network name. At the studio, it talks to the AWS site and finds each reader by a fixed address on the studio's network. `move_gateway.py` makes that change on the Pi. Below, `https://SITE` is the AWS site's address (the stack's **SiteUrl**).

#### Before the hardware leaves RIT

- **Access to the Pi.** The team adds the SSH key of whoever will do the move to the Pi, and that person signs in once while still on RIT's network. The team also hands over the `orangepi` password privately and shows it working at the Pi's own screen.
- **Backups.** Copy the Pi's setup privately: each controller folder (with its key and secret files) and the `arbor-*.service` files in `~/.config/systemd/user/`. Back up each reader's chip over USB (§5).
- **Firmware.** Flash each reader with 1.9.1 (§5).
- **Packing.** Pack the Pi with its card, power supply and an Ethernet cable, and the readers with their USB cables.

#### What the studio needs

- The AWS site running, with an administrator account ([AWS-DEPLOYMENT.md](AWS-DEPLOYMENT.md)).
- A 2.4 GHz Wi-Fi network with a password and internet access. The Pi and readers must be on it together and able to reach each other (no guest or device isolation).
- The router's login, to give each device a fixed address.
- A power outlet near each reader, and Ethernet (or good Wi-Fi) near the Pi.
- A screen with HDMI and a USB keyboard, in case the Pi needs signing in at its own screen.
- A Mac or Linux computer with the unzipped source package and the tools from §5.

#### Steps

1. **Pi on the network.** Plug in Ethernet. For Wi-Fi instead, run `sudo nmcli --ask dev wifi connect "<network>"` at the Pi's own screen. Find the Pi in the router's client list, give it a reserved address, and sign in with `ssh orangepi@<Pi address>`. Check it reaches the site: `curl -sS https://SITE/api/health` should show `"status":"ok"`.
2. **Switch off the development reader's services:**

   ```sh
   systemctl --user disable --now arbor-reader-network arbor-reader-setup
   ```

3. **Readers on the Wi-Fi.** Plug each reader into the computer and run `python3 provision.py --port PORT --ssid "<network>"` (§5). The person types the password. Give each reader a reserved address on the router at the `RESULT_IP=` it prints.
4. **See what the move changes.** From the top folder of the source package on your computer, copy the tools to the Pi, then sign in to it:

   ```sh
   scp -r deploy/reader orangepi@<Pi address>:arbor-move
   ssh orangepi@<Pi address>
   cd ~/arbor-move
   python3 move_gateway.py plan --to https://SITE
   python3 move_gateway.py check --to https://SITE
   ```

   `plan` lists each controller config it found; its full path is `CONTROLLER_CONFIG` below. The new site starts with an empty database, so `check` prints `FAILED ... the website refused this reader's ID or secret` for each reader.
5. **Add each reader to the new site.** For each one:
   1. If it sits at a machine, add the machine under **Equipment** first. The `Collaboratory` building is already there.
   2. Add the reader under **Reader access → Readers → Add reader → Advanced manual setup**, with the same ID `check` printed (such as `arbor-pi-01-prod`), a name, its location and a reason.
   3. On the Pi, save the secret it shows: run `(umask 077; cat > ~/new.secret)`, paste, press Enter, then Ctrl-D. Then run this, and delete `~/new.secret` afterwards:

      ```sh
      python3 move_gateway.py reader --config CONTROLLER_CONFIG --id READER_ID --secret-file ~/new.secret --to https://SITE
      ```

   Run `check` again until every reader shows `ok`. Then apply the move, with one `--reader-url` for each controller config and its reader's new address:

   ```sh
   python3 move_gateway.py apply --to https://SITE --reader-url 'CONTROLLER_CONFIG=http://192.168.1.31'
   ```

   `apply` backs up every file it changes, restarts the controllers and checks again.
6. **Check each reader** (§8). Wait 45 seconds first: `check` itself counts as a visit, so for 45 seconds the website shows a reader *Online* even if its controller isn't running. Unplug each reader once and check it comes back.
7. **Cards and backup.** Members sign up on the new site, and staff enroll their cards under **Reader access → Member cards**. Tap an allowed member's card on each reader and check the tap shows as **Allowed** under **Reader access → Tap history**. Then make a new private copy of the Pi's setup, as before leaving RIT, and keep it off the Pi. It's what you'd rebuild the Pi from.

**To undo a step:** `move_gateway.py` saves each file it changes as `<file>.before-move-<time>`. Stop the service, put the earliest copy back and start the service again. To put a reader's chip back, run `esptool --chip esp32 --port PORT write-flash 0 ../../.local/hardware/READER-backup.bin` from `firmware/arbor_reader/`, then set the studio Wi-Fi again (step 3).

## 8. Checking a reader

| Check | How | Expected |
|---|---|---|
| Reader is up | Open `http://<reader address>/api/status` | `"pn532": {"ready": true}` |
| Pi reaches it | The controller's status file | `"esp32": {"state": "ready"}` and `"backendReachable": true` |
| Controller runs | `systemctl --user status arbor-...` | `active (running)` |
| Website sees it | **Reader access → Readers** | *Online* |
| Idle | Look at it | Red, steady |
| Allowed card | Tap the card of a member allowed at this reader | Green, and the tap shows in **Tap history** |
| Refused card | Tap an unenrolled card | Three red flashes, no green |
| Recovery | Stop the controller service for 10 seconds, then start it | Yellow blinking, then red again |
| Identify | `python3 reader_admin.py --config CONTROLLER_CONFIG identify` on the Pi (§5) | Red, yellow, green in turn, then all on, for 10 seconds |

## 9. Troubleshooting

| Symptom | Cause | Fix |
|---|---|---|
| Yellow blinking | No Wi-Fi, no contact with the Pi, the website refusing the reader, or the PN532 is down | Open the reader's `/api/status` (`wifi_disconnects` counts Wi-Fi drops), then read `reason` in the controller's status file |
| `/api/status` shows `needs_power_cycle` | The PN532 is stuck | Unplug the reader for 5 seconds |
| `/api/status` shows `no_power`, `sda_open`, `scl_open` or `i2c_open` | A loose or wrong wire | Check that wire and the S1/S2 switches |
| The controller's status file shows `esp32` `"state": "error"` | Its `reason` says which: a network error means the Pi can't reach `reader_url`; `reader_signature_invalid` means the link key doesn't match the reader | Check the reader is on the Wi-Fi at its reserved address. To change the address: `python3 move_gateway.py apply --to https://SITE --reader-url 'CONTROLLER_CONFIG=http://NEW-ADDRESS'`. For a key mismatch, load the key again (§7, step 4) |
| Reader restarts often | Power (cable or adapter), a crash, or the serial port being opened | `/api/status` shows `reset_reason` and `boot_count`. Try another cable and adapter |
| `move_gateway.py check`: *website refused this reader's ID or secret* | The reader isn't on the new site yet, or its secret file is wrong | Check the Pi's clock (`timedatectl`). If the reader isn't on the site, add it (step 5 of the move). If it is, add it under a new ID, run `move_gateway.py reader` with that ID, and switch the old one off |
| `provision.py` times out | Wrong port, a serial monitor open, or a charge-only cable | Fix that and run it again |
| Flashed image doesn't start | The board is starting an older image | Erase `0xe000` (§5) and flash again |
| Opening the serial port restarts the reader | Normal for this board | Use USB only for power once it's set up |

## 10. Obsidian board

Obsidian is the team's own reader circuit board: one assembled board in place of the ESP32, PN532, LEDs and resistors. It has:
- an ESP32-C3 module;
- an NXP PN7160 NFC chip with an antenna built into the board;
- a bar of ten colour LEDs;
- a buzzer;
- a USB-C port for power and programming;
- a RUN/SVC slide switch.

It runs the same reader firmware, built for this board, and connects to the Pi exactly like the ESP32 reader, so §6 to §9 apply to it too.

Everything needed to order it is in [`hardware/obsidian/v0.5.5-order-package/`](../hardware/obsidian/v0.5.5-order-package/):

| File | Use |
|---|---|
| `00-ORDER-INSTRUCTIONS-OBSIDIAN-v0.5.5.pdf` | The order, step by step |
| `1-upload-to-JLCPCB/` | The three files to upload |
| `2-documentation/` | Design report, schematic, full parts list, part orientation picture |
| `3-renders/`, `4-3D-model/` | Pictures of the board and a STEP model for designing a case |
| `5-other-manufacturers/` | Parts list, placement file and assembly drawing for any other assembler |

### Ordering from JLCPCB

1. At jlcpcb.com, upload `1-upload-to-JLCPCB/OBSIDIAN-v0.5.5-gerbers.zip` as the Gerber file.
2. Set the board options:

   | Option | Choose |
   |---|---|
   | Layers, size | 4, 74 × 47.2 mm (read from the file) |
   | Thickness | 1.6 mm |
   | Layer stackup | JLC04161H-7628 |
   | Solder mask, silkscreen | Black, white |
   | Surface finish | ENIG |
   | Copper | 1 oz outer, 0.5 oz inner |
   | Via covering | Epoxy filled and capped (tented also works, for less money) |
   | Mark on PCB | Remove the order number |
   | Delivery format | Single PCB |
   | Electrical test | Flying probe |

3. Turn on **PCB assembly**, top side only, for the number of boards you want (5 is a good first batch). Upload `OBSIDIAN-v0.5.5-BOM-JLC.csv` as the parts list and `OBSIDIAN-v0.5.5-CPL-JLC.csv` as the placement file.
4. Add hand soldering of the USB-C connector's four shell legs (J1), and paste this into the order remark:

   > Please hand-solder the four through-hole shell legs of J1 (USB-C) after reflow. Vias in the U2 and U3 exposed pads: epoxy filled and capped if POFV is selected; otherwise leave them open on the top side (do not plug or tent them from the top). If process rails are needed: rails on the left and right edges only, no tabs on the top edge. Do not substitute Y1 (27.12 MHz crystal, CL 10 pF).

5. Before paying, check:
   - The board preview shows 4 copper layers, with the USB-C tongue on the top edge and the antenna cut-out on the bottom edge.
   - The parts list shows 61 lines and 132 placed parts.
   - The placement preview matches `2-documentation/OBSIDIAN-v0.5.5-orientation-overlay.png` for BZ1 (+ mark), J1, D4, pin 1 of D10–D19, U1, U13, U14, SW3 and Y1.

   JLC may offer substitutes for C6, SW1/SW2 and U1; those three are expected. If a part is out of stock, resistors and ordinary capacitors can be swapped for the same value and size. Don't swap the antenna capacitors, the crystal Y1 or any chip.

Ordering somewhere else: the order instructions PDF (section 6) gives the same specification for any board maker and assembler.

### Power and the RUN/SVC switch

Power the board from a USB-C charger rated **1.5 A or more**. The switch and the charger together decide what the board does:

| Power source | SW3 | Board |
|---|---|---|
| Charger, 1.5 A or more | RUN | Runs as a reader |
| Laptop port or USB-A cable | RUN | Stays off (held in reset) |
| Laptop port or USB-A cable | SVC | Service mode: USB works for flashing and setup; Wi-Fi, NFC, LEDs and buzzer stay off |

Moving SW3 restarts the board. RESET is SW1, and BOOT is SW2.

### First power-up checks

Do these on each new board, in order, with a multimeter. They come from the design report (section 7.3), which has the details. Steps 7, 8, 9 and 12 use commands typed into the board's USB serial port: open it with `python3 -m serial.tools.miniterm PORT 115200`, paste the line and press Enter. On a Mac the port is `/dev/cu.usbmodem…`; on Linux it's `/dev/ttyACM0`.

| # | Check | Expected |
|---|---|---|
| 1 | Look the board over | BZ1's + mark at the bottom left; pin-1 marks right on D10–D19, U13 and U14 |
| 2 | USB-C connector | All four shell legs soldered; the connector holds when you pull the cable |
| 3 | Resistance, unpowered | VBUS, VSYS and 3V3 not shorted to ground |
| 4 | Laptop port, SW3 on RUN | ESP_EN low; J5 pin 2 at 0 V; no buzzer click when plugged in |
| 5 | 1.5 A charger, SW3 on RUN | VSYS 4.3–4.5 V; J5 pin 2 at 3.3 V |
| 6 | Flash the firmware (below), then move SW3 | The board restarts |
| 7 | `{"type":"obsidian_power"}` | `OBSIDIAN_POWER result=pass`, with `vsys_v` matching your meter on VSYS and at least 4.20 V |
| 8 | `{"type":"obsidian_led_test","channels":20,"load":"field","hold_ms":3000}`, then the same with `"channels":27,"load":"buzzer"` | `OBSIDIAN_LED_TEST result=pass`, and the LEDs light cleanly |
| 9 | `{"type":"obsidian_beep"}` | `OBSIDIAN_BEEP result=pass` and a clear 4 kHz beep |
| 10 | Short J5 pin 2 to ground briefly | The board keeps running |
| 11 | LEDs, Wi-Fi and a card tap together, on a long cable | `obsidian_power` still reports at least 3.90 V |
| 12 | `{"type":"obsidian_selftest"}` | `OBSIDIAN_SELFTEST result=pass band=ok` (150–245 mA), then a card reads |

The self-test runs at every start. Its result is shown as `band`:

| `band` | Meaning | What to do |
|---|---|---|
| `ok` | 150–245 mA | Nothing |
| `borderline`, `overload` | Above 245 mA | The reader lowers the antenna supply to 3.0 V by itself. `overload` points to a wrong part near the antenna |
| `detuned` | 110–150 mA | Shorter read range. Retune with C34/C35 (design report §5.6) |
| `severely_detuned` | Below 110 mA | Metal near the antenna, or wrong parts. Keep 20–25 mm between the antenna and any metal |

After changing C34/C35, run `{"type":"obsidian_selftest","reset_baseline":true}`.

### Flashing

Plug the board into the computer and set SW3 to SVC. From `firmware/arbor_reader/`, with the tools from §5:

```sh
esptool --chip esp32c3 --port PORT erase-region 0xe000 0x2000
esptool --chip esp32c3 --port PORT write-flash 0x0 dist/1.9.1/obsidian-bootloader.bin 0x8000 dist/1.9.1/obsidian-partitions.bin 0x10000 dist/1.9.1/arbor-reader-1.9.1-obsidian.bin
```

If esptool can't connect, hold BOOT (SW2), tap RESET (SW1) and let go of BOOT, then run it again. Later updates go over the air from the Pi like the ESP32 reader (§5), with `arbor-reader-1.9.1-obsidian.bin`. The tools refuse to load another board's firmware onto it.

### Adding it as a reader

Follow §7 with these differences:
- **Port and power.** Use the board's USB-C port. Do the Wi-Fi and link-key steps on a 1.5 A charger with SW3 on RUN, so the board can join the Wi-Fi and print its `RESULT_IP=`. In service mode it saves the Wi-Fi details without joining and prints `RESULT_WIFI=saved_for_later`; it joins once it runs on a charger.
- **Name.** Its default name is `obsidian-reader`.
- **Lights and sound.** The LED bar shows the same states as the ESP32 reader's three LEDs (§4): green on D10–D12, yellow on D14–D15 and red on D17–D19, as printed on the board. One short beep means allowed; two short beeps mean refused.
- **Status.** `/api/status` adds an `obsidian` block with the power reading, the self-test result and the LED and buzzer state.

If the board stays dark with SW3 on RUN, its charger or cable isn't offering 1.5 A: use another one.
