#!/usr/bin/env python3
"""Provision the reader's Wi-Fi credentials over its USB serial link.

Opening the port resets the board (the same DTR/RTS auto-reset esptool uses).
The firmware then boots without waiting for Wi-Fi; this helper asks for the
Wi-Fi prompt with the explicit ``ARBOR WIFI`` command, sends the SSID and
password, and waits for the connection result. A board with no saved
credentials prompts on its own at boot, which this helper also accepts.

An obsidian reader on a default-current USB port (USB_LIMITED, for example a
laptop with SW3 in SVC) keeps Wi-Fi off. It saves the credentials without
joining and answers ``WIFI_SAVED_FOR_LATER``; this helper then prints
``RESULT_WIFI=saved_for_later`` instead of ``RESULT_IP=...`` and goes on with
the link key and hostname. The reader joins the network once it runs on a
1.5 A source.

``--hostname`` sets the reader's DHCP hostname and mDNS name, and the name its
admin page answers to as <hostname>.device.rit.edu. On the RIT network the DNS
record itself comes from the device registration (by MAC), so use the
registered name. The reader restarts to apply it. ``--domain`` changes that
suffix (for example ``lan`` off RIT's network); the admin page always answers to
the reader's IP address too.

The reader joins a 2.4 GHz Wi-Fi network secured with a password (WPA/WPA2-Personal,
or an open network). It can't use 5 GHz, a sign-in page (as on many guest networks)
or an enterprise login. The person types the password at the prompt, or, when an
agent runs this, saves it in an owner-only file passed with ``--password-file``.

``--link-key FILE`` loads the 32-byte key the Pi's controller shares with the
reader (64 hex characters in an owner-only file), replacing any saved key. The
key is never printed.
"""

from __future__ import annotations

import argparse
import getpass
import json
import os
import re
import stat
import sys
import time

COMMAND = b"ARBOR WIFI\n"
BOOT_MARKERS = ("PROVISION_AVAILABLE", "READY_FOR_WIFI")
INPUT_FAILURES = ("WIFI_INPUT_INVALID", "WIFI_INPUT_TIMEOUT")
# The reader couldn't store the network (after joining it, or without joining in USB_LIMITED).
NOT_SAVED = ("WIFI_CREDENTIALS_SAVE_FAILED", "WIFI_STORAGE_OPEN_FAILED", "WIFI_STORAGE_INPUT_INVALID")
# provision() returns this instead of an address when the reader stored the credentials without joining.
SAVED_FOR_LATER = "saved_for_later"


def read_line(connection, deadline: float) -> str | None:
    data = bytearray()
    while time.monotonic() < deadline:
        value = connection.read(1)
        if not value:
            continue
        if value == b"\n":
            return data.decode("utf-8", errors="replace").rstrip("\r")
        data.extend(value)
    return None


def wait_for(connection, deadline: float, accept) -> str:
    while True:
        line = read_line(connection, deadline)
        if line is None:
            raise RuntimeError("Timed out waiting for the reader")
        print(line, flush=True)
        if accept(line):
            return line


def validate_ssid(ssid: str) -> None:
    encoded = ssid.encode("utf-8")
    if not encoded or len(encoded) > 32:
        raise ValueError("The SSID must be 1-32 bytes")
    if "\n" in ssid or "\r" in ssid:
        raise ValueError("The SSID cannot contain a line break")
    # The firmware reads these as a command or as controller JSON.
    if ssid == COMMAND.decode().strip() or ssid.startswith("{"):
        raise ValueError("This SSID cannot be provisioned over serial")


def validate_hostname(hostname: str) -> None:
    # The firmware's rule (link_protocol.h): one lower-case DNS label.
    if not re.fullmatch(r"[a-z0-9](?:[a-z0-9-]{0,30}[a-z0-9])?", hostname):
        raise ValueError("The hostname must be 1-32 of a-z, 0-9 and '-', not starting or ending with '-'")


def validate_domain(domain: str) -> None:
    # The firmware's rule (link_protocol.h validDomain): dot-separated hostname labels, at most 64.
    if len(domain) > 64 or not all(re.fullmatch(r"[a-z0-9](?:[a-z0-9-]{0,30}[a-z0-9])?", label) for label in domain.split(".")):
        raise ValueError("The domain must be dot-separated labels of a-z, 0-9 and '-', at most 64 characters")


def read_link_key(path: str) -> str:
    info = os.stat(path)
    if info.st_mode & (stat.S_IRWXG | stat.S_IRWXO):
        raise ValueError(f"{path} must be readable only by you (chmod 600)")
    with open(path, encoding="ascii") as handle:
        key = handle.read().strip()
    if not re.fullmatch(r"[0-9a-fA-F]{64}", key):
        raise ValueError(f"{path} must hold the link key: 64 hex characters on one line")
    return key.lower()


def read_password_file(path: str) -> bytes:
    info = os.stat(path)
    if info.st_mode & (stat.S_IRWXG | stat.S_IRWXO):
        raise ValueError(f"{path} must be readable only by you (chmod 600)")
    with open(path, "rb") as handle:
        data = handle.read()
    return data[:-1] if data.endswith(b"\n") else data


def set_link_key(connection, key: str) -> None:
    connection.write(json.dumps({"type": "provision_controller_key", "key": key}).encode() + b"\n")
    connection.flush()
    line = wait_for(connection, time.monotonic() + 5, lambda text: '"controller_key_configured"' in text)
    if json.loads(line).get("configured") is not True:
        raise RuntimeError("The reader refused the link key")


def wait_for_boot(connection, quiet_after: float = 3.0) -> str | None:
    """Wait for the boot banner if opening the port restarted the board.

    Opening the port restarts most boards (the DTR/RTS auto-reset), but the mini's built-in USB
    may not. The firmware accepts commands at any time, so after a few quiet seconds go ahead.
    """
    start = time.monotonic()
    while time.monotonic() - start < quiet_after:
        line = read_line(connection, min(time.monotonic() + 0.5, start + quiet_after))
        if line is None:
            continue
        print(line, flush=True)
        if line.startswith(BOOT_MARKERS):
            return line
        quiet_after = max(quiet_after, time.monotonic() - start + 3.0)  # still booting: keep listening
        if time.monotonic() - start > 25:
            break
    return None


def set_hostname(connection, hostname: str, domain: str | None = None) -> None:
    request = {"type": "set_hostname", "hostname": hostname}
    if domain:
        request["domain"] = domain
    connection.write(json.dumps(request).encode() + b"\n")
    connection.flush()
    line = wait_for(connection, time.monotonic() + 5, lambda text: '"hostname_configured"' in text)
    if json.loads(line).get("configured") is not True:
        raise RuntimeError(f"The reader refused hostname {hostname!r}")


def provision(connection, ssid: str, password: bytearray) -> str:
    marker = wait_for_boot(connection)
    if marker != "READY_FOR_WIFI":
        connection.write(COMMAND)
        connection.flush()
        wait_for(connection, time.monotonic() + 5, lambda line: line == "READY_FOR_WIFI")

    connection.write(ssid.encode("utf-8") + b"\n")
    connection.write(bytes(password) + b"\n")
    connection.flush()

    deadline = time.monotonic() + 50
    ip_address = None
    connecting = False  # an address printed before this belongs to the old network
    # WIFI_SAVED_FOR_LATER counts only after WIFI_CREDENTIALS_SAVED, which the reader prints
    # only for credentials it was just given; one left over from boot (like WIFI_DEFERRED)
    # only says Wi-Fi is off.
    saved = False
    while True:
        line = wait_for(connection, deadline, lambda _line: True)
        if line.startswith("WIFI_CONNECTING"):
            connecting = True
        if line.startswith("WIFI_CREDENTIALS_SAVED"):
            saved = True
        if line.startswith("WIFI_SAVED_FOR_LATER") and saved:
            return SAVED_FOR_LATER
        # A WIFI_FAILED before WIFI_CONNECTING is a retry of the old saved network, not this one.
        if line.startswith(INPUT_FAILURES) or (connecting and line.startswith("WIFI_FAILED")):
            raise RuntimeError(f"{line}: check the network name and password, and that it's a 2.4 GHz network")
        if line.startswith(NOT_SAVED) and connecting:
            raise RuntimeError(f"{line}: the reader joined the network but couldn't save it, so it would forget it at the next restart. Run this again; if it repeats, reflash the reader")
        if line.startswith(NOT_SAVED):  # USB_LIMITED: nothing joined, and nothing saved for later.
            raise RuntimeError(f"{line}: the reader couldn't save the network. Run this again; if it repeats, reflash the reader")
        if line.startswith("IP=") and connecting:
            ip_address = line.removeprefix("IP=")
        elif line == "NFC_WEB_READY" and ip_address:
            return ip_address


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--port", default="/dev/cu.usbserial-0001")
    parser.add_argument("--ssid", help="the Wi-Fi network's exact name (2.4 GHz, WPA/WPA2-Personal); required unless --skip-wifi")
    parser.add_argument("--password-file", metavar="FILE", help="owner-only file holding the Wi-Fi password on one line (otherwise you're asked for it)")
    parser.add_argument("--hostname", help="hostname, e.g. minireaderarbor (the RIT-registered name); the reader restarts")
    parser.add_argument("--domain", help="DNS suffix the admin page answers to with the hostname (default device.rit.edu); needs --hostname")
    parser.add_argument("--link-key", metavar="FILE", help="owner-only file with the 64-hex link key shared with the Pi's controller")
    parser.add_argument("--skip-wifi", action="store_true", help="don't change Wi-Fi; only set the hostname and/or link key")
    args = parser.parse_args()
    if args.hostname:
        validate_hostname(args.hostname)
    if args.domain:
        if not args.hostname:
            parser.error("--domain needs --hostname")
        validate_domain(args.domain)
    key = read_link_key(args.link_key) if args.link_key else None
    if args.skip_wifi and not (args.hostname or key):
        parser.error("--skip-wifi needs --hostname or --link-key")
    if not args.skip_wifi:
        if args.ssid is None:
            parser.error("--ssid is required: the exact name of the Wi-Fi network the reader should join (2.4 GHz, WPA/WPA2-Personal)")
        validate_ssid(args.ssid)

    import serial  # pyserial; imported here so --help works without it.

    def finish(connection) -> None:
        # The key first: a new hostname restarts the reader.
        if key:
            set_link_key(connection, key)
            print("RESULT_LINK_KEY=saved", flush=True)
        if args.hostname:
            set_hostname(connection, args.hostname, args.domain)
            print(f"RESULT_HOSTNAME={args.hostname}" + (f".{args.domain}" if args.domain else ""), flush=True)

    if args.skip_wifi:
        with serial.Serial(args.port, 115200, timeout=0.2, write_timeout=2) as connection:
            connection.dtr = False
            connection.rts = False
            wait_for_boot(connection)
            finish(connection)
            return 0

    password = bytearray(read_password_file(args.password_file) if args.password_file
                         else getpass.getpass(f"Password for Wi-Fi network {args.ssid!r}: ").encode("utf-8"))
    try:
        if len(password) > 64 or b"\n" in password or b"\r" in password:
            raise ValueError("The password must be at most 64 bytes on one line")
        with serial.Serial(args.port, 115200, timeout=0.2, write_timeout=2) as connection:
            # Release both lines: a clean reset into normal (not flash) boot.
            connection.dtr = False
            connection.rts = False
            result = provision(connection, args.ssid, password)
            print("RESULT_WIFI=saved_for_later" if result == SAVED_FOR_LATER else f"RESULT_IP={result}", flush=True)
            finish(connection)
            return 0
    finally:
        for index in range(len(password)):
            password[index] = 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as error:
        print(f"ERROR: {error}", file=sys.stderr)
        raise SystemExit(1)
