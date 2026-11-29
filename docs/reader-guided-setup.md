# Guided reader setup

## Administrator flow

1. Plug a supported ESP32-C3 mini reader (firmware 1.7.1-c3-* or 1.9.1; see [Supported hardware](#supported-hardware-and-recovery)) into the Orange Pi using a USB data cable. At the studio, flash the mini with the studio build first ([HARDWARE-GUIDE.md](HARDWARE-GUIDE.md#moving-the-readers-and-gateway-to-the-studio), step 5); the released image only finds the Pi at RIT. The Reader access page shows a new-reader notice; on its **Readers** tab, **Add reader** lists devices reported by the Pi.
2. Select a device, enter its name, choose the building/room/machine, and provide Wi-Fi details. Select **Use saved Wi-Fi** only when its saved connection already works. Network advertisements appear as hints but require USB to complete first-time pairing.
3. **Connect reader** starts a server-tracked job: private recovery backup → Wi-Fi → unique device pairing → NFC/server verification. Close and reopen to resume viewing progress. No manual reader ID, credential copying, terminal or firmware source editing is part of this flow.
4. The reader becomes enabled only after the newly generated backend credential has authenticated a fresh heartbeat and the bound gateway has verified a fresh, HMAC-authenticated poll with the PN532 ready. Then test a physical card; all existing membership, reservation, training and waiver rules still apply.
5. To set a reader up again (new Wi-Fi, a reset or a move), plug it back into the Pi. **Add reader** lists it as "Set up as <name>". The new setup creates a new reader; the old one keeps its settings until the new setup finishes and is then turned off. A failed or cancelled attempt leaves it as it was. To only change the room, door or machine a reader serves, use **Manage** on the Readers list.

The dialog uses the existing Modal, management form, buttons, badges, fonts and colors. Manual registration remains under **Advanced manual setup**, for operator-managed legacy installations.

## Discovery and trust

The hosted website cannot scan the administrator's LAN. An unprivileged Pi agent reports stable USB hardware fingerprints and local mDNS `_http._tcp` advertisements from `nfc-reader` devices running 1.6.x or 1.7.x firmware (1.9.1 readers appear only through USB). Network probes are read-only, bounded, non-redirecting and restricted to the Pi's attached IPv4 subnets. Advertisements alone never establish device ownership or receive credentials. The USB identity is hashed; raw USB serial numbers and card UIDs are not sent in discovery reports.

`POST /api/devices/setup/poll` uses a **dedicated host credential**, not a member session or an existing access-reader secret. Each request signs the exact timestamp/newline/body and has a 15-second clock window. A transactionally locked, strictly increasing signed timestamp and fresh report ID reject captured-frame replays without accumulating a per-heartbeat receipt table. Client timestamps remain monotonic across same-millisecond requests; ordinary restart uses the current synchronized clock. A backward clock jump fails closed until time synchronization recovers.

Only administrators (the `reader:update` permission, migration 059) with valid CSRF may start/cancel jobs; other staff can watch discovery but the Add reader button is off for them. Reader IDs and independent 32-byte backend/link secrets are generated automatically. Browser responses and audit records contain no signing secret or Wi-Fi password. Wi-Fi job data is encrypted at rest, delivered only to its authenticated Pi over HTTPS, and cleared on completion, cancellation, failure or when expiry is processed by a poll/status read. Jobs expire after 20 minutes; disconnected devices cannot start setup. Provisional/failed attempts stay disabled and are hidden from the normal reader list while their history remains available in setup/audit records.

The TLS listener supports independent HMAC/backend identities per device. Profile activation preserves replay counters; a stale status from a previous pairing cannot verify the new key. Lost acceptance replies retain the paired profile rather than incorrectly rolling back a committed setup. Recovery and retries on the same USB device execute in order, while another device has an independent worker.

## Supported hardware and recovery

Guided USB setup accepts two kinds of ESP32-C3 mini reader. The Pi identifies the firmware from its own startup output before it backs up or writes anything; anything else is refused with `unsupported_firmware`.

| | Firmware 1.7.1-c3-* (retained Fieldnote build) | Firmware 1.9.1, mini board (`firmware/arbor_reader/`) |
|---|---|---|
| How it is recognised | `FIELDNOTE version=1.7.1-c3-… chip=ESP32-C3 sda=0 scl=1` | `ARBOR version=1.9.1 board=mini chip=ESP32-C3 sda=0 scl=1`, or its `reader_session` line (`version` 1.9.1, `board` mini). If both lines were missed while the USB port reconnected, and the reader printed `PROVISION_AVAILABLE command=ARBOR WIFI`, the Pi sends the read-only `{"type":"hello"}` query and checks the reply |
| New Wi-Fi details | Only when its saved connection has failed (it prompts by itself). With a working network, choose **Use saved Wi-Fi** or the job stops with `wifi_already_connected` | Always: the Pi sends `ARBOR WIFI`, waits for `READY_FOR_WIFI`, then sends the network name and password. It waits for `WIFI_CONNECTING`, `WIFI_CONNECTED`, `IP=` and `NFC_WEB_READY` from this attempt. The reader saves the new details only if they connect; if they don't, it goes back to its saved network |
| Network names it can't take | — | One equal to `ARBOR WIFI` or starting with `{` (the reader would read it as a command) |
| PN532 check before pairing | `PN532_READY` on USB | Not required on USB (that line can print before the Pi reopens the port); the reader-ready check during verification covers it |
| Link key | `{"type":"provision_controller_key","key":…}` over USB; must answer `controller_key_configured` with `configured: true` | Same message and reply |
| How it then reaches the Pi | Polls the Pi's TLS gateway on port 18443 | Same: the gateway URL compiled into it (`https://arbor.device.rit.edu:18443/v1/poll` in the released image), same signed `reader_poll` / `gateway_reply` messages, same pinned certificate. It needs the network time (NTP) before it starts polling |

Both use PN532 SDA0/SCL1 and LEDs R7/Y6/G5. Version 1.9.1 is matched exactly; another 1.9.x version is refused until its serial messages have been checked against this code. Big readers (classic ESP32) are refused: the Pi calls those readers rather than being polled by them, so they are added by hand (docs/HARDWARE-GUIDE.md §7). This is not a factory-blank flashing wizard, an enterprise Wi-Fi/EAP provisioner or an arbitrary TLS-host migration tool. Existing classic ESP32 readers/services remain untouched.

**The 1.9.1 path has been tested only in unit tests** (`deploy/reader/test_setup_arbor.py`), against a fake serial port that answers with the firmware's own messages, and against the gateway with the firmware's poll format. It has not yet been run on a real reader.

Before provisioning, the Pi saves a private full-flash backup and verifies its partition checksum, C3 image identity and original NVS layout (1.9.1's mini partition table keeps NVS at 0x9000 and the first app slot at 0x10000, so the same check applies). Firmware, bootloader, partition table and eFuses are never rewritten. Failed/cancelled provisioning removes the new gateway profile and restores **only original NVS**, using the stable USB by-id identity and checked flash verification. When the device was already set up as a reader, the Pi keeps that reader's gateway profile in the job's private folder and puts it back once NVS is restored, including when the cancellation, expiry or failure arrives after pairing. A disconnected board can prevent recovery; the UI then explicitly reports that settings need recovery, rather than claiming success. Keep private backups; never publish them or include them in archives/PRs. Backup/restore subprocess output is private too.

No fake card, lease, enrollment or entitlement is created during setup verification.

## One-time operator installation (not a normal administrator task)

Do not auto-deploy this over a running installation without its reviewed schema/host rollout.

1. Back up/rehearse and apply `029_reader_guided_setup.sql` through the existing owner migration process. Grant only the existing runtime role's necessary `SELECT,INSERT,UPDATE,DELETE` privileges on the three new `app_reader_setup_*` tables. The migration is additive; old readers/cards/bookings/policies are not rewritten. Identity/job changes are audited; routine liveness/counter updates do not flood the audit log.
2. Privately generate a dedicated host key. Configure the application with `ACCESS_SETUP_GATEWAYS_JSON` containing `{id,name,secret}` and store the matching secret in the Pi's owner-only `gateway_secret_file`. This host trust bootstrap happens once; **per-reader** keys are then automatic and never copied by staff.
3. Install `setup-requirements.txt` in an isolated Pi virtual environment. Copy the reviewed `deploy/reader` sources, existing TLS certificate/key and a private configuration based on `setup-host.example.json`. Do not change the firmware trust anchor or move a legacy profile to a different backend implicitly.
4. Run `install_setup.py --config /path/to/private-host.json` to validate without changing services. After review, run with `--apply` using the prepared virtual environment. It authenticates against the deployed application before switching listeners, adopts a matching legacy C3 profile, installs user services and preserves the prior service state for recovery. No sudo, root service or authorization popup is used. The already-working classic reader service is not edited/restarted.
5. Verify both user services, live discovery and an actual setup/card tap. The application rollout alone does **not** install the Pi agent.

User services are `arbor-reader-network.service` and `arbor-reader-setup.service`; the existing Pi user manager must already start at boot. If service activation fails, the installer stops the new units and restores the old C3 service's enabled/active state. For a deliberate host rollback, use `installation-before.json` to restore that state, retain backups/profiles for recovery and leave the classic reader service alone.

## Verification boundaries

Automated coverage includes real React → Express → PostgreSQL setup, dedicated gateway auth/CSRF/replays, concurrent starts, secret/privacy checks, new-reader heartbeat/PN532 gates, cancellation/expiry/staff revision changes, independent device keys/replays, stale pairing proof, lost acceptance replies, NVS-only rollback and per-device recovery ordering. Tests simulate the USB/Wi-Fi provisioning side; they do not imply a physical card was presented.

For 1.9.1 minis, `test_setup_arbor.py` covers: a new network on a reader with saved Wi-Fi (including the saved network connecting while the prompt is open), a first-boot reader, **Use saved Wi-Fi**, no saved Wi-Fi, a network that doesn't connect, a refused link key, network names the reader would misread, big/other-version readers refused before backup, identification when the startup banner is lost, the gateway accepting the firmware's poll, and verification accepting 1.9.1. Still to confirm on a real 1.9.1 mini: that the Pi catches the startup lines after the USB reset (otherwise it falls back to `hello`), the full backup → Wi-Fi → key → verified heartbeat sequence, the NVS restore after a failure, and the reader getting network time and reaching the gateway from campus Wi-Fi.

The owner-connected C3 was detected on the actual Pi and the new backup helper read and verified all 4,194,304 flash bytes with a valid C3/NVS layout, without writing settings. A real network/credential provisioning job and physical card acceptance remain deployment checks; no production migration, reader creation, Wi-Fi/key change or service cutover was performed while preparing this PR.
