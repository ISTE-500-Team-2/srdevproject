#!/bin/bash
set -euo pipefail

RELEASE="${1:-unknown}"
BOARD="${3:-unknown}"
BUILD_DESKTOP="${4:-no}"

if [[ "$RELEASE" != "bookworm" || "$BOARD" != "orangepi4pro" || "$BUILD_DESKTOP" != "yes" ]]; then
    echo "Refusing unexpected image target: release=$RELEASE board=$BOARD desktop=$BUILD_DESKTOP" >&2
    exit 1
fi

export DEBIAN_FRONTEND=noninteractive
apt-get update
apt-get install -y --no-install-recommends ca-certificates curl
install -d -m 0755 /usr/share/keyrings /etc/apt/sources.list.d
curl --fail --silent --show-error --location \
    https://pkgs.tailscale.com/stable/debian/bookworm.noarmor.gpg \
    --output /usr/share/keyrings/tailscale-archive-keyring.gpg
curl --fail --silent --show-error --location \
    https://pkgs.tailscale.com/stable/debian/bookworm.tailscale-keyring.list \
    --output /etc/apt/sources.list.d/tailscale.list
apt-get update
apt-get install -y --no-install-recommends \
    awscli chromium git openssh-server python3-venv rsync sudo tailscale \
    unclutter x11-xserver-utils

sed -i 's|^FLAGS=.*|FLAGS="--tun=userspace-networking"|' /etc/default/tailscaled

python3 -m venv /opt/arbor-tools
/opt/arbor-tools/bin/python -m pip install --no-cache-dir --upgrade pip setuptools
/opt/arbor-tools/bin/python -m pip install --no-cache-dir esptool==5.3.1

install -d -m 0755 /opt/arbor-gateway/gateway /opt/arbor-gateway/dashboard
install -m 0755 /tmp/overlay/gateway/server.py /opt/arbor-gateway/gateway/server.py
install -m 0644 /tmp/overlay/dashboard/index.html /opt/arbor-gateway/dashboard/index.html
install -m 0644 /tmp/overlay/dashboard/styles.css /opt/arbor-gateway/dashboard/styles.css
install -m 0644 /tmp/overlay/dashboard/app.js /opt/arbor-gateway/dashboard/app.js

if ! getent group arbor-gateway >/dev/null; then
    groupadd --system arbor-gateway
fi
if ! id arbor-gateway >/dev/null 2>&1; then
    useradd --system --gid arbor-gateway --home-dir /nonexistent --shell /usr/sbin/nologin arbor-gateway
fi

install -m 0644 /tmp/overlay/systemd/arbor-gateway.service /etc/systemd/system/arbor-gateway.service
install -m 0644 /tmp/overlay/systemd/arbor-remote-configure.service /etc/systemd/system/arbor-remote-configure.service
install -m 0644 /tmp/overlay/systemd/arbor-ssh-hostkeys.service /etc/systemd/system/arbor-ssh-hostkeys.service
install -m 0644 /tmp/overlay/systemd/arbor-gateway-tmpfiles.conf /usr/lib/tmpfiles.d/arbor-gateway.conf
install -m 0755 /tmp/overlay/image/arbor-kiosk /usr/local/bin/arbor-kiosk
install -m 0755 /tmp/overlay/image/arbor-remote-configure /usr/local/sbin/arbor-remote-configure
install -m 0755 /tmp/overlay/image/arborctl /usr/local/sbin/arborctl
install -d -m 0755 /etc/xdg/autostart
install -m 0644 /tmp/overlay/image/arbor-kiosk.desktop /etc/xdg/autostart/arbor-kiosk.desktop

if ! id arbor-admin >/dev/null 2>&1; then
    useradd --create-home --shell /bin/bash --groups sudo arbor-admin
fi
passwd --lock arbor-admin
install -d -o arbor-admin -g arbor-admin -m 0700 /home/arbor-admin/.ssh
install -o arbor-admin -g arbor-admin -m 0600 \
    /tmp/overlay/image/arbor-admin.pub /home/arbor-admin/.ssh/authorized_keys
install -d -m 0755 /etc/sudoers.d
printf 'arbor-admin ALL=(ALL:ALL) NOPASSWD: ALL\n' >/etc/sudoers.d/arbor-admin
chmod 0440 /etc/sudoers.d/arbor-admin
visudo --check --file=/etc/sudoers.d/arbor-admin

install -d -m 0755 /etc/ssh/sshd_config.d
install -m 0644 /tmp/overlay/image/90-arbor-remote.conf /etc/ssh/sshd_config.d/90-arbor-remote.conf
rm -f /etc/ssh/ssh_host_*

systemctl enable arbor-gateway.service arbor-ssh-hostkeys.service
systemctl enable ssh.service tailscaled.service
systemd-tmpfiles --create /usr/lib/tmpfiles.d/arbor-gateway.conf || true

echo "collaboratory-gateway" >/etc/hostname
if grep -q '^127\.0\.1\.1' /etc/hosts; then
    sed -i 's/^127\.0\.1\.1.*/127.0.1.1\tcollaboratory-gateway/' /etc/hosts
else
    printf '127.0.1.1\tcollaboratory-gateway\n' >>/etc/hosts
fi

apt-get clean
rm -rf /var/lib/apt/lists/*
