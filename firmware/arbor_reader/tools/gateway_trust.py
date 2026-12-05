#!/usr/bin/env python3
"""Give the mini reader's gateway a new name or TLS certificate.

The mini (ESP32-C3) polls the Orange Pi's TLS gateway at the URL in
direct_trust.h and trusts only the certificate pinned there. To move the
gateway to another name or certificate:

  On the Pi (the private key never leaves it):
    python3 gateway_trust.py new-cert --name HOST [--ip IPv4 ...] --out-dir DIR [--days N]

  On the build machine, with the Pi's certificate (public) copied over:
    python3 tools/gateway_trust.py write-header --cert server.crt --url https://HOST:18443/v1/poll
    python3 tools/build.py --out DIR mini

  Anyone, to see what the firmware currently trusts:
    python3 tools/gateway_trust.py show

Needs only python3 and the openssl command. See README.md, "Changing the
gateway's name or certificate".
"""
from __future__ import annotations

import argparse
from dataclasses import dataclass
from datetime import datetime, timedelta, timezone
import ipaddress
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
from urllib.parse import urlsplit

ROOT = Path(__file__).resolve().parents[1]
HEADER = ROOT / "direct_trust.h"
DEFAULT_DAYS = 3650  # 10 years: a studio device should not need a yearly reflash.
MAX_DAYS = 9125      # 25 years.
POLL_PATH = "/v1/poll"
KEY_NAME = "server.key"
CERT_NAME = "server.crt"
PEM_RE = re.compile(r"-----BEGIN CERTIFICATE-----\s+[A-Za-z0-9+/=\s]+?-----END CERTIFICATE-----")
URL_RE = re.compile(r'^constexpr char kDirectGatewayUrl\[\] = "([^"\\]*)";$', re.M)
CA_RE = re.compile(r'^constexpr char kDirectGatewayCa\[\] = R"CERT\((.*?)\)CERT";$', re.M | re.S)
LABEL_RE = re.compile(r"^(?!-)[a-z0-9-]{1,63}(?<!-)$")


class TrustError(Exception):
    """A refusal with a message for the operator."""


@dataclass
class CertInfo:
    pem: str
    subject: str
    issuer: str
    dns: list[str]
    ips: list[str]
    not_before: datetime
    not_after: datetime
    is_ca: bool
    text: str

    @property
    def names(self) -> list[str]:
        return self.dns + self.ips


def openssl(*args: str, data: str | None = None) -> str:
    try:
        result = subprocess.run(["openssl", *args], input=data, capture_output=True, text=True,
                                env={**os.environ, "LC_ALL": "C"}, check=False)
    except FileNotFoundError:
        raise TrustError("The openssl command is not installed.") from None
    if result.returncode != 0:
        raise TrustError(f"openssl {args[0]} failed: {result.stderr.strip() or 'no output'}")
    return result.stdout


def parse_date(value: str) -> datetime:
    # openssl prints e.g. "Oct 16 22:15:42 2027 GMT" (day padded with a space).
    return datetime.strptime(" ".join(value.split()), "%b %d %H:%M:%S %Y %Z").replace(tzinfo=timezone.utc)


def describe(pem: str) -> CertInfo:
    """Read one PEM certificate with openssl."""
    canonical = openssl("x509", "-outform", "PEM", data=pem)
    fields = {}
    for line in openssl("x509", "-noout", "-subject", "-issuer", "-startdate", "-enddate",
                        "-nameopt", "RFC2253", data=canonical).splitlines():
        key, _, value = line.partition("=")
        fields[key.strip()] = value.strip()
    text = openssl("x509", "-noout", "-text", data=canonical)
    dns, ips = [], []
    san = re.search(r"X509v3 Subject Alternative Name:.*?\n\s*(.+)", text)
    if san:
        for entry in san.group(1).split(","):
            kind, _, value = entry.strip().partition(":")
            if kind == "DNS":
                dns.append(value.lower())
            elif kind == "IP Address":
                ips.append(value)
    return CertInfo(pem=canonical, subject=fields.get("subject", ""), issuer=fields.get("issuer", ""),
                    dns=dns, ips=ips, not_before=parse_date(fields["notBefore"]),
                    not_after=parse_date(fields["notAfter"]),
                    is_ca=bool(re.search(r"Basic Constraints:.*\n\s*CA:TRUE", text)), text=text)


def common_name(info: CertInfo) -> str:
    match = re.search(r"(?:^|,)CN=([^,]+)", info.subject)
    return match.group(1) if match else ""


def valid_dns_name(name: str) -> bool:
    if not name or len(name) > 253 or name.endswith("."):
        return False
    try:
        ipaddress.ip_address(name)
        return False
    except ValueError:
        pass
    return all(LABEL_RE.match(label) for label in name.split("."))


def host_matches(host: str, info: CertInfo) -> bool:
    """Same rule as the reader's TLS library: exact name or IP in the SANs."""
    try:
        return str(ipaddress.IPv4Address(host)) in info.ips
    except ValueError:
        pass
    host = host.lower()
    for name in info.dns:
        if name == host:
            return True
        if name.startswith("*.") and "." in host and host.split(".", 1)[1] == name[2:]:
            return True
    return False


def day(value: datetime) -> str:
    return value.strftime("%Y-%m-%d")


def summary(info: CertInfo, now: datetime) -> str:
    left = (info.not_after - now).days
    state = f"EXPIRED {-left} days ago" if info.not_after <= now else f"{left} days left"
    return (f"  Names:   {', '.join(info.names) or '(none)'}\n"
            f"  Valid:   {day(info.not_before)} to {day(info.not_after)} "
            f"({info.not_after.strftime('%H:%M:%S')} UTC), {state}")


# ---------------------------------------------------------------- new-cert

def new_cert(name: str, ips: list[str], out_dir: Path, days: int) -> tuple[Path, Path, CertInfo]:
    name = name.strip().lower()
    if not valid_dns_name(name):
        raise TrustError(f"--name must be a DNS name such as arbor-gateway.studio.lan (got {name!r}); "
                         "put IP addresses in --ip.")
    addresses = []
    for value in ips:
        try:
            address = str(ipaddress.IPv4Address(value))
        except ValueError:
            raise TrustError(f"--ip must be an IPv4 address (got {value!r}).") from None
        if address not in addresses:
            addresses.append(address)
    if not 1 <= days <= MAX_DAYS:
        raise TrustError(f"--days must be between 1 and {MAX_DAYS}.")
    if hasattr(os, "geteuid") and os.geteuid() == 0:
        raise TrustError("Run this as the user that runs arbor-reader-network (not root), "
                         "so that user owns and can read the private key.")
    key_path, cert_path = out_dir / KEY_NAME, out_dir / CERT_NAME
    existing = [str(path) for path in (key_path, cert_path) if path.exists() or path.is_symlink()]
    if existing:
        raise TrustError(f"Refusing to overwrite {', '.join(existing)}. Choose a new --out-dir; "
                         "the running gateway may be using these files.")
    out_dir.mkdir(parents=True, exist_ok=True, mode=0o700)
    created: list[Path] = []
    old_umask = os.umask(0o077)
    try:
        for path in (key_path, cert_path):
            os.close(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600))
            created.append(path)
        openssl("genpkey", "-algorithm", "EC", "-pkeyopt", "ec_paramgen_curve:P-256",
                "-pkeyopt", "ec_param_enc:named_curve", "-out", str(key_path))
        os.chmod(key_path, 0o600)
        san = ", ".join([f"DNS:{name}"] + [f"IP:{address}" for address in addresses])
        # Same extensions as the certificate the 1.9.1 firmware pins (see show).
        config = (
            "[req]\ndistinguished_name = dn\nprompt = no\nx509_extensions = v3\n"
            f"[dn]\nCN = {name}\n"
            "[v3]\nsubjectKeyIdentifier = hash\nauthorityKeyIdentifier = keyid:always\n"
            f"subjectAltName = {san}\nbasicConstraints = critical, CA:TRUE\n")
        with tempfile.TemporaryDirectory(prefix="gateway-trust-") as temporary:
            config_path = Path(temporary) / "req.cnf"
            config_path.write_text(config)
            openssl("req", "-new", "-x509", "-key", str(key_path), "-sha256", "-days", str(days),
                    "-config", str(config_path), "-out", str(cert_path))
        os.chmod(cert_path, 0o644)
        info = describe(cert_path.read_text())
        if openssl("pkey", "-in", str(key_path), "-pubout") != openssl("x509", "-noout", "-pubkey", data=info.pem):
            raise TrustError("The new certificate does not match the new key.")
        if info.dns != [name] or info.ips != addresses or not info.is_ca:
            raise TrustError("openssl made a certificate with unexpected names or extensions.")
        return key_path, cert_path, info
    except BaseException:
        for path in created:
            path.unlink(missing_ok=True)
        raise
    finally:
        os.umask(old_umask)


def command_new_cert(args: argparse.Namespace) -> None:
    key_path, cert_path, info = new_cert(args.name, args.ip, Path(args.out_dir), args.days)
    now = datetime.now(timezone.utc)
    print(f"Private key: {key_path} (owner-only; keep it on this Pi, and otherwise only in the gateway's private backup)")
    print(f"Certificate: {cert_path} (public)")
    print(summary(info, now))
    print(f"  Lifetime: {args.days} days")
    print("Next (README.md, \"Changing the gateway's name or certificate\"):")
    print(f"  1. Copy {cert_path.name} (only the certificate) to the build computer and run:")
    print(f"     python3 tools/gateway_trust.py write-header --cert {cert_path.name} "
          f"--url https://{info.dns[0]}:18443{POLL_PATH}")
    if info.ips:
        print(f"     (if that name doesn't lead to the Pi on your network, use --url https://{info.ips[0]}:18443{POLL_PATH} instead)")
    print("  2. Build and flash the mini.")
    print(f'  3. Then set "tls_cert": "{cert_path.resolve()}" and "tls_key": "{key_path.resolve()}"'
          " in the gateway's host config and restart arbor-reader-network.")


# ------------------------------------------------------------ write-header

def read_single_cert(path: Path) -> str:
    try:
        text = path.read_text()
    except (OSError, UnicodeDecodeError) as error:
        raise TrustError(f"Cannot read {path} as a PEM certificate: {error}") from None
    if "PRIVATE KEY" in text:
        raise TrustError(f"{path} contains a private key. Pass only the certificate; the key stays on the Pi.")
    pems = PEM_RE.findall(text)
    if len(pems) != 1:
        raise TrustError(f"{path} must hold exactly one PEM certificate (found {len(pems)}).")
    return pems[0]


def check_url(url: str) -> str:
    if any(c in url for c in '"\\\r\n\t ') or not url.isascii():
        raise TrustError("The URL has characters that cannot go into the firmware.")
    parts = urlsplit(url)
    if parts.scheme != "https" or parts.path != POLL_PATH or parts.query or parts.fragment \
            or parts.username or parts.password or not parts.hostname:
        raise TrustError(f"The URL must look like https://HOST:18443{POLL_PATH} (got {url!r}).")
    try:
        parts.port
    except ValueError:
        raise TrustError(f"The URL's port is not valid (got {url!r}).") from None
    host = parts.hostname
    try:
        ipaddress.IPv4Address(host)
    except ValueError:
        if not valid_dns_name(host):
            raise TrustError(f"The URL's host must be a DNS name or IPv4 address (got {host!r}).") from None
    return host


def check_cert(info: CertInfo, host: str, label: str, now: datetime) -> list[str]:
    """Refuse a certificate the reader could not use; return warnings."""
    if info.subject != info.issuer:
        raise TrustError(f"{label} is not self-signed (issuer {info.issuer}). The firmware pins the "
                         "exact certificate the Pi serves; make one with new-cert.")
    # Proves the self-signature, at a moment inside the validity period.
    at = str(int(info.not_before.timestamp()) + 1)
    with tempfile.TemporaryDirectory(prefix="gateway-trust-") as temporary:
        pem_path = Path(temporary) / "cert.pem"
        pem_path.write_text(info.pem)
        try:
            openssl("verify", "-attime", at, "-CAfile", str(pem_path), str(pem_path))
        except TrustError:
            raise TrustError(f"{label}'s self-signature does not verify.") from None
    if not host_matches(host, info):
        raise TrustError(f"{label} does not cover {host!r}; it covers {', '.join(info.names) or 'no names'}. "
                         "Use one of those in the URL, or make a certificate for this name.")
    if info.not_after <= now:
        raise TrustError(f"{label} expired on {day(info.not_after)}.")
    warnings = []
    if info.not_before > now:
        warnings.append(f"{label} is not valid until {info.not_before.isoformat()}; check the clocks.")
    if info.not_after - now < timedelta(days=365):
        warnings.append(f"{label} expires within a year ({day(info.not_after)}).")
    return warnings


def render_header(url: str, pems: list[str], infos: list[CertInfo]) -> str:
    lines = ["#pragma once",
             "// Public trust anchor only; the private TLS key stays on the gateway Pi.",
             "// Generated by tools/gateway_trust.py write-header; check it with",
             "// `python3 tools/gateway_trust.py show`."]
    for info in infos:
        lines.append(f"// Trusts {', '.join(info.names)} until {day(info.not_after)}.")
    lines.append(f'constexpr char kDirectGatewayUrl[] = "{url}";')
    body = "".join(pem if pem.endswith("\n") else pem + "\n" for pem in pems)
    lines.append(f'constexpr char kDirectGatewayCa[] = R"CERT({body})CERT";')
    return "\n".join(lines) + "\n"


def write_header(cert: Path, url: str, header: Path, also: list[Path], now: datetime | None = None) -> tuple[list[CertInfo], list[str]]:
    now = now or datetime.now(timezone.utc)
    host = check_url(url)
    infos, warnings = [], []
    for index, path in enumerate([cert, *also]):
        info = describe(read_single_cert(path))
        label = f"{path}" if index == 0 else f"{path} (--also-trust)"
        warnings += check_cert(info, host, label, now)
        if any(info.pem == other.pem for other in infos):
            raise TrustError(f"{path} is listed twice.")
        infos.append(info)
    text = render_header(url, [info.pem for info in infos], infos)
    parsed_url, parsed = parse_header(text)
    if parsed_url != url or parsed != [info.pem for info in infos]:
        raise TrustError("Internal error: the generated header does not read back.")
    # Keep the header that was there first, so it can be put back without git (the source
    # package has no repository history).
    original = header.with_name(header.name + ".released")
    if header.exists() and not original.exists():
        original.write_text(header.read_text())
    temporary = header.with_name(f".{header.name}.tmp")
    temporary.write_text(text)
    os.replace(temporary, header)
    return infos, warnings


def command_write_header(args: argparse.Namespace) -> None:
    header = Path(args.header)
    infos, warnings = write_header(Path(args.cert), args.url, header, [Path(p) for p in args.also_trust])
    now = datetime.now(timezone.utc)
    print(f"Wrote {header}")
    print(f"  URL:     {args.url}")
    for info in infos:
        print(summary(info, now))
    for warning in warnings:
        print(f"Warning: {warning}")
    print("Next: python3 tools/build.py --out <folder> mini, then flash the mini over USB.")
    print(f"The previous header is saved as {header.name}.released; to go back, copy it over {header.name}.")


# -------------------------------------------------------------------- show

def parse_header(text: str) -> tuple[str, list[str]]:
    url, ca = URL_RE.search(text), CA_RE.search(text)
    if not url or not ca:
        raise TrustError("No kDirectGatewayUrl / kDirectGatewayCa found in the header.")
    pems = PEM_RE.findall(ca.group(1))
    if not pems:
        raise TrustError("The header's kDirectGatewayCa has no certificate.")
    return url.group(1), [pem + "\n" for pem in pems]


def command_show(args: argparse.Namespace) -> None:
    header = Path(args.header)
    url, pems = parse_header(header.read_text())
    now = datetime.now(timezone.utc)
    try:
        host = urlsplit(url).hostname or ""
    except ValueError:
        host = ""
    print(f"Header:  {header}")
    print(f"URL:     {url}")
    for index, pem in enumerate(pems, 1):
        info = describe(pem)
        print(f"Certificate {index} of {len(pems)}: CN={common_name(info)}")
        print(summary(info, now))
        if not host_matches(host, info):
            print(f"  Warning: does not cover the URL's host {host!r}.")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    commands = parser.add_subparsers(dest="command", required=True)

    make = commands.add_parser("new-cert", help="make the gateway's key and certificate (run on the Pi)")
    make.add_argument("--name", required=True, help="DNS name the mini will use for the gateway")
    make.add_argument("--ip", action="append", default=[], help="IPv4 address to include too (repeatable)")
    make.add_argument("--out-dir", required=True, help=f"folder for {KEY_NAME} and {CERT_NAME}")
    make.add_argument("--days", type=int, default=DEFAULT_DAYS,
                      help=f"validity in days (default {DEFAULT_DAYS}, about 10 years)")
    make.set_defaults(run=command_new_cert)

    write = commands.add_parser("write-header", help="regenerate direct_trust.h from the certificate")
    write.add_argument("--cert", required=True, help="the gateway's certificate (PEM, no key)")
    write.add_argument("--url", required=True, help=f"https://HOST:18443{POLL_PATH}")
    write.add_argument("--also-trust", action="append", default=[], metavar="CERT",
                       help="also trust this certificate (repeatable); it must cover the same host")
    write.add_argument("--header", default=str(HEADER), help=argparse.SUPPRESS)
    write.set_defaults(run=command_write_header)

    show = commands.add_parser("show", help="print the URL and certificate in direct_trust.h")
    show.add_argument("--header", default=str(HEADER), help=argparse.SUPPRESS)
    show.set_defaults(run=command_show)

    args = parser.parse_args(argv)
    try:
        args.run(args)
    except TrustError as error:
        print(f"Error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
