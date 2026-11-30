# ARBOR reader firmware (ESP32 + PN532, ESP32-C3 + PN7160)

One firmware for the three ARBOR NFC reader boards. Version `1.9.1`.

The studio builds the big reader and the Obsidian board.

| Board | Hardware | `board` id | FQBN |
|---|---|---|---|
| Big | ESP32 DEVKITV1 30-pin (ESP32-D0WD-V3) + AITRIP PN532 V3 (ASIN `B09BTH8GGJ`) | `big` | `esp32:esp32:esp32` |
| Mini | ESP32-C3 SuperMini + PN532 V3, a development board (see [Development board (mini)](#development-board-mini)) | `mini` | `esp32:esp32:esp32c3:CDCOnBoot=cdc,FlashMode=dio,PartitionScheme=min_spiffs` |
| Obsidian | OBSIDIAN v0.5.5 board: ESP32-C3-MINI-1 + NXP PN7160 (see [Obsidian](#obsidian)) | `obsidian` | the mini's FQBN, built with `-DARBOR_BOARD_OBSIDIAN=1` |

The board is selected from the chip the sketch is compiled for (`board_profile.h`), and on the ESP32-C3 by `ARBOR_BOARD_OBSIDIAN`: pins, LED wiring and the default hostname follow automatically. Each board gets its own image; `tools/build.py` builds all three, and OTA refuses an image built for another board. Mini and obsidian share a chip, so the obsidian image carries a board marker (`ARBOR-IMAGE-BOARD:obsidian`) that tells the two apart.

The reader has no allowlist. It reports each badge to the Orange Pi controller, which asks the website, and the website decides.

## What changed in 1.9.1

| Problem in 1.9.0 | 1.9.1 |
|---|---|
| Moving a reader can cut the PN532's power for a moment. The reader noticed only after three failed scans (up to 3 s), then dropped to a fault: yellow LEDs, `reader_ready:false`, a waiting tap refused, and a badge still on the reader reported again as a new tap. | A drop-out is detected on the first scan that gets no acknowledgement, or that shows the PN532 restarted (a scan that runs out of time although the reader is set to give up after 5 retries). For up to 5 s the reader keeps reporting ready while it re-wakes the PN532 every 250 ms. The LEDs, the waiting tap and its decision, and the badge on the reader are unchanged, and queued writes wait. Only a longer outage becomes a fault. Status reports `recovering`, `recoveries` and `disconnects`. |
| A loose wire looked exactly like a silent PN532 (`no_response`): Wire's internal pull-ups hide an open line. | On a failed start the reader briefly pulls SDA, SCL and the reset line down. The module's pull-ups win on a connected wire. Faults `no_power`, `sda_open`, `scl_open` and `i2c_open` name the wire; `pn532.wiring` has the raw result. A probe taken while the PN532 answers checks that the module has pull-ups; without them the probe is ignored (`trusted:false`). |
| After a wire fault the reader retried after up to 30 s. | Retries back off 1, 2, 3, then 5 s. After a wire or power fault the pull-ups are checked every 100 ms, and the PN532 starts 100 ms after they return. |
| A powered PN532 that stopped answering on an idle bus was never reset. | It gets a reset pulse (reset pin wired), at most once per 5 s. |

1.9.1 also reports Wi-Fi diagnostics in `/api/status`: `wifi_disconnects`, `wifi_last_disconnect_reason`, `wifi_bssid` and `wifi_channel`. It scans all channels and joins the strongest AP.

## What changed in 1.9.0

| Problem in 1.8.1 | 1.9.0 |
|---|---|
| Campus DHCP moves the reader; the Pi kept calling the old IP. | Point the controller at the reader's RIT DNS name instead of an IP. That name comes from the reader's RIT device registration (by MAC), not from the firmware, and its address follows the current DHCP lease: the big reader is `nfc-reader.device.rit.edu` (the record disappears while a reader is offline). Set the firmware hostname to the same name (`provision.py --hostname`) so mDNS and the admin page's `Host` check match. The signed state also reports `ip`. |
| Every update needed USB, and opening the port reboots the board. | Signed OTA over Wi-Fi (`controller/reader_admin.py ota`). A new image must prove itself within 5 minutes or the reader returns to the previous one. |
| A stuck task only flipped a flag; nothing recovered it. | The task watchdog (60 s) covers the NFC task and `loop()`. Reset reason, boot count and the last crash (task, PC) are reported. |
| The PN532 holding SCL low needed someone to notice. | `reader_fault` and `needs_power_cycle` in the signed state and the admin page. With an optional power-switch pin, the reader power-cycles the PN532 itself. |
| Anyone who could reach the reader could read the last badge UID and write tags. | With a link key the admin page hides UIDs and tag contents and cannot write, unless the controller opens a maintenance window. The controller state carries the UID sealed for the link-key holder. Browser routes check `Host`; writes check `Origin`. |
| Signatures covered only the body, in both directions. | Protocol 2 binds each signature to its direction, method and path. Once the controller's heartbeat uses it, the reader refuses protocol-1 requests. |
| One badge (a Type 2 SAK that never answers READ) wedged the PN532 on every tap: each new card's memory was read, the PN532 clock-stretched while waiting on the card, the ESP32 aborted the I²C transfer after 100 ms, and the PN532 held SCL low until unplugged. | A deployed reader reads only the UID and never sends a badge a memory command. I²C transactions get 1 s and are never cut short; a command's deadline is checked between transactions, and an expired command is cancelled with an ACK frame. |
| Tags were offered for writing without checking locks. | Writes require Classic key-A write access, or a valid NFC Forum container, no locks over pages 4–15 and AUTH0 above page 15 (from 1.5.0). Memory reads and these checks run only in workbench or maintenance mode. |
| The mini board's web server was pinned to CPU core 1, which the C3 does not have. | Pinned only on dual-core chips. |
| Each board reaches its controller differently. | Big: the Pi calls the reader (`/api/controller/*`). Mini: the reader polls the Pi's TLS gateway (`https://arbor.device.rit.edu:18443/v1/poll`), as its 1.7.1-c3-checkin build did. Default per board; override with `-DARBOR_DIRECT_TRANSPORT=0/1`. |

## Wiring

Disconnect USB power while changing wiring. Set the PN532 to I²C mode: **S1 ON, S2 OFF**. Power it from 3V3. The bus runs at 100 kHz to address `0x24`. Leave SCK, MISO, MOSI, SS, IRQ and RSTO unconnected.

| Signal | Big (GPIO) |
|---|---|
| PN532 VCC | 3V3 |
| PN532 RSTPDN | 19 |
| PN532 SDA | 17 (21 measured LOW on this board) |
| PN532 SCL | 22 |
| Red LED | 25 |
| Yellow LED | 26 |
| Green LED | 27 |

LEDs are active-HIGH, each through its own 100 Ω resistor.

### PN532 reset pin and power switch

A PN532 that holds SCL low is cleared only by a hardware reset or by removing its power; bus recovery cannot clock a held line, and an ESP32 restart does neither. 1.9 removes the known trigger (see the table above). Either of these lets the reader recover on its own:

- **Reset pin (preferred, one wire):** connect a GPIO to the PN532's `RSTPDN` input. The big build already uses GPIO 19; build with `-DARBOR_PN532_RESET_PIN=<gpio>` only for another pin, or `-1` for none. The pin is driven open-drain and pulled low for 50 ms. On the V3 breakout, check with a meter which header pin reaches `RSTPDN`. The pin labelled `RSTO` is a different signal.
- **Power switch:** switch the PN532's VCC through a high-side switch (P-MOSFET or load switch) on a free GPIO and build with `-DARBOR_PN532_POWER_PIN=<gpio>` (add `-DARBOR_PN532_POWER_ACTIVE_HIGH=0` for an active-low switch). The PN532 is switched off for 1 s.

Power the PN532 from **3V3** when the reset pin is used: on 5 V the big reader's PN532 restarted from reset with a surge that dropped the board off USB and rebooted it. Prove a wire with the self-test before relying on it: send `{"type":"test_pn532_reset"}` over USB serial; it prints `PN532_RESET_TEST ... result=pass` and the admin page shows "test passed".

The reader uses the reset pin first, then the power switch, whenever it finds SCL or SDA held low. With the reset pin wired, it also resets a PN532 that has power and connected wires but does not answer. With neither, `needs_power_cycle` tells you to unplug the reader for 5 s.

## Access LEDs

- **Red steady:** ready, waiting for a badge.
- **Red blinking (500 ms):** a tap is waiting for the controller's decision.
- **Green for up to 2 s:** the controller approved this scan.
- **Red flashes three times, then steady:** the controller denied this scan.
- **Red, yellow, green chase, then all three on (1 s cycle, 10 s):** identify.
- **Yellow blinking:** a fault: Wi-Fi failing, the reader down or restarting, no controller heartbeat for 3 s, a decision that never came, or an OTA upload in progress.

The obsidian board shows the same patterns on its LED bar, and beeps for decisions (see [Obsidian](#obsidian)).

A held badge produces one scan; it must leave the field before the same badge is scanned again. A decision counts only with a valid signature, a fresh counter and the matching scan ID, while the reader is healthy and the controller's last `ready:true` heartbeat is under 3 s old.

## Controller interface

All controller routes are HMAC-SHA256 signed with the 32-byte link key in NVS.

| Route | Purpose |
|---|---|
| `GET /api/controller/state` | Signed state: `session`, `scan_id`, `pending`, `uid_sealed`, `reader_ready`, `reader_fault`, `needs_power_cycle`, `last_counter`, `uptime_ms`, `ip`, `wifi_rssi`, `maintenance_ms`, `protocol`, `protocol_latched`, `commands`, and `device` (`board`, `hostname`, `reset_reason`, `boot_count`, `last_crash`, `ota`). |
| `POST /api/controller/command` | `controller_status`, `access_decision`, `identify`, `restart`, `maintenance` (`minutes` 1–30, or 0 to close). Each carries `session` and an increasing `counter`. |
| `POST /api/controller/ota` | Signed manifest line, then the image (see `ota_update.h`). Protocol 2 only. |

**Protocol 2** (`link_protocol.h`): requests carry `X-Arbor-Signature-V2: HMAC(key, "arbor/2 request\n" + method + "\n" + path + "\n" + body)`; replies carry `HMAC(key, "arbor/2 response\n" + path + "\n" + body)`. **Protocol 1** (1.8 and earlier) signs the bare body in `X-Arbor-Signature`. Until latched, the reader accepts either kind of request; replies are always signed both ways.

**Sealed UID:** `uid_sealed = hex(uid XOR HMAC(key, "arbor/2 uid\n" + session + "\n" + scan_id))`. `wifi_controller.unseal_uid` reverses it.

The same JSON messages also work over USB serial (115200 baud): `hello`, `provision_controller_key`, `set_hostname`, `access_decision`, `controller_status`. Serial is physical access and is not signed.

## Admin page

`GET /` serves the page; `GET /api/status` returns device, Wi-Fi, reader, scan, LED and tag state; `POST /api/write` writes a text/URL record to the tag in the field.

| Mode | When | Tag UID and data | Writing |
|---|---|---|---|
| Workbench | No link key | Shown | Allowed |
| Deployed (the page shows `Locked`) | Link key set | Hidden | Refused (403) |
| Maintenance | `maintenance` command, 1–30 min | Shown | Allowed |

```bash
python3 reader_admin.py --config wifi-controller.json maintenance 10
```

The page and API answer only to the reader's IP, `<hostname>`, `<hostname>.local` and `<hostname>.<domain>` (default domain `device.rit.edu`); any other `Host` gets 403. So the firmware hostname must equal the name in the RIT registration for the DNS name to reach the page (the IP always works). The page has no login or TLS.

## Supported tags

- Reads ISO/IEC 14443A UIDs from any card. The card type comes from the SAK byte: bit `0x08` means MIFARE Classic-compatible; SAK `0x00` with a 7-byte UID means NTAG/Ultralight.
- NTAG/Ultralight: reads and writes NFC Forum text/URL NDEF records in pages 4–15.
- Default-key MIFARE Classic: reads and writes a reader record (`NFCWEB01`, CRC-checked) in blocks 4–6. Not phone-readable NDEF.
- Writes are limited to 36 UTF-8 bytes and never touch block/page 0, sector trailers, keys, lock or configuration pages.

## Build

Pinned toolchain: Espressif Arduino core **3.3.12**, ArduinoJson 7.4.3, Adafruit PN532 1.3.4 (cold-start wake-up only).

```bash
arduino-cli core install esp32:esp32@3.3.12
arduino-cli lib install "ArduinoJson@7.4.3" "Adafruit PN532@1.3.4"
python3 tools/embed_web.py
python3 tools/build.py --out DIR
python3 tools/build.py --out DIR big
```

`embed_web.py` is only needed after editing `web/index.html`. `build.py` builds all three boards, or the ones named, into DIR. Always pass `--out`: without it, `build.py` writes into `dist/<version>/` and overwrites the released images.

`build.py` checks that `web_ui.h` holds exactly `web/index.html`. It compares the decompressed page rather than the gzip bytes, which depend on the zlib build (the committed file doesn't match Linux's output, so `embed_web.py --check` fails there).

`dist/<version>/arbor-reader-<version>-<board>.bin` is the application image, for OTA or for USB at `0x10000`. The big board uses the default layout (1.25 MB app slots; 1.9.1 uses 84%). The obsidian board uses the core's `min_spiffs` layout (1.875 MB app slots): NVS, otadata, the first app slot and the core-dump area are at the same addresses as in the default layout.

## Flash

USB flashing writes only the application and never erases NVS (saved Wi-Fi and the link key). Back up the whole chip first.

```bash
(umask 077; esptool --chip esp32 --port PORT read-flash 0 0x400000 reader-backup.bin)
esptool --chip esp32 --port PORT erase-region 0xe000 0x2000
esptool --chip esp32 --port PORT write-flash 0x10000 dist/1.9.1/arbor-reader-1.9.1-big.bin
```

Erasing `otadata` matters once a reader has taken an OTA update: the bootloader may be starting the second slot, and a USB write to `0x10000` would otherwise be ignored. For the obsidian board see [Obsidian](#obsidian).

The big board's USB auto-reset (DTR/RTS) also reboots it whenever its serial port is opened; keep USB as power only in normal operation. After flashing, wait about 5 s before opening the serial port: a reset during the PN532's wake-up can leave it holding the bus.

Later updates go over the air, from the folder on the Pi that holds the reader's controller:

```bash
python3 reader_admin.py --config wifi-controller.json ota arbor-reader-1.9.1-big.bin
```

The tool checks that the image is for the reader's board (the chip id, and on the ESP32-C3 the obsidian marker), uploads it, waits for the restart and reports `Verified` or `Rolled back`. While the image uploads (about 10–20 s) the reader can't answer the controller, so the LEDs show the yellow fault blink.

## Wi-Fi and hostname provisioning

```bash
python3 -m pip install pyserial
python3 provision.py --port /dev/cu.usbserial-0001 --ssid "Network name"
python3 provision.py --port /dev/cu.usbserial-0001 --skip-wifi --hostname nfc-reader-2
```

New Wi-Fi credentials are saved only after they connect; if they fail, the reader goes back to the saved network. The reader retries the saved network every 30 s and never waits for Wi-Fi to start NFC. A new hostname restarts the reader. Defaults: `nfc-reader` (big), `obsidian-reader` (obsidian). On the RIT network the DNS name comes from the device registration, so set the hostname to the registered name.

## Obsidian

The OBSIDIAN v0.5.5 board has an ESP32-C3-MINI-1 module, an NXP PN7160 NFC controller with a PCB antenna (I²C address `0x28`), a bar of ten WS2812B LEDs (D10–D19), a buzzer (BZ1), a Qwiic connector (J5), RESET (SW1) and BOOT (SW2) buttons, and a RUN/SVC slide switch (SW3). USB-C (J1) is its only power input and its programming port (native USB Serial/JTAG; there is no USB-UART bridge). It reaches the Pi like the big reader: the Pi's controller calls it over Wi-Fi (`/api/controller/*`). It reports `board: "obsidian"`, and its default hostname is `obsidian-reader`.

SW3 and the USB source decide whether the ESP32 runs. Moving SW3 resets it.

| USB source | SW3 | ESP32 |
|---|---|---|
| Default current (most USB-A ports and A-to-C cables) | RUN | Held in reset |
| Default current | SVC | Runs in USB_LIMITED (service mode; see [Power rules](#power-rules)) |
| 1.5 A or more | RUN or SVC | Runs normally; Qwiic power on |

### Pin map

| GPIO | Use |
|---|---|
| 0 | VSYS sense: ADC1_CH0 through a 220k/100k divider, VSYS = pin voltage × 3.2 |
| 1 | WS2812B data, through the U13 level shifter to D10 (chain index 0) … D19 (index 9) |
| 2 | Boot strap (10k pull-up), otherwise unused |
| 3 | Qwiic SDA, left as an input |
| 4 | PN7160 SDA |
| 5 | PN7160 SCL |
| 6 | USB_LIMITED input: HIGH on a default-current or unattached source, LOW on a 1.5 A or 3 A source |
| 7 | PN7160 VEN (enable, active high, 100k pull-down) |
| 8 | Boot strap (must read high at reset) and buzzer drive |
| 9 | Boot strap and BOOT button (SW2) |
| 10 | Qwiic SCL, left as an input |
| 18, 19 | USB D−, D+ |
| 20 | PN7160 IRQ (active high) |
| 21 | UART TX, on the unfitted header J4 only |

### Build

The board is the mini's FQBN plus `-DARBOR_BOARD_OBSIDIAN=1`:

```bash
python3 tools/build.py --out DIR obsidian
```

`build.py` passes the define through the core's `compiler.c.extra_flags` and `compiler.cpp.extra_flags` (one `--build-property` each). `build.extra_flags` stays as the core sets it, because it carries the C3's USB flags. By hand:

```bash
arduino-cli compile --fqbn esp32:esp32:esp32c3:CDCOnBoot=cdc,FlashMode=dio,PartitionScheme=min_spiffs \
    --build-property compiler.c.extra_flags=-DARBOR_BOARD_OBSIDIAN=1 \
    --build-property compiler.cpp.extra_flags=-DARBOR_BOARD_OBSIDIAN=1 .
```

`build.py` writes `arbor-reader-<version>-obsidian.bin`, `obsidian-bootloader.bin` and `obsidian-partitions.bin`. The board uses the mini's `min_spiffs` layout (1.875 MB app slots). The image holds the NUL-terminated marker `ARBOR-IMAGE-BOARD:obsidian`; `build.py` checks that the obsidian image has it and that the big and mini images don't. The obsidian firmware refuses an OTA image without the marker, and `reader_admin.py ota` refuses a mini image for an obsidian reader and an obsidian image for a mini, although both have chip id `0x0005`.

### Flash

Flash over USB-C. On a port that offers only default current, set SW3 to SVC first: in RUN, such a port holds the ESP32 in reset. esptool resets the C3 into download mode over native USB. If it can't connect, force download mode: hold BOOT (SW2), tap RESET (SW1), release BOOT.

A new board gets the bootloader, the partition table and the app:

```bash
esptool --chip esp32c3 --port PORT erase-region 0xe000 0x2000
esptool --chip esp32c3 --port PORT write-flash 0x0 dist/1.9.1/obsidian-bootloader.bin 0x8000 dist/1.9.1/obsidian-partitions.bin 0x10000 dist/1.9.1/arbor-reader-1.9.1-obsidian.bin
```

The C3's bootloader goes at `0x0` (the big board's at `0x1000`). With `otadata` erased, the bootloader starts the app at `0x10000`, so `boot_app0.bin` isn't needed.

A board that already runs ARBOR keeps its settings when only the app is written, as in [Flash](#flash):

```bash
(umask 077; esptool --chip esp32c3 --port PORT read-flash 0 0x400000 obsidian-backup.bin)
esptool --chip esp32c3 --port PORT erase-region 0xe000 0x2000
esptool --chip esp32c3 --port PORT write-flash 0x10000 dist/1.9.1/arbor-reader-1.9.1-obsidian.bin
```

Later updates go over the air: `python3 reader_admin.py --config wifi-controller.json ota arbor-reader-1.9.1-obsidian.bin`. Only the over-the-air path checks the board marker. Over USB nothing checks which board an image is for, so flash only the `-obsidian` files.

### USB provisioning

`provision.py` works as on the other boards (see [Wi-Fi and hostname provisioning](#wi-fi-and-hostname-provisioning)); the port is the board's native USB port.

In USB_LIMITED (a default-current port with SW3 in SVC) Wi-Fi stays off. The reader saves the credentials without joining and prints `WIFI_CREDENTIALS_SAVED`, then `WIFI_SAVED_FOR_LATER reason=usb_limited`. `provision.py` then prints `RESULT_WIFI=saved_for_later` instead of `RESULT_IP=...` and goes on with `--link-key` and `--hostname`. `WIFI_CREDENTIALS_SAVE_FAILED` is still an error. On a 1.5 A source the reader starts in normal mode and joins the saved network.

### Bring-up commands

Steps 7, 8, 9 and 12 of the design report's bring-up plan (§7.3) have USB serial commands (115200 baud, one JSON line, like `{"type":"test_pn532_reset"}`). Each ends with an `OBSIDIAN_<name> result=…` line. USB serial stays on in normal mode, so run them on a source that offers 1.5 A with SW3 in RUN.

| Step | Command | Output |
|---|---|---|
| 7. Power monitor | `{"type":"obsidian_power"}` | `OBSIDIAN_POWER result=pass\|fail vsys_v=<x.xx> vsys_state=normal\|warning\|fault pin_mv=<n> usb_limited=0\|1` |
| 8. Light bar | `{"type":"obsidian_led_test","channels":20,"load":"field","hold_ms":3000}` | `OBSIDIAN_LED_TEST result=pass\|fail load=... cap=... requested=... lit=... hold_ms=...` |
| 9. Buzzer | `{"type":"obsidian_beep"}` | `OBSIDIAN_BEEP result=pass\|fail hz=4000 duty_pct=50 ms=200` |
| 12. NFC self-test | `{"type":"obsidian_selftest"}` | `OBSIDIAN_SELFTEST result=pass\|fail current_ma=<x.x> agc=<n> band=... txldo_v=3.3\|3.0 samples_ma=a,b,c baseline_ma=<x.x> baseline_agc=<n>` |

- **Step 7:** `pass` means `vsys_state=normal` and `usb_limited=0`. Compare `vsys_v` with a multimeter on VSYS; at idle it should be at least 4.20 V.
- **Step 8:** `load` is `field` (NFC field on), `buzzer` or `none`. The reader lights `channels` LED colour channels, clipped to the cap for that load (20 for `field`, 27 for `buzzer`, 30 for `none`, 0 in USB_LIMITED), and holds the load for `hold_ms` (100–10000 ms; at most 1000 ms with `buzzer`). Channels light in chain order: red, green, blue of D10, then D11, and so on. It fails in USB_LIMITED, or when the NFC field couldn't be started for `load=field`. Run it with `"channels":20,"load":"field"` and with `"channels":27,"load":"buzzer"`.
- **Step 9:** one 200 ms beep at 4 kHz, 50% duty, with the NFC field off. In USB_LIMITED it prints `result=fail` with `reason=usb_limited` and stays silent.
- **Step 12:** `pass` means `band=ok`. `current_ma` is the median of the three `samples_ma`. Then read a card. Add `"reset_baseline":true` after changing C34/C35: it clears the stored first-boot baseline and the 3.0 V TXLDO drop, measures again and stores the new baseline.

| `band` | Driver current |
|---|---|
| `ok` | 150–245 mA |
| `borderline` | 245–250 mA; TXLDO drops to 3.0 V |
| `overload` | above 250 mA (a wrong part); TXLDO drops to 3.0 V |
| `detuned` | 110–150 mA (about 5–15% less range) |
| `severely_detuned` | below 110 mA (metal nearby or wrong parts) |
| `unavailable` | no measurement |

The band comes from these fixed thresholds. The stored baseline is only reported.

### Power rules

- **USB_LIMITED** (GPIO6 HIGH) means the source offers only default USB current: 90 mA is guaranteed, and the board's service-mode load is 57 mA. The reader keeps the NFC controller off (VEN low), turns the LEDs off (one all-zero frame, then GPIO1 held low), keeps Wi-Fi and BLE off, runs the CPU at 80 MHz and doesn't beep. It checks GPIO6 at boot and keeps watching it. With Wi-Fi off, only serial reports the fault (`OBSIDIAN_FAULT usb_limited=1 ...`), and the reader takes no badges. Once USB_LIMITED has been clear for 1 s, the reader restarts into normal mode.
- **LED caps:** any non-zero colour channel counts as lit. At most 20 channels are lit with the NFC field on, 27 while the buzzer runs, 30 otherwise and 0 in USB_LIMITED. These are hard limits in the code. With the no-beep-while-the-field-is-on rule, they keep the board's peak input current under 1028 mA, 90 % of the charger chip's minimum input limit (1142 mA).
- **LED bar:** the green zone is D10–D12 (chain index 0–2), yellow D14–D15 (4–5) and red D17–D19 (7–9); D13 and D16 stay dark. Each zone shows what the big reader's LED of that colour shows (see [Access LEDs](#access-leds)).
- **Buzzer:** 4 kHz at 50% duty, with the output inverted so GPIO8 idles high. It never sounds with the NFC field on: polling stops, the buzzer sounds, and the next poll waits at least 2 ms. No sound in USB_LIMITED. Approved: one 150 ms beep. Denied: two 80 ms beeps.
- **VSYS:** GPIO0, the average of 16 readings × 3.2. 4.20 V or more is normal; 3.90–4.20 V is a warning (a limited input or a weak cable); below 3.90 V is a fault.
- **Qwiic:** ARBOR doesn't use it. GPIO3 and GPIO10 stay inputs and are never driven.
- **GPIO20** is the PN7160 IRQ and also the C3's UART0 RX, so UART0 RX is never enabled. The console is native USB (`CDCOnBoot=cdc`); `board_profile.h` refuses an obsidian build without it.
- **GPIO8** is a boot strap that must read high at reset. The buzzer driver leaves it high at idle and through a reset.
- **PN7160 setup at every boot:** CORE_RESET and CORE_INIT; PMU_CFG set to CFG2 with TXLDO at 3.3 V, then read back; DPC off; the TX current limiter register isn't written, so it stays at the chip's default; the antenna self-test (median of three), banded by fixed thresholds. The first result is stored as a baseline and reported, not used for the band. A `borderline` or `overload` result drops TXLDO to 3.0 V, and the reader keeps 3.0 V on later boots until `reset_baseline`.
- **Status:** `/api/status` and the signed controller state carry `device.obsidian`: `power` (`usb_limited`, `fault`, `vsys_v`, `vsys_state`, `cpu_mhz`), `nfc` (`txldo_v`, `self_test` with `current_ma`, `agc`, `band` and `samples_ma`, and the stored `baseline`), `led_bar` (`lit_channels`, `cap`) and `buzzer` (`beeps`). In USB_LIMITED Wi-Fi is off, so neither can be read; serial prints `OBSIDIAN_FAULT usb_limited=1 ...`.

## Tests

```bash
python3 tools/test_firmware.py
python3 tools/test_gateway_trust.py
python3 tools/test_provision.py
node tools/test_admin_ui.cjs
python3 controller/test_wifi_controller.py
```

In order: the sketch code under ASan/UBSan (controller link, OTA, Wi-Fi, recovery, LEDs, PN532); the gateway certificate and `direct_trust.h` tool (needs openssl); the provisioning helper's serial dialogue; the admin page logic; and the Pi controller with `reader_admin.py`. `build.py` checks that `web_ui.h` matches `web/index.html` on every build; `embed_web.py --check` compares gzip bytes and fails on Linux (see [Build](#build)).

`test_firmware.py` compiles with `clang++`. With only g++ installed, run `CXX=g++ python3 tools/test_firmware.py`. It needs ArduinoJson 7 (`ARDUINOJSON_SRC` or the arduino-cli library folder). The signing and sealing vectors are shared by the C++ and Python suites. The tests run on the host with stubbed hardware. They don't cover tag reads and writes, Wi-Fi, OTA on a real chip or the NFC chip's wake-up.

## NVS keys (namespace `fieldnote`)

The namespace keeps its original name so existing readers keep their settings. Do not rename it.

| Key | Contents |
|---|---|
| `wifi` | Saved Wi-Fi credentials |
| `ctlkey` | Controller link key |
| `proto` | Protocol-2 latch |
| `host`, `domain` | Hostname and DNS domain |
| `boots` | Boot counter |
| `crash`, `crashboot` | Last core dump seen, and the boot that first saw it |

## Upgrading a reader from 1.8

1. **Controller first.** Install `controller/wifi_controller.py` on the Pi in place of the running one, and set `"reader_url"` in its config to the reader's RIT DNS name (`http://nfc-reader.device.rit.edu` for the big reader). It still works with 1.8 readers (protocol 1, clear UID), so this step changes nothing on its own except the address.
2. **Flash 1.9.1 over USB once** (see [Flash](#flash)). Wi-Fi and the link key stay in NVS. The existing partition table already has two OTA slots.
3. Within a second the controller's first protocol-2 heartbeat (`controller_status`) latches the reader: from then on it refuses protocol-1 requests and stops sending the UID in clear. Only the heartbeat latches; `reader_admin.py` commands and OTA do not, so using the tool before step 1 cannot lock out an old controller.
4. Once every reader runs 1.9, add `"require_protocol_2": true` to the controller config. Without it, an attacker on the network path who strips the protocol-2 headers could keep the link on protocol 1.
5. Later updates go over the air (see [Flash](#flash)).

Re-pairing (provisioning a new link key over USB) clears the protocol latch.

Replies always carry both signatures, so read-only protocol-1 clients (the gateway console's `fetch_reader_state`) keep working after the latch. Its `identify` and `restart` buttons send protocol-1 commands, which a latched reader refuses (401) until the console signs with protocol 2.

## Development board (mini)

The mini is an ESP32-C3 SuperMini with a PN532 V3, built during development. It polls the Pi's TLS gateway (`https://arbor.device.rit.edu:18443/v1/poll`) instead of being called by the Pi.

| Signal | Mini (GPIO) |
|---|---|
| PN532 VCC | 3V3 |
| PN532 RSTPDN | 4 (the default reset pin) |
| PN532 SDA | 0 |
| PN532 SCL | 1 |
| Red LED | 7 |
| Yellow LED | 6 |
| Green LED | 5 |

- **Hostname:** default `nfc-reader-mini`. At RIT its registered name is `minireaderarbor` (`minireaderarbor.device.rit.edu`); set it with `provision.py --port PORT --skip-wifi --hostname minireaderarbor`.
- **Flash:** as in [Flash](#flash), with `--chip esp32c3`. `arborctl flash-esp32` (in `hardware/orange-pi-image/`) writes the app only and doesn't erase `otadata`, and `arborctl` isn't installed on the Pi in service; use `esptool`.
- **Partition layout:** the mini includes the HTTPS client for the gateway and uses the core's `min_spiffs` layout (1.875 MB app slots; 1.9.1 uses 69%). Moving to it keeps saved settings. A mini still on the default layout refuses the larger OTA image (`IMAGE_TOO_LARGE`) without harm; move it once over USB, writing `mini-partitions.bin` at `0x8000` together with the app at `0x10000`.

### Changing the gateway's name or certificate

The mini reaches the Pi only at the URL and certificate compiled into it (`direct_trust.h`). The 1.9.1 release has `https://arbor.device.rit.edu:18443/v1/poll` and a certificate for `arbor.device.rit.edu` and `129.21.29.18`. Off the RIT network that name doesn't lead to the Pi, so a mini on another network can't reach a gateway until it is rebuilt and reflashed. See what a header trusts, and until when:

```bash
python3 tools/gateway_trust.py show
```

**Expiry.** The released certificate expires on **2027-10-16** (22:15:42 UTC). The 3.3.12 core builds the C3's TLS library without date checks (`CONFIG_MBEDTLS_HAVE_TIME_DATE` is off; `mbedtls_x509_time_is_past` always returns 0), so 1.9.1 doesn't enforce that date. A later core may check dates, so replace the certificate before then. The Pi's own TLS check in `deploy/reader/install_setup.py` does check dates.

`tools/gateway_trust.py` needs only `python3` and `openssl`. The private key is made on the Pi and stays there. Only the certificate, which is public, goes into the firmware.

1. **Choose the name or address.** It must lead to the Pi on the network the mini uses. Either a DHCP reservation for the Pi plus a DNS name for it on the router (check with `ping` and the name from another device on the same Wi-Fi before you flash), or, if the router can't add names, the Pi's reserved IPv4 address: give it to `new-cert` with `--ip` and use it in `write-header`'s URL, for example `--url https://192.168.1.20:18443/v1/poll`. The reader checks IP addresses in certificates too. `--name` is still required either way: with no DNS entry, give any name (such as `arbor-gateway.lan`), and use the IP URL rather than the name URL `new-cert` prints.

2. **On the Pi, make the key and certificate.** Run this as `orangepi` (not root), into a new folder. It refuses to overwrite existing files, so the running gateway's files are safe.

   ```bash
   python3 gateway_trust.py new-cert --name arbor-gateway.lan --ip 192.168.1.20 \
       --out-dir ~/arbor-reader-ingest/direct-tls-new
   ```

   This makes `server.key` (EC P-256, owner-only, never printed) and a self-signed `server.crt` with the same extensions as the released one: CN and DNS name `HOST`, any `--ip` addresses, `CA:TRUE`. It is valid for 10 years (3650 days) by default; `--days N` changes that. The output shows the exact dates. `gateway_trust.py` is a single file: copy it to the Pi from `firmware/arbor_reader/tools/`.

3. **On the build computer, regenerate the header.** Copy only `server.crt` from the Pi (`scp orangepi@PI:~/arbor-reader-ingest/direct-tls-new/server.crt .`), then:

   ```bash
   python3 tools/gateway_trust.py write-header --cert server.crt --url https://arbor-gateway.lan:18443/v1/poll
   python3 tools/gateway_trust.py show
   ```

   It refuses a URL whose host isn't in the certificate, an expired certificate, a file containing a private key, and a certificate that isn't self-signed. The released header is kept as `direct_trust.h.released`; copy it back over `direct_trust.h` to undo. Keep the new `direct_trust.h` and `server.crt` (public) with the project's files, and the Pi's `server.key` on the Pi and in the gateway's private backup (nowhere else; it's needed to rebuild the gateway without reflashing every mini): every future mini for that gateway needs this same build (commit the header too if you work in a git clone).

4. **Build the mini image** into its own folder, so the released images in `dist/` stay untouched:

   ```bash
   python3 tools/build.py --out ~/arbor-mini-build mini
   ```

5. **Back up and flash the mini over USB**, as in [Flash](#flash), with `--chip esp32c3` and the new image. Wi-Fi, the link key and the hostname stay in NVS, and the Pi's reader profile stays valid.

   ```bash
   mkdir -p -m 700 ~/arbor-reader-backups
   (umask 077; esptool --chip esp32c3 --port PORT read-flash 0 0x400000 ~/arbor-reader-backups/mini-before-new-cert.bin)
   esptool --chip esp32c3 --port PORT erase-region 0xe000 0x2000
   esptool --chip esp32c3 --port PORT write-flash 0x8000 ~/arbor-mini-build/mini-partitions.bin 0x10000 ~/arbor-mini-build/arbor-reader-1.9.1-mini.bin
   ```

   Writing the partition table too is harmless if the mini already has it, and needed if it's still on the default layout (the rebuilt image is too big for that layout's app slot). It keeps saved settings, as above.

   If the mini is moving to a new Wi-Fi network, set it now with `provision.py --ssid` (see [Wi-Fi and hostname provisioning](#wi-fi-and-hostname-provisioning)).

6. **Switch the gateway on the Pi.** Its private host config is the `--config` path in `systemctl --user cat arbor-reader-network`. In that file, set `"tls_cert"` and `"tls_key"` to the new `server.crt` and `server.key` (full paths), and keep the file owner-only. Write down the old values, which are your rollback. Then run `systemctl --user restart arbor-reader-network` and `systemctl --user status arbor-reader-network`. Don't run `install_setup.py --apply` with a `legacy_config` afterwards: that check refuses a different certificate. (Its TLS readiness check uses the certificate's own first DNS name.)

7. **Verify.**
   - On the Pi (for an IP address, use `-verify_ip` instead of `-verify_hostname`): `openssl s_client -connect 127.0.0.1:18443 -servername HOST -verify_hostname HOST -CAfile ~/arbor-reader-ingest/direct-tls-new/server.crt -verify_return_error </dev/null` prints `Verify return code: 0 (ok)`.
   - On the mini, `http://<mini IP>/api/status` shows `direct_gateway.endpoint` as the new URL, `clock_ready: true`, a small `last_reply_age_ms` and rising `polls`. `reason: waiting_wifi_key_or_clock` means no Wi-Fi, no saved link key, or no network time: check Wi-Fi, the link key (`provision.py --skip-wifi --link-key`), and that it can reach `time.cloudflare.com`, `pool.ntp.org` or `time.google.com`. A link key that doesn't match the Pi's profile shows as `https_or_reply_invalid` instead. `https_or_reply_invalid` means the TLS check or the signed reply failed, for example because the Pi still serves the old certificate.
   - The website's Reader access page shows the reader online, and a test badge tap gets a decision.

**One certificate at a time.** The old certificate keeps working until the mini is reflashed. A reflashed mini trusts only the new one. Between steps 5 and 6 the mini shows the yellow fault blink, so do them together. To roll back, put the old `tls_cert`/`tls_key` back, restart the gateway, and flash `dist/1.9.1/arbor-reader-1.9.1-mini.bin` at `0x10000` after erasing `otadata`, as in [Flash](#flash); or restore the whole-chip backup at offset 0 (`esptool --chip esp32c3 --port PORT write-flash 0 ~/arbor-reader-backups/mini-before-new-cert.bin`). The released image finds the Pi only as `arbor.device.rit.edu`, so off RIT's network the rollback also needs a local DNS entry for that name pointing at the Pi. For a renewal under the **same** name, you can avoid the gap: build with `--also-trust` and the current certificate, flash, then switch the Pi.

```bash
python3 tools/gateway_trust.py write-header --cert new.crt --also-trust old.crt --url https://arbor.device.rit.edu:18443/v1/poll
```

The reader then accepts either certificate. Both must cover the URL's host; the tool refuses one that doesn't. The core parses every certificate in `kDirectGatewayCa` (`mbedtls_x509_crt_parse` in `setCACert`).
