# Reader authorization and relay adapter

Existing physical PN532 firmware and receipt receiver are preserved. This module adds the application-facing piece, not a claim of installed hardware.

`AccessClient` signs the exact JSON body plus a fresh millisecond timestamp and UUID, uses HTTPS and a 1.8-second timeout, checks response reader/event identity, and caps authorization at both the absolute expiry and five seconds. Keep each reader's secret in a protected service configuration, never a command-line argument. Signing and the response checks live in `signed_decision.py`, which the wireless gateway's `BackendClient` also uses; keep it beside these scripts.

`RelayLease` accepts a verified `set_relay(allowed)` callback. It starts off, bounds each lease, and switches off on timeout/denial/expiry/close. `RenewingAccessSession` records the first scan once and revalidates every second without duplicating check-ins. A denied/revoked/offline session stops; a new card scan must create a fresh session. Only the adapter should translate allowed/denied into actual electrical polarity.

Integration example, after physically verifying the callback and using protected configuration:

```python
client = AccessClient(base_url, configured_reader_id, reader_secret)
relay = RelayLease(verified_hardware_callback)
session = RenewingAccessSession(client, relay, observed_card_uid)
try:
    if session.start():
        wait_for_machine_session_end()
finally:
    session.close()
```

A standalone Pi service must connect the real UART/USB/Wi-Fi scan transport to this adapter and serialize sessions per physical resource. It must not replay a previously granted response. Verify GPIO, LEDs, safe relay behavior and a hardware watchdog/interlock for process or host failure before actual actuation. Do not expose an unauthenticated scan endpoint or assume a GPIO pin from sample code.

Tests: `python3 -m unittest discover -s deploy/reader -v`. These use simulated callbacks only; no GPIO, card reader or production endpoint is touched.

## Reader health in the heartbeat

Gateways add a `health.reader` report to each signed heartbeat: whether the gateway can reach the reader, milliseconds since its last authenticated answer, and, when reachable, the reader's own `ready`, `doorState`, `uptimeMs`, `firmware`, `rssi` and `address`. Only well-formed values are sent; the backend stores invalid ones as null and never fails a heartbeat over telemetry. The classic bridge reports a reader it cannot reach on its normal heartbeat; the direct gateway reports a reader that stops polling at the same rate. Staff see the result in **Reader access → Readers**. Older gateways keep working and show as Online without detail.

## Reader setup and tap enrollment

Apply `027_reader_enrollment.sql` through the normal migration command before rolling out this version. Keep the existing `ACCESS_CARD_HASH_KEY` unchanged: it fingerprints NFC cards and encrypts stored reader credentials. A deployment with just this key can add its first reader in **Reader access → Readers**. `ACCESS_READERS_JSON` is optional; existing entries are imported once per ID, retaining their credentials. Later admin renames and disabled states take precedence over the environment. Removing an environment entry does not delete its reader: disable it in the admin screen.

The admin screen creates a reader ID and a one-time secret. Install both in the reader's protected service configuration. Names and enabled state can then be changed without a server redeploy. A disabled reader returns a denial on its next request, including lease renewals.

Call `client.status()` every 15 seconds while idle. It is a signed heartbeat, returns `mode` (`access`, `enroll`, or `disabled`) and an optional enrollment expiry, and never grants a relay lease. Display the enrollment indicator when mode is `enroll`; a failed heartbeat must not restore a previous access grant. A reader is shown online only if an authenticated heartbeat or decision arrived within the last 45 seconds. The adapter/service owns this scheduling, just as it owns the physical scan loop.

To enroll, staff choose a member and reader and start a two-minute scan session. The next **physical** tap is captured, access remains denied, and staff explicitly confirm the card and member. Changing member or leaving the workflow cancels the session when the request can reach the server; its server expiry remains the fallback. Lookup uses the same scan mode and shows current and previous assignments without assigning a card. While an assignment awaits confirmation, other taps cannot overwrite it or activate the resource. A scan cannot start while someone is using the reader (an unexpired grant decided in the last 10 seconds), because it would deny their next lease renewal and switch the door or machine off mid-session; the server answers `READER_IN_USE`.

Updated clients send `renewal: false` for a physical tap and `renewal: true` for lease renewal. `RenewingAccessSession` does this automatically. Legacy signed decisions continue working; only legacy `checkIn: true` calls can capture an enrollment, so old idle/renewal traffic cannot enroll a card. Upgrade the adapter for reliable heartbeat status and separation of physical tap history from renewals.

Raw NFC IDs are not stored. Events and assignments keep a keyed fingerprint plus the final four hexadecimal characters; older assignments show no suffix until replaced/reissued. Revoked assignments remain in history, and only one active assignment may own a fingerprint. Restoring the previous application code is possible with the additive reader tables left in place, but reintroducing the old all-history unique constraint requires resolving reissued-card history first; do not reverse this migration on populated data.

Building readers approve facility entry independently of room or equipment reservations. Active account access, a current membership/day pass, current facility policy signatures, building availability, and applicable minor supervision are still required. A physical approved tap records a building-only check-in with no room, equipment, or reservation grant. Room and equipment readers require their own current confirmed reservation, including its exact start/end boundaries, plus applicable training and equipment waivers. The website reports building eligibility; members still tap at the door or ask staff to record arrival.

The member overview and staff check-in use the selected building, preserving the member's current same-day visit by default. When no visit exists and more than one building is configured, a building must be chosen. Staff check-in sends that building explicitly; only an explicit building change transfers an existing visit and ends supervised minors' visits in the previous building. Previewing another building never records an arrival.

## Moving the gateway to another ARBOR site

`move_gateway.py` points the Orange Pi's gateway and readers at a different ARBOR website (for example from the RIT server to the studio's AWS site). It finds the configs from the `arbor-*` user services (their `--config` argument), so the dated folder names don't matter. It moves the host config, every reader profile in its `profiles` folder (the gateway ignores a profile whose `backendUrl` differs from the host's `backend_url`), the host's `legacy_config`, and each big-reader controller config. Add a config it missed with `--config PATH`.

Run it on the Pi as `orangepi`, not root, from the folder that holds `setup_agent.py` (the `WorkingDirectory` of `arbor-reader-setup`), with that installation's virtualenv Python. `check` and `apply` need its modules.

```sh
cd ~/arbor-reader-setup-YYYYMMDD/code        # copy move_gateway.py here first
PY=../venv/bin/python

$PY move_gateway.py plan --to https://NEW-SITE          # what would change; writes nothing (--json too)
$PY move_gateway.py gateway-key --out ~/gateway-entry.json
#   on the computer that runs the AWS tool:
#   AWS_PROFILE=arbor-agent npm run aws -- secret ACCESS_SETUP_GATEWAYS_JSON < gateway-entry.json
#   (if the upload or restart fails, retry with the same file; gateway-key again makes a new key)
$PY move_gateway.py check --to https://NEW-SITE         # does the new site accept the gateway and readers?
#   once it passes, delete gateway-entry.json on both computers
$PY move_gateway.py apply --to https://NEW-SITE
$PY move_gateway.py check                               # any time later
```

- `apply` checks the new site first and changes nothing if it rejects the gateway key or a reader (`--skip-precheck` moves anyway). It then stops the running services that use a changed file, backs up each file to `<file>.before-move-<UTC time>`, rewrites it owner-only, starts the services again and runs `check`. Running it again when everything already points at the new site changes nothing.
- `--reader-url CONFIG_PATH=http://ADDRESS` also changes that controller's `reader_url`, for when the big reader has a new address on the new network.
- `plan` also lists other files under the home folder, `/etc/arbor-gateway` and `/opt/arbor-*` that still mention the old site. The tool doesn't change those; look at each one.
- `check` failures: *doesn't know this gateway key* means the site's `ACCESS_SETUP_GATEWAYS_JSON` lacks this gateway (or the Pi's clock is off by more than 15 seconds); *website refused this reader's ID or secret* means, on a fresh database, the reader isn't there yet (add it again in the website); on moved records, check the reader exists there and the card key was copied, rather than adding it again; *can't reach the site* is a network or DNS problem on the Pi's side.
- `gateway-key` replaces the Pi's `gateway_secret_file` (backed up the same way). `arbor-reader-setup` reads that key only when it starts. Before the move, `apply` restarts it. If the configs already point at the new site, `apply` has nothing to change and restarts nothing, so restart it yourself (`systemctl --user restart arbor-reader-setup.service`) or run `gateway-key` with `--restart`. The AWS tool sets `ACCESS_SETUP_GATEWAYS_JSON` as a whole, so the file holds only this gateway.
- If the new site started from a fresh database, `check` and `apply` fail with *website refused this reader's ID or secret*. Add each reader again in the website, typing its old ID as the **Reader ID**. It shows a one-time secret: save the secret on the Pi in a file by itself, then run

  ```sh
  $PY move_gateway.py reader --config PATH --id NEW_READER_ID --secret-file FILE --to https://NEW-SITE
  ```

  PATH is a reader profile (`profiles/usb-<24 hex>.json`, where it sets `readerId` and `readerSecret`) or a big-reader controller config (it sets `backend_reader_id` and writes the secret to its `backend_reader_secret_file`). With `--to`, it first checks the new ID and secret against that site and changes nothing if the site rejects them (`--skip-precheck` writes anyway). It then backs up and rewrites the files the same way `apply` does, restarts only the services that use them, and checks the reader again. Delete FILE afterwards. Until `apply` moves the configs, that reader no longer works with the old site, so run `apply` straight after the last `reader`.
- The backups contain reader secrets. Delete them once the move works. To undo the whole move, put back the private copy of the Pi's setup made before the move (see the hardware guide). If you use the `.before-move-*` files instead, a file changed more than once (for example by `reader` and then `apply`) has several: restore the earliest one, which predates the move. Stop the services that use the files first and start them again afterwards.
- Only the website address changes. The mini reader still polls the Pi at the address and TLS certificate compiled into its firmware.
- Exit codes: 0 done, 1 failed, 3 a person must act (the message says what).
