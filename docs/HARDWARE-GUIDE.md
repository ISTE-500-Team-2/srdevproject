# ARBOR Hardware Guide

**For:** whoever builds, sets up and looks after the card readers and the Orange Pi gateway  
**Prepared by:** Team ARBOR · RIT Senior Development Project  
**Covers:** reader firmware 1.9.1 (`firmware/arbor_reader/`) and the reader controller (`firmware/arbor_reader/controller/`)

This guide starts from nothing: buy the parts (§2), set up the Orange Pi gateway (§6), then build and add each reader (§3, §5, §7). Below, `https://SITE` is the studio's ARBOR website, the AWS stack's **SiteUrl** (see the AWS guide, [AWS-DEPLOYMENT.md](AWS-DEPLOYMENT.md)).

How the website handles reader requests is in the [Backend Guide](BACKEND-GUIDE.md#6-readers-and-the-orange-pi-gateway). Other guides named here are in the source package's `docs` folder.

## Contents

- [Setting up with an AI agent](#setting-up-with-an-ai-agent)
1. [How it works](#1-how-it-works)
2. [Parts list](#2-parts-list)
3. [Wiring](#3-wiring)
4. [LED meanings](#4-led-meanings)
5. [Reader firmware](#5-reader-firmware)
6. [Orange Pi gateway](#6-orange-pi-gateway)
7. [Adding a reader](#7-adding-a-reader)
8. [Checking a reader](#8-checking-a-reader)
9. [Troubleshooting](#9-troubleshooting)
10. [Obsidian board](#10-obsidian-board)

## Setting up with an AI agent

We recommend doing the setup with an AI coding agent (Claude Code, Codex or similar) on a Mac or Linux computer with the unzipped source package. Most of the work is command-line steps. A person buys the parts and does the wiring, the Pi's first start at its own screen, the router, the Wi-Fi password and the website; the agent does the rest.

A prompt to start with:

> Read AGENTS.md and docs/HARDWARE-GUIDE.md. We're setting up ARBOR's card readers from scratch. First help me set up a new Orange Pi gateway (section 6), then build and add each reader (section 7), one step at a time. Tell me each step you need me to do. Never show passwords or keys.

### Instructions for agents

These rules apply when the person asks you to set up or repair a reader or the gateway. This is the hardware exception to "never connect to the Orange Pi" in [GET-STARTED.md §7](GET-STARTED.md#7-instructions-for-agents).

- **Follow the order:** the gateway first (§6), then one reader at a time (§7). Finish and check each reader (§8) before starting the next.
- **Back up the whole chip before writing anything**, into `.local/hardware/` (git ignores it), and tell the person where the backup is. A backup of a reader that's set up holds its Wi-Fi password and link key.
- **Check the port first:** `esptool --port PORT chip-id` must report an ESP32 (an ESP32-C3 for the Obsidian board, §10).
- **Flash only the released images** in `firmware/arbor_reader/dist/1.9.1/`, after checking them against `SHA256SUMS`.
- **Keep secrets out of sight.** Passwords, link keys and reader secrets go in owner-only files (`chmod 600`), never on a command line, in the chat or in git. The person types the Wi-Fi password at `provision.py`'s prompt, or saves it in a file for `--password-file`, and types the Pi's password themselves.
- **On the Pi, change only what the task needs.** Ask before an over-the-air update or changing a running reader's link key.
- **Report only what you saw.** A card being read, the Pi answering and the website allowing the tap are separate results.

## 1. How it works

There are two kinds of reader:

| Reader | What it is | Sections |
|---|---|---|
| ESP32 reader | An ESP32 development board with a PN532 NFC module and three LEDs | §2, §3, §5, §7 |
| Obsidian | The team's own circuit board, ordered assembled | §10, then §7 |

The Orange Pi gateway runs one controller program per reader. The controller talks to its reader over Wi-Fi and asks the website whether each card is allowed.

```mermaid
flowchart LR
    R[Reader<br/>ESP32 + PN532] <-->|Wi-Fi, signed| C[Orange Pi<br/>wifi_controller.py]
    C -->|HTTPS, signed| W[ARBOR website<br/>/api/devices/decision]
```

- **The website decides.** The reader keeps no list of cards. Every tap goes to the website, which checks the member's membership, waivers, training and bookings. The reader only shows the result.
- **Every message is signed.** The reader and the Pi share a 32-byte link key. The Pi and the website share a reader secret, which the website shows once when the reader is added.
- **The gateway sits on the studio network**, with the readers. It reaches the website over the internet.
- **The Pi calls the reader**, so each reader needs a fixed address on the network: a DHCP reservation on the router.

**From the team, the studio gets** one assembled ESP32 reader, running the team's demo firmware, and the Orange Pi 4 Pro with a blank microSD card. Set up the Pi with §6, then add the reader with §7, starting at step 2. Build more readers from §2 and §3.

## 2. Parts list

### Reader

| | Part | Details |
|---|---|---|
| <img src="assets/hardware/parts/esp32-devkit.jpg" width="200" alt="ESP32 ESP-WROOM-32 30-pin development board"> | **ESP32 development board, ESP-WROOM-32, 30-pin** | [Amazon B07WCG1PLV](https://www.amazon.com/dp/B07WCG1PLV). Labeled "ESP32 DEVKITV1". Micro-USB for power and programming |
| <img src="assets/hardware/parts/pn532-v3.jpg" width="200" alt="PN532 V3 module with card and key fob"> | **AITRIP PN532 NFC module V3** | [Amazon B09BTH8GGJ](https://www.amazon.com/dp/B09BTH8GGJ), pack of 2, each with a card, a key fob, headers and jumper wires |
| <img src="assets/hardware/parts/prewired-led.jpg" width="200" alt="Pre-wired micro LED"> | **Evemodel pre-wired 0603 LEDs** | [Amazon B091BTV34C](https://www.amazon.com/dp/B091BTV34C). One red, one yellow and one green per reader. The gold wire is + (anode), the silver wire is − (cathode) |
| | **100 Ω resistors** | Three per reader, one in series with each LED |
| | Micro-USB cable and USB power adapter | The cable must carry data. Charge-only cables can't flash the board |
| | Case | 3D-printed: V25 base and V30 lid in [`hardware/case/esp32-reader/`](../hardware/case/README.md). The lid's logo prints separately in three colors. Print one and check the fit before printing a batch |

### Gateway

| | Part | Details |
|---|---|---|
| <img src="assets/hardware/parts/orange-pi-4-pro.jpg" width="200" alt="Orange Pi 4 Pro board"> | **Orange Pi 4 Pro, 4 GB** | [Amazon B0GS5BL6Z1](https://www.amazon.com/dp/B0GS5BL6Z1) |
| <img src="assets/hardware/parts/microsd-32gb.jpg" width="120" alt="SanDisk Ultra 32GB microSD"> | **SanDisk Ultra 32 GB microSD** | [Amazon B00M55C0NS](https://www.amazon.com/dp/B00M55C0NS). Holds the Pi's system and settings |
| | Power supply | 5 V / 3 A USB-C |
| | Ethernet cable | From the Pi to the studio router or a network socket |
| | Fan | GDSTIME 40 mm 5 V fan (ASIN `B07DFWRWM6`): red to header pin 4, black to pin 6, yellow wire unused. Use separate jumper sockets; its 3-pin plug doesn't fit the header the right way |
| | Case | 3D-printed, version 13, in [`hardware/case/orange-pi/`](../hardware/case/README.md#orange-pi-gateway-orange-pi) |
| | Screen and keyboard, for the first start | Any HDMI screen with a standard HDMI cable (the board has a full-size HDMI port, so no micro-HDMI adapter), and a USB keyboard |

<img src="assets/hardware/parts/orange-pi-4-pro-ports.jpg" width="560" alt="Orange Pi 4 Pro ports and connectors">

### Cards

Any ISO 14443A card or tag works: the cards and fobs that come with the PN532, MIFARE Classic cards, and NTAG or Ultralight stickers. The reader only reads the card's ID and never writes to it.

### What else you need

- The AWS site running, with an administrator account (the AWS guide, [AWS-DEPLOYMENT.md](AWS-DEPLOYMENT.md)).
- A 2.4 GHz Wi-Fi network with a password and internet access. The Pi and the readers must be on it together and able to reach each other (no guest or device isolation).
- The router's login, to give the Pi and each reader a fixed address.
- A power outlet near each reader, and Ethernet (or good Wi-Fi) near the Pi.
- A Mac or Linux computer with a microSD card slot or adapter, the unzipped source package and the tools from §5.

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
- **The reset wire lets the reader recover a stuck PN532 by itself.** To fit it:
  1. On the V3 board, use a meter to find the header pin that reaches the chip's RSTPDN. The pin labeled `RSTO` is a different signal.
  2. Test the wire. Open the serial port with `python3 -m serial.tools.miniterm PORT 115200` (this restarts the reader) and wait for it to finish starting. Paste `{"type":"test_pn532_reset"}` and press Enter. It should print `PN532_RESET_TEST ... result=pass`.

## 4. LED meanings

| LEDs | Meaning |
|---|---|
| Red, steady | Ready for a card |
| Red, blinking | Card read, waiting for the website |
| Green, up to 2 seconds | Allowed |
| Red, three flashes | Refused |
| Yellow, blinking | A fault, or an update in progress. [§9](#9-troubleshooting) lists the causes |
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
- Flashing keeps the saved Wi-Fi and link key. A backup of a reader that's set up holds both, so keep it private.
- Erasing `0xe000` makes the board start the image you just wrote, not an older one from an over-the-air update.
- Wait 5 seconds after flashing before opening the port again.

### Wi-Fi and name

```sh
python3 provision.py --port PORT --ssid "Studio Wi-Fi"
python3 provision.py --port PORT --skip-wifi --hostname nfc-reader-2
```

The first command asks for the password, or reads it from an owner-only file (`chmod 600`) with `--password-file FILE`. The second is optional: it gives the reader its own name, so you can tell readers apart in the router's client list. Any name works; the Pi reaches the reader by its IP address. The reader saves the new network only if it connects. On success it prints `RESULT_IP=` and its address; on failure, `WIFI_FAILED`.

The reader needs a **2.4 GHz network with a password** (WPA/WPA2-Personal). It can't join 5 GHz-only networks, guest networks with a sign-in page, or networks that ask for a username.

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

### Setting up the Pi

You need the gateway parts from §2, the router's login and a computer with a microSD slot. `<Pi address>` below is the address the router gives the Pi in step 3.

1. **Write the card.** From the Orange Pi 4 Pro's download page on orangepi.org, download the Debian 12 Bookworm image. The team's gateway ran version 1.0.6 with kernel 5.15; if the page lists a later Bookworm version, use that. The gateway needs only Python 3 and the command line, so either the server or the desktop edition works. Write the image to the microSD card with balenaEtcher or Raspberry Pi Imager ("Use custom").
2. **First start.** Put the card in the Pi, plug in the screen, keyboard and Ethernet, then the power supply. Sign in with the default user and password given in the Orange Pi 4 Pro user manual, on the same download page. This guide uses the user `orangepi`; with another user name, change `/home/orangepi` and `orangepi` everywhere below to match. Run `passwd` and set a new password.
3. **Network and SSH.**
   1. Ethernet connects by itself. For Wi-Fi instead, run `sudo nmcli --ask dev wifi connect "<network>"` at the Pi's screen.
   2. Find the Pi in the router's client list and give it a DHCP reservation, so its address never changes. Run `sudo reboot` and check it comes back at that address (`hostname -I`).
   3. On the maintainer's computer, copy their SSH key to the Pi: `ssh-copy-id orangepi@<Pi address>` (it asks for the Pi's password once). If the connection is refused, run `sudo systemctl enable --now ssh` on the Pi.
   4. The first time you connect, `ssh` shows the Pi's host key fingerprint. Check that it matches what `ssh-keygen -lf /etc/ssh/ssh_host_ed25519_key.pub` prints on the Pi's screen before you answer `yes`.

   From here on, work over SSH: `ssh orangepi@<Pi address>`. The screen and keyboard can go.
4. **Clock, Python and services at boot.**
   - `timedatectl` must show `System clock synchronized: yes`. Every message to the website is signed with the time, and the website refuses one that's more than 15 seconds off.
   - `python3 --version` must show Python 3. Bookworm comes with 3.11.
   - Run `sudo loginctl enable-linger orangepi`, so the reader services start at boot without anyone signing in.
5. **Check the site answers:** `curl -sS https://SITE/api/health` must show `"status":"ok"`.
6. **Controller folders.** Each reader gets its own folder on the Pi, `~/reader-NAME`, with a short name of your choice, holding a copy of `wifi_controller.py`, the reader's config and its key files. §7 makes one per reader. The controller uses only Python's standard library, so there's nothing to install.

### What runs on it

Each reader has one controller: `wifi_controller.py` with that reader's config, run as a systemd user service named `arbor-reader-NAME` (§7, step 6). Nothing else ARBOR needs runs on the Pi.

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
| `reader_url` | The reader's reserved IP address, with `http://` (for example `http://192.168.1.31`) |
| `reader_link_key_file` | Full path of the file holding the link key |
| `backend_url` | The website's **SiteUrl**, `https://` with no path |
| `backend_reader_id` | The reader's ID in the website |
| `backend_reader_secret_file` | Full path of the file holding the reader secret |
| `status_file` | Full path of the status file it writes |
| `require_protocol_2` | `true` |

The key and secret files are private: mode 600, never copied into a repository or a message.

### If the Pi's card fails

You need the private copy of the Pi's setup ([§7, step 8](#manual-setup-with-firmware-191)).

1. Set up a new card as in [Setting up the Pi](#setting-up-the-pi), steps 1–5. If the Pi keeps its reserved address, the router's reservation still applies. The Pi now has a new host key: on your computer, run `ssh-keygen -R <Pi address>` before `ssh-copy-id`, and check the fingerprint as in step 3.
2. Put the copy back, from the computer that holds it:

   ```sh
   ssh orangepi@<Pi address> 'tar xzf -' < arbor-gateway-backup.tar.gz
   ```

   This restores each `~/reader-NAME` folder, with its key and secret files at mode 600, and the `arbor-reader-*.service` files in `~/.config/systemd/user/`.
3. On the Pi, run `systemctl --user daemon-reload`, then `systemctl --user enable --now` with each service name.
4. Check each reader (§8) and tap an allowed card on every one.

Without the copy, set each reader up again (§7, steps 4–7) under a new reader ID, and switch the old one off in the website.

## 7. Adding a reader

### Manual setup with firmware 1.9.1

Set up the Pi first (§6). Then, for each reader:

1. **Build it** (sections 2 and 3). The reader from the team is already built: start at step 2.
2. **Flash 1.9.1** over USB (§5), with the bootloader and partition table if the board is new.
3. **Join the Wi-Fi** with `provision.py` (§5). Give the reader a fixed address: a DHCP reservation on the router at the `RESULT_IP=` it printed, by the MAC address the router lists. An Obsidian set up in service mode prints no `RESULT_IP=`: find `obsidian-reader` in the router's client list once it runs as a reader (§10).
4. **Make and load the link key.** On the Pi, make the reader's folder:

   ```sh
   mkdir -m 700 ~/reader-NAME
   ```

   On your computer, from `firmware/arbor_reader/`, make the key, load it into the reader, copy it to the Pi and delete your copy:

   ```sh
   (umask 077; openssl rand -hex 32 > ../../.local/hardware/link.key)
   python3 provision.py --port PORT --skip-wifi --link-key ../../.local/hardware/link.key
   scp ../../.local/hardware/link.key orangepi@<Pi address>:reader-NAME/
   rm ../../.local/hardware/link.key
   ```

   On the Pi, run `chmod 600 ~/reader-NAME/link.key`.
5. **Add the reader in the website.**
   1. If it sits at a machine that isn't listed under **Equipment**, add the machine there first. The `Collaboratory` building is already there.
   2. Go to **Reader access → Readers → Add reader → Advanced manual setup**. Give it an ID, a name, where it is (the building for check-in, or a machine) and a reason, which goes in the change log.
   3. The website shows the reader secret once. On the Pi, in the reader's folder, run `(umask 077; cat > backend.secret)`, paste the secret, press Enter, then Ctrl-D.
6. **Give it a controller on the Pi.** Copy `wifi_controller.py` into the reader's folder. From `firmware/arbor_reader/` on your computer:

   ```sh
   scp controller/wifi_controller.py orangepi@<Pi address>:reader-NAME/
   ```

   Add a config like the example in §6, using this reader's address, ID and files. Every reader needs its own files; sharing them breaks the other reader. Add a service, with your name in place of `NAME`:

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

   Make the folder with `mkdir -p ~/.config/systemd/user` if it isn't there. Then run `systemctl --user daemon-reload && systemctl --user enable --now arbor-reader-NAME`.
7. **Check it** (§8). Staff enroll a member's card under **Reader access → Member cards**. Tap that card on the reader and check the tap shows as **Allowed** under **Reader access → Tap history**.
8. **Make a private copy of the Pi's setup and keep it off the Pi.** It's what you'd rebuild the Pi from (§6). It holds every `~/reader-NAME` folder, with its config, `link.key` and `backend.secret`, and the `arbor-reader-*.service` files in `~/.config/systemd/user/`. From your computer:

   ```sh
   (umask 077; ssh orangepi@<Pi address> 'tar czf - reader-* .config/systemd/user/arbor-reader-*.service' > arbor-gateway-backup.tar.gz)
   ```

   Keep it somewhere private, such as an encrypted drive, never in a repository. Make it again after adding or changing a reader.

## 8. Checking a reader

| Check | How | Expected |
|---|---|---|
| Reader is up | Open `http://<reader address>/api/status` | `"pn532": {"ready": true}` |
| Pi reaches it | The controller's status file | `"esp32": {"state": "ready"}` and `"backendReachable": true` |
| Controller runs | `systemctl --user status arbor-reader-NAME` | `active (running)` |
| Website sees it | **Reader access → Readers** | *Online* |
| Idle | Look at it | Red, steady |
| Allowed card | Tap the card of a member allowed at this reader | Green, and the tap shows in **Tap history** |
| Refused card | Tap an unenrolled card | Three red flashes, no green |
| Recovery | Stop the controller service for 10 seconds, then start it | Yellow blinking, then red again |
| Identify | `python3 reader_admin.py --config CONTROLLER_CONFIG identify` on the Pi (§5) | Red, yellow, green in turn, then all on, for 10 seconds |

## 9. Troubleshooting

| Symptom | Cause | Fix |
|---|---|---|
| Yellow blinking | No Wi-Fi, no contact with the Pi, the Pi can't reach the website, the website refuses the reader (wrong secret, or switched off), the NFC chip is down, or no answer within 5 seconds | Open the reader's `/api/status` (`wifi_disconnects` counts Wi-Fi drops), then read `reason` in the controller's status file |
| ESP32 reader: `/api/status` shows `needs_power_cycle` | The PN532 is stuck | Unplug the reader for 5 seconds |
| ESP32 reader: `/api/status` shows `no_power`, `sda_open`, `scl_open` or `i2c_open` | A loose or wrong wire | Check that wire and the S1/S2 switches |
| ESP32 reader: opening the serial port restarts the reader | Normal for this board | Use USB only for power once it's set up |
| Obsidian: dark with SW3 on RUN | The power source offers less than 1.5 A | Use a USB-C charger or port that offers 1.5 A or more |
| Obsidian: serial shows `usb_limited=1` | The power source offers only default USB current, so Wi-Fi, NFC, LEDs and buzzer are off | Normal in service mode (SW3 on SVC). To run it as a reader, use a 1.5 A source |
| Obsidian: `vsys_state` is `warning` or `fault` (in `/api/status` or `obsidian_power`) | A weak cable, or a charger that can't hold its rated current | Use a shorter or better cable, or another charger |
| Obsidian: self-test `band` isn't `ok` | The antenna is off tune, or metal is too close | See the band table in [§10](#10-obsidian-board) |
| The controller's status file shows `esp32` `"state": "error"` | Its `reason` says which: a network error means the Pi can't reach `reader_url`; `reader_signature_invalid` means the link key doesn't match the reader | Check the reader is on the Wi-Fi at its reserved address. To change the address, edit `reader_url` in its controller config and run `systemctl --user restart arbor-reader-NAME`. For a key mismatch, load the key again (§7, step 4) |
| Status file `reason` is `backend_credential_missing` | The reader's `backend.secret` file is missing | Save the secret (§7, step 5), then restart the reader's service |
| Status file `reason` is `backend_unavailable` | The Pi can't reach the website, the website refuses the reader's ID or secret, or the Pi's clock is off | On the Pi, run `curl -sS https://SITE/api/health` and `timedatectl`. Check `backend_url` and `backend_reader_id` in the config. If the secret is lost, add the reader again under a new ID (§7, step 5) and switch the old one off |
| Status file `reason` is `backend_unhealthy` | The reader is turned off in the website | An administrator turns it on under **Reader access → Readers → Manage** (**Reader enabled**) |
| Reader restarts often | Power (cable or adapter), a crash, or the serial port being opened | `/api/status` shows `reset_reason` and `boot_count`. Try another cable and adapter |
| `provision.py` times out | Wrong port, a serial monitor open, or a charge-only cable | Fix that and run it again |
| Flashed image doesn't start | The board is starting an older image | Erase `0xe000` (§5) and flash again |

## 10. Obsidian board

Obsidian is the team's own reader circuit board: one assembled board in place of the ESP32, PN532, LEDs and resistors. It has:
- an ESP32-C3 module;
- an NXP PN7160 NFC chip with an antenna built into the board;
- a bar of ten color LEDs;
- a buzzer;
- a USB-C port for power and programming;
- a RUN/SVC slide switch.

It runs the same reader firmware, built for this board, and connects to the Pi like the ESP32 reader. §6 to §8 apply to it as written. §9 marks the rows that apply to only one kind of reader.

<img src="assets/hardware/obsidian/obsidian-top.png" width="620" alt="Obsidian v0.5.5, top view">

From the top: the LED bar runs from D19 at the left to D10 next to the USB-C port. SW1 (RESET) and SW2 (BOOT) sit just right of the bar, the buzzer (BZ1) is at the top right, and the RUN/SVC switch is on the right edge. The antenna fills the bottom left, and the labelled test pads (VSYS, VBUS, SDA, SCL, BOOT, RST) are on the right.

<img src="assets/hardware/obsidian/obsidian-angled.png" width="560" alt="Obsidian v0.5.5, angled view">

Everything needed to order it is in [`hardware/obsidian/v0.5.5-order-package/`](../hardware/obsidian/v0.5.5-order-package/):

| File | Use |
|---|---|
| `00-ORDER-INSTRUCTIONS-OBSIDIAN-v0.5.5.pdf` | The order, step by step |
| `1-upload-to-JLCPCB/` | The three files to upload |
| `2-documentation/` | Design report, schematic, full parts list, part orientation picture |
| `3-renders/`, `4-3D-model/` | Pictures of the board and a STEP model for designing a case |
| `5-other-manufacturers/` | Parts list, placement file and assembly drawing for any other assembler |

To change the board, use the editable KiCad 10 design in [`hardware/obsidian/v0.5.5-design/`](../hardware/obsidian/v0.5.5-design/). Its README says which file to open.

### What you need

- A USB-C charger, or a computer USB-C port or powered USB-C hub, that offers **1.5 A or more**.
- A USB-C cable that carries data.
- A multimeter.
- A case, designed from the STEP model in `4-3D-model/`. The repository has none for this board.
- A mounting spot with 20–25 mm between the antenna and any metal.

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

3. Turn on **PCB assembly**, top side only, for 5 boards. Upload `OBSIDIAN-v0.5.5-BOM-JLC.csv` as the parts list and `OBSIDIAN-v0.5.5-CPL-JLC.csv` as the placement file.
4. Add hand soldering of the USB-C connector's four shell legs (J1), and paste this into the order remark:

   > Please hand-solder the four through-hole shell legs of J1 (USB-C) after reflow. Vias in the U2 and U3 exposed pads: epoxy filled and capped if POFV is selected; otherwise leave them open on the top side (do not plug or tent them from the top). If process rails are needed: rails on the left and right edges only, no tabs on the top edge. Do not substitute Y1 (27.12 MHz crystal, CL 10 pF).

5. Before paying, check:
   - The board preview shows 4 copper layers, with the USB-C tongue on the top edge and the antenna cut-out on the bottom edge.
   - The parts list shows 61 lines and 132 placed parts.
   - The placement preview matches `2-documentation/OBSIDIAN-v0.5.5-orientation-overlay.png` for BZ1 (+ mark), J1, D4, pin 1 of D10–D19, U1, U13, U14, SW3 and Y1.

   The parts list already uses replacement parts for C6, SW1/SW2 and U1. JLC lists TP1–TP20, LOGO1–3, ANT1, C7, J4 and R28 as not placed: they are test pads, silkscreen artwork, the antenna in the board's copper, and three parts left off on purpose.

   If a part is out of stock, a resistor or an ordinary capacitor can be swapped for one with the same value, size, tolerance, dielectric and voltage. Don't swap the 1 % C0G antenna-matching capacitors, the crystal Y1 or any chip.

Ordering somewhere else: the order instructions PDF (section 6) gives the same specification for any board maker and assembler.

### Power and the RUN/SVC switch

Power the board from a USB-C source that offers **1.5 A or more**. What matters is whether the port or charger advertises 1.5 A, not whether it's a charger or a computer. The switch and the source together decide what the board does:

| Power source | SW3 | Board |
|---|---|---|
| A USB-C port or charger that offers 1.5 A or more | RUN or SVC | Runs as a reader |
| A port or charger that offers only default USB current (most USB-A ports and A-to-C cables) | RUN | Stays off (held in reset) |
| A port or charger that offers only default USB current | SVC | Service mode: USB works for flashing and setup; Wi-Fi, NFC, LEDs and buzzer stay off |

Moving SW3 restarts the board. RESET is SW1, and BOOT is SW2.

### Flashing

Plug the board into the computer and set SW3 to SVC. Run the commands from `firmware/arbor_reader/`, with the tools from §5.

A new board has nothing to back up. A board that already runs ARBOR holds its Wi-Fi password and link key, so back it up first:

```sh
(umask 077; esptool --chip esp32c3 --port PORT read-flash 0 0x400000 ../../.local/hardware/READER-backup.bin)
```

Then flash:

```sh
esptool --chip esp32c3 --port PORT erase-region 0xe000 0x2000
esptool --chip esp32c3 --port PORT write-flash 0x0 dist/1.9.1/obsidian-bootloader.bin 0x8000 dist/1.9.1/obsidian-partitions.bin 0x10000 dist/1.9.1/arbor-reader-1.9.1-obsidian.bin
```

If esptool can't connect, hold BOOT (SW2), tap RESET (SW1) and let go of BOOT, then run it again.

Over USB, nothing checks which board an image is for, so use only the `-obsidian` files. Later updates go over the air from the Pi like the ESP32 reader (§5), with `arbor-reader-1.9.1-obsidian.bin`; the over-the-air tool refuses another board's image.

### First power-up checks

Do these on each new board, in order, with a multimeter. They come from the design report (section 7.3), which has the details.

Where to probe: the test pads are labeled on the board, and the schematic (`2-documentation/OBSIDIAN-v0.5.5-schematic.pdf`) and the assembly drawing (`5-other-manufacturers/OBSIDIAN-v0.5.5-assembly-drawing.pdf`) show where they are.

| Signal | Probe |
|---|---|
| Ground | TP8 |
| VBUS | TP14 |
| VSYS | TP15 |
| 3V3 | TP1 |
| ESP_EN | No test pad: the end of R29 that isn't on ground |
| J5 pin 2 | The Qwiic connector J5, second pin from the left looking into the opening (pin 1 is ground) |

Steps 7–12 need the board's USB serial port and full power at the same time. Do them on a computer USB-C port or a powered USB-C hub that offers 1.5 A or more, with SW3 on RUN. Step 7 must show `usb_limited=0`. Steps 7, 8, 9, 11 and 12 use commands typed into the serial port: open it with `python3 -m serial.tools.miniterm PORT 115200`, paste the line and press Enter. On a Mac the port is `/dev/cu.usbmodem…`; on Linux it's `/dev/ttyACM0`.

| # | Check | Expected |
|---|---|---|
| 1 | Look the board over | Pin-1 mark at the top left of each of D10–D19; U13 and U14 pin 1 at the dot; BZ1's + at the buzzer's bottom-left corner |
| 2 | USB-C connector | All four shell legs soldered; the connector holds when you pull the cable |
| 3 | Resistance, unpowered | VBUS, VSYS and 3V3 not shorted to ground |
| 4 | Default-current port, SW3 on RUN | ESP_EN low; J5 pin 2 at 0 V; no buzzer click when plugged in |
| 5 | 1.5 A source, SW3 on RUN | VSYS 4.3–4.5 V; J5 pin 2 at 3.3 V |
| 6 | Flash the firmware (above), then move SW3 to RUN | The board restarts |
| 7 | `{"type":"obsidian_power"}` | `OBSIDIAN_POWER result=pass` and `usb_limited=0`, with `vsys_v` matching your meter on VSYS and at least 4.20 V |
| 8 | `{"type":"obsidian_led_test","channels":20,"load":"field","hold_ms":3000}`, then the same with `"channels":27,"load":"buzzer"` | `OBSIDIAN_LED_TEST result=pass`, and the LEDs light cleanly |
| 9 | `{"type":"obsidian_beep"}` | `OBSIDIAN_BEEP result=pass` and a clear 4 kHz beep |
| 10 | Short J5 pin 2 to ground briefly | The board keeps running |
| 11 | LEDs, Wi-Fi and a card tap together, on a long cable, then `{"type":"obsidian_power"}` | `vsys_v` at least 3.90 V (`vsys_state` `normal` or `warning`) |
| 12 | `{"type":"obsidian_selftest"}` | `OBSIDIAN_SELFTEST result=pass band=ok` (150–245 mA), then a card reads |

The self-test runs at every start. Its result is shown as `band`:

| `band` | Meaning | What to do |
|---|---|---|
| `ok` | 150–245 mA | Nothing |
| `borderline`, `overload` | Above 245 mA | The reader lowers the antenna supply to 3.0 V by itself. `overload` points to a wrong part near the antenna |
| `detuned` | 110–150 mA | Shorter read range. Retune with C34/C35 (design report §5.6) |
| `severely_detuned` | Below 110 mA | Metal near the antenna, or wrong parts. Keep 20–25 mm between the antenna and any metal |
| `unavailable` | No reading | Restart the board and run the self-test again |

After changing C34/C35, run `{"type":"obsidian_selftest","reset_baseline":true}`.

### Adding it as a reader

Follow §7 with these differences:
- **Port and power.** Provision from the computer, over the board's USB-C port, with SW3 on SVC. On a default-current port, `provision.py` saves the Wi-Fi details without joining and prints `RESULT_WIFI=saved_for_later`, then loads the link key and name as usual. On a port that offers 1.5 A, it joins straight away and prints `RESULT_IP=`. Then run the board on a 1.5 A source with SW3 on RUN: it joins the Wi-Fi. Find `obsidian-reader` in the router's client list and reserve its address.
- **Name.** Its default name is `obsidian-reader`.
- **Lights and sound.** The LED bar shows the same states as the ESP32 reader's three LEDs (§4). D10 is the right-hand end of the bar, nearest the USB-C connector. Green is on the right (D10–D12), yellow in the middle (D14–D15) and red on the left (D17–D19). One short beep means allowed; two short beeps mean refused.
- **Status.** `/api/status` adds an `obsidian` block with the power reading, the self-test result and the LED and buzzer state.
