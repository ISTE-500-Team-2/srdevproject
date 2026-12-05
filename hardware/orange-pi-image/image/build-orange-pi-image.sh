#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_DIR="$(cd -- "$SCRIPT_DIR/.." && pwd)"
FRAMEWORK_DIR="${ORANGEPI_BUILD_DIR:-$PROJECT_DIR/.build/orangepi-build}"
OUTPUT_DIR="${ORANGEPI_OUTPUT_DIR:-$PROJECT_DIR/.build/images}"
WORK_VOLUME="${ORANGEPI_WORK_VOLUME:-arbor-orangepi-work-1.0.8}"
DOCKER_BIN="${DOCKER_BIN:-docker}"
ADMIN_SSH_PUBLIC_KEY_FILE="${ARBOR_ADMIN_SSH_PUBLIC_KEY_FILE:-}"

if [[ -z "$ADMIN_SSH_PUBLIC_KEY_FILE" ]]; then
    echo "Set ARBOR_ADMIN_SSH_PUBLIC_KEY_FILE to the administrator's SSH public key." >&2
    exit 1
fi
if [[ ! -f "$ADMIN_SSH_PUBLIC_KEY_FILE" ]]; then
    echo "Administrator SSH public key not found: $ADMIN_SSH_PUBLIC_KEY_FILE" >&2
    exit 1
fi
if ! grep -Eq '^(ssh-ed25519|sk-ssh-ed25519@openssh.com|ssh-rsa) [A-Za-z0-9+/=]+( .*)?$' "$ADMIN_SSH_PUBLIC_KEY_FILE"; then
    echo "Administrator SSH public key is not a supported OpenSSH public key." >&2
    exit 1
fi

if [[ ! -x "$FRAMEWORK_DIR/build.sh" ]]; then
    echo "Orange Pi build framework not found at $FRAMEWORK_DIR" >&2
    echo "Clone https://github.com/orangepi-xunlong/orangepi-build (branch next) or set ORANGEPI_BUILD_DIR." >&2
    exit 1
fi

BOARD_REVISION="$(awk -F= '/^REVISION=/{gsub(/\"/, "", $2); print $2}' "$FRAMEWORK_DIR/external/config/boards/orangepi4pro.conf")"
if [[ "$BOARD_REVISION" != "1.0.8" ]]; then
    echo "Expected Orange Pi 4 Pro image revision 1.0.8, found $BOARD_REVISION" >&2
    exit 1
fi

"$DOCKER_BIN" build \
    --tag orangepi:latest \
    --file "$FRAMEWORK_DIR/external/config/templates/Dockerfile" \
    "$FRAMEWORK_DIR"

"$DOCKER_BIN" build \
    --tag arbor-orangepi-builder:1.0.8 \
    --file "$PROJECT_DIR/image/Dockerfile.builder" \
    "$PROJECT_DIR/image"

"$DOCKER_BIN" volume inspect "$WORK_VOLUME" >/dev/null 2>&1 \
    || "$DOCKER_BIN" volume create "$WORK_VOLUME" >/dev/null

# The Linux kernel has source files whose names differ only by case (for
# example xt_TCPMSS.c and xt_tcpmss.c). Keep the complete source and build tree
# on Docker's case-sensitive filesystem instead of a default macOS volume.
"$DOCKER_BIN" run --rm \
    --entrypoint /bin/bash \
    -v "$WORK_VOLUME:/root/orangepi" \
    arbor-orangepi-builder:1.0.8 \
    -lc 'if [[ ! -x /root/orangepi/build.sh ]]; then git clone --depth 1 --branch next https://github.com/orangepi-xunlong/orangepi-build.git /root/orangepi; fi'

"$DOCKER_BIN" run --rm \
    --entrypoint /bin/bash \
    -v "$WORK_VOLUME:/root/orangepi" \
    -v "$PROJECT_DIR:/project:ro" \
    -v "$ADMIN_SSH_PUBLIC_KEY_FILE:/run/secrets/arbor_admin.pub:ro" \
    arbor-orangepi-builder:1.0.8 \
    -lc '
        set -euo pipefail
        cd /root/orangepi
        revision=$(awk -F= '\''/^REVISION=/{gsub(/"/, "", $2); print $2}'\'' external/config/boards/orangepi4pro.conf)
        [[ "$revision" == 1.0.8 ]]
        for framework_patch in /project/image/patches/orangepi-*.patch; do
            if ! git apply --unidiff-zero --reverse --check "$framework_patch" >/dev/null 2>&1; then
                git apply --unidiff-zero --check "$framework_patch"
                git apply --unidiff-zero "$framework_patch"
            fi
        done
        mkdir -p userpatches/overlay
        rsync -a --delete --exclude .git --exclude .build --exclude output /project/ userpatches/overlay/
        install -m 0600 /run/secrets/arbor_admin.pub userpatches/overlay/image/arbor-admin.pub
        install -m 0755 /project/image/customize-image.sh userpatches/customize-image.sh
        install -d -m 0755 userpatches/u-boot/u-boot-sunxi
        install -m 0644 /project/image/patches/u-boot-gcc11-attributes.patch userpatches/u-boot/u-boot-sunxi/u-boot-gcc11-attributes.patch
        touch .ignore_changes
    '

"$DOCKER_BIN" run --rm --privileged \
    -e COLUMNS=120 \
    -e LINES=40 \
    -v /dev:/tmp/dev \
    -v "$WORK_VOLUME:/root/orangepi" \
    -v orangepi-cache:/root/orangepi/cache \
    -v orangepi-ccache:/root/.ccache \
    arbor-orangepi-builder:1.0.8 \
    BOARD=orangepi4pro \
    BRANCH=current \
    BUILD_OPT=image \
    RELEASE=bookworm \
    BUILD_MINIMAL=no \
    BUILD_DESKTOP=yes \
    DESKTOP_ENVIRONMENT=xfce \
    DESKTOP_ENVIRONMENT_CONFIG_NAME=config_base \
    DESKTOP_APPGROUPS_SELECTED= \
    CLEAN_LEVEL=make \
    KERNEL_CONFIGURE=no \
    COMPRESS_OUTPUTIMAGE=sha,img

mkdir -p "$OUTPUT_DIR"
"$DOCKER_BIN" run --rm \
    --entrypoint /bin/bash \
    -v "$WORK_VOLUME:/root/orangepi:ro" \
    -v "$OUTPUT_DIR:/export" \
    arbor-orangepi-builder:1.0.8 \
    -lc 'rsync -a --delete /root/orangepi/output/images/ /export/'

echo "Image artifacts copied to $OUTPUT_DIR"
