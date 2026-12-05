# Orange Pi image build

This customization targets only Orange Pi 4 Pro revision 1.0.8, Debian Bookworm, and XFCE. The build script refuses a mismatched board image revision.

## Source provenance

Clone Orange Pi's official build framework into the project's ignored build directory:

```bash
git clone --depth 1 --branch next https://github.com/orangepi-xunlong/orangepi-build.git .build/orangepi-build
```

The relevant upstream board configuration is `external/config/boards/orangepi4pro.conf`. It identifies the A733/sun60iw2 board, supported Bookworm desktop build, and image revision.

The helper also applies the narrow `orangepi-bookworm-packages.patch`. Upstream revision 1.0.8 declares Bookworm support for this board but only fetches its required `sun60iw2_packages` bundle for Bullseye. The patch extends that existing fetch condition to Bookworm; it does not replace the board bootloader, kernel, or device tree.

`orangepi-arm64-host-tools.patch` enables Orange Pi's existing U-Boot post-processing step on an arm64 build host. The upstream step is limited to amd64 because its vendor packing tools are x86-64. On Apple silicon those same tools run under Docker's binfmt emulation with the compatibility loader below; the actual board target remains arm64.

The build also supplies `u-boot-gcc11-attributes.patch`. Orange Pi's 2018 U-Boot targets GCC 7 but the current build container supplies GCC 11; several newer diagnostics are otherwise promoted to fatal errors. The patch removes one contradictory `noreturn` annotation and keeps compiler warnings visible without treating them as fatal. It does not change boot logic or generated board configuration.

`CLEAN_LEVEL=make` prevents stale generated objects from crossing build attempts. The vendor branch still retains an x86-64 DTC after its standard clean target, so `Dockerfile.builder` exposes the x86-64 loader and libraries that Orange Pi's own upstream Dockerfile already installs. This allows the small set of vendor host tools to run through Docker's architecture emulation on Apple silicon.

The complete framework, kernel source, and compilation tree live in the named Docker volume `arbor-orangepi-work-1.0.8`. This is required on a default macOS filesystem because Linux contains distinct files such as `xt_TCPMSS.c` and `xt_tcpmss.c`; a case-insensitive host checkout collapses those names and cannot compile the kernel correctly.

The build container also mounts the Docker VM's `/dev` at `/tmp/dev`. Orange Pi's existing container-compatibility path uses that mount to mirror loop partition nodes (for example `/dev/loop0p1`) into the container while assembling the final disk image.

## Build output

Run:

```bash
ARBOR_ADMIN_SSH_PUBLIC_KEY_FILE=/absolute/path/to/id_ed25519.pub \
  ./image/build-orange-pi-image.sh
```

Expected artifacts are copied to `.build/images/`. The `.sha` file must validate the image before flashing.

The public key is injected at build time and is not committed to the repository. The matching private key must never be supplied to the build. For the classroom demo, key-only SSH is reachable on port 22 over the board's ordinary Ethernet or Wi-Fi connection and no host firewall is enabled. Tailscale remains optional for access outside the local network and uses its supported userspace mode because this board kernel does not provide `/dev/net/tun`.

The image customization:

1. installs Chromium, OpenSSH, Tailscale, AWS CLI, Git, rsync, and a dedicated ESP32 flashing environment;
2. copies the dashboard and dependency-free Python status service;
3. creates an unprivileged `arbor-gateway` service account;
4. binds the dashboard to loopback only;
5. enables the local service and XFCE kiosk autostart;
6. sets the hostname to `collaboratory-gateway`;
7. creates the password-locked, key-only `arbor-admin` account with passwordless sudo;
8. permits key-only SSH on port 22 over Ethernet or Wi-Fi without a host firewall;
9. generates unique SSH host keys on first boot;
10. configures the loopback dashboard as a private Tailscale Serve endpoint after enrollment;
11. embeds no private key, AWS credential, Tailscale auth key, or other reusable secret.

After the first Ethernet boot, connect as `arbor-admin` with the build-time SSH key and run `sudo arborctl enroll` once if off-LAN Tailscale access is wanted. Local-network administration works without enrollment.
