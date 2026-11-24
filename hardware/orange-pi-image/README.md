# Collaboratory Access Gateway

> Imported on 2026-11-23 from the team's separate gateway repository (branch `feat/arbor-big-reader`, commit `45cf53d3`). The Orange Pi in service was **not** built from this image: it runs Orange Pi 1.0.6 Bookworm with kernel 5.15, and `arborctl` is not installed on it. The reader firmware mentioned below has moved to [`firmware/arbor_reader/`](../../firmware/arbor_reader/README.md). See [docs/HARDWARE-GUIDE.md](../../docs/HARDWARE-GUIDE.md).

Orange Pi 4 Pro gateway image and kiosk dashboard for the ISTE 500 senior development project.

The gateway's current responsibility is deliberately narrow:

```text
PN532 NFC reader -> ESP32 -> USB serial -> Orange Pi 4 Pro -> Ethernet -> AWS
```

The Orange Pi provides a local operator display, observes the ESP32/reader connection, reports network and cloud readiness, and fails closed when authorization cannot be confirmed. It does not directly drive a physical lock in this build.

## Standalone ESP32 NFC workbench

`firmware/esp32_nfc_web/` contains **Fieldnote**, an alternate standalone firmware for the ESP32 + PN532 hardware. It connects directly to a trusted Wi-Fi network and serves a responsive local NFC read/write UI without requiring the Orange Pi gateway. It uses the PN532's I²C interface on GPIO 17/22 for the original ESP32 or GPIO 4/5 for an ESP32-C3 mini; do not combine these pinouts with the gateway SPI profile below.

Fieldnote limits writes to safe user-memory pages/blocks, verifies every write by reading it back, and leaves manufacturer IDs, MIFARE keys/trailers, and NTAG lock/configuration bytes untouched. That firmware was not imported; the current reader firmware is `firmware/arbor_reader/`.

## Image target

- Board: Orange Pi 4 Pro (Allwinner A733, 4 GB)
- Base: Orange Pi Debian 12 Bookworm XFCE
- Kernel: Orange Pi vendor Linux 6.6.98
- Image revision: 1.0.8
- UI: local Chromium kiosk at `http://127.0.0.1:8787`
- Network: wired Ethernet first; Wi-Fi is not configured
- Remote management: key-only SSH and private dashboard access over Tailscale

No AWS credentials, GitHub tokens, Tailscale auth keys, or other secrets are included in the image. The image installs the AWS CLI and supports a device-specific `arbor-device` profile that is enrolled after first boot.

## Remote management

The image creates a password-locked `arbor-admin` account from a build-time SSH public key. That key has passwordless `sudo`, so possession of the matching private key is equivalent to root access. SSH password authentication and direct root login are disabled. For straightforward classroom setup, SSH listens on port 22 over Ethernet or Wi-Fi and no host firewall is enabled. Tailscale is optional and can be enrolled after the board is reachable on the local network.

To add private remote access outside the local network, enroll the board once:

```bash
sudo arborctl enroll
```

The command prints a Tailscale authentication URL. Once enrollment finishes, connect from another device on the same tailnet:

```bash
ssh arbor-admin@collaboratory-gateway
```

The private HTTPS dashboard is configured automatically with Tailscale Serve. `sudo arborctl status` and `sudo arborctl dashboard` report the exact device and dashboard state.

The `arborctl` operator command also manages service logs and restarts, Debian updates, application deployment, AWS CLI enrollment, and explicit ESP32 firmware writes. Run `arborctl help` for the complete command list. Physical power, wiring, a failed boot, SD-card corruption, and an ESP32 that cannot enter its bootloader still require local intervention.

Configure a dedicated least-privilege AWS IAM identity on the device with:

```bash
sudo arborctl configure-aws
sudo arborctl aws-identity
```

The resulting AWS files are stored under `/home/arbor-admin/.aws` with user-only permissions. Do not copy an AWS root-user credential to the board.

## Repository layout

- `gateway/` - dependency-free local status service
- `dashboard/` - offline kiosk UI
- `firmware/` - standalone ESP32 firmware and embedded web UI
- `image/` - Orange Pi build customization and image-build helper
- `systemd/` - service definitions installed into the image
- `docs/` - physical wiring and bring-up notes
- `tests/` - local unit tests

## Local verification

```bash
python3 -m unittest discover -s tests -v
python3 gateway/server.py --port 8787
```

Open <http://127.0.0.1:8787>. The server binds to loopback by default so the operator UI is not exposed to the LAN.

## Build

The repeatable image entry point is:

```bash
ARBOR_ADMIN_SSH_PUBLIC_KEY_FILE=/absolute/path/to/id_ed25519.pub \
  ./image/build-orange-pi-image.sh
```

It expects Orange Pi's official `orangepi-build` checkout at `ORANGEPI_BUILD_DIR`, or `/private/tmp/orangepi-build` by default. See `image/README.md` before running it.
