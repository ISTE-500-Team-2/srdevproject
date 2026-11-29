#!/usr/bin/env python3
"""Tests for gateway_trust.py: certificates, refusals and the header round trip.

Run: python3 tools/test_gateway_trust.py   (needs openssl; g++ or clang++ for one test)
Never touches the real direct_trust.h: every write goes to a temporary header.
"""
from __future__ import annotations

from contextlib import redirect_stderr, redirect_stdout
from datetime import datetime, timedelta, timezone
import hashlib
import importlib.util
import io
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import unittest

TOOLS = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("gateway_trust", TOOLS / "gateway_trust.py")
gateway_trust = importlib.util.module_from_spec(spec)
sys.modules["gateway_trust"] = gateway_trust  # dataclasses look the module up
spec.loader.exec_module(gateway_trust)

REAL_HEADER = gateway_trust.HEADER
REAL_HEADER_HASH = hashlib.sha256(REAL_HEADER.read_bytes()).hexdigest()


def run(*argv: str) -> tuple[int, str, str]:
    out, err = io.StringIO(), io.StringIO()
    with redirect_stdout(out), redirect_stderr(err):
        code = gateway_trust.main(list(argv))
    return code, out.getvalue(), err.getvalue()


def openssl(*args: str, data: str | None = None) -> str:
    return subprocess.run(["openssl", *args], input=data, capture_output=True, text=True, check=True).stdout


def extensions(text: str) -> list[tuple[str, str]]:
    block = text.split("X509v3 extensions:")[1].split("Signature Algorithm")[0]
    return re.findall(r"^ {12}(\S[^\n]*?):( critical)?\s*$", block, re.M)


def released_pem() -> str:
    return gateway_trust.parse_header(REAL_HEADER.read_text())[1][0]


def dated_cert(directory: Path, name: str, start: str, end: str) -> Path:
    """A self-signed certificate with chosen dates (openssl req cannot backdate)."""
    directory.mkdir(parents=True)
    (directory / "index.txt").write_text("")
    (directory / "serial").write_text("01\n")
    (directory / "ca.cnf").write_text(
        f"[ca]\ndefault_ca = d\n[d]\ndatabase = {directory}/index.txt\nnew_certs_dir = {directory}\n"
        f"serial = {directory}/serial\ndefault_md = sha256\npolicy = p\nx509_extensions = v3\n"
        "unique_subject = no\n[p]\ncommonName = supplied\n"
        f"[req]\ndistinguished_name = dn\nprompt = no\n[dn]\nCN = {name}\n"
        f"[v3]\nsubjectKeyIdentifier = hash\nsubjectAltName = DNS:{name}\n"
        "basicConstraints = critical, CA:TRUE\n")
    key, csr, cert = directory / "k.pem", directory / "r.csr", directory / "c.pem"
    openssl("genpkey", "-algorithm", "EC", "-pkeyopt", "ec_paramgen_curve:P-256", "-out", str(key))
    openssl("req", "-new", "-key", str(key), "-config", str(directory / "ca.cnf"), "-out", str(csr))
    openssl("ca", "-batch", "-selfsign", "-notext", "-config", str(directory / "ca.cnf"), "-keyfile", str(key),
            "-in", str(csr), "-startdate", start, "-enddate", end, "-out", str(cert))
    return cert


class GatewayTrustTests(unittest.TestCase):
    def setUp(self) -> None:
        self.directory = Path(tempfile.mkdtemp(prefix="gateway-trust-test-"))
        self.addCleanup(shutil.rmtree, self.directory)
        self.header = self.directory / "direct_trust.h"

    def make_cert(self, name: str = "arbor-gateway.studio.lan", ips: tuple[str, ...] = ("192.168.50.10",),
                  folder: str = "pi", days: str | None = None) -> tuple[Path, str]:
        argv = ["new-cert", "--name", name, "--out-dir", str(self.directory / folder)]
        for ip in ips:
            argv += ["--ip", ip]
        if days:
            argv += ["--days", days]
        code, out, err = run(*argv)
        self.assertEqual(code, 0, err)
        return self.directory / folder, out + err

    def test_new_cert_matches_the_pinned_certificate_shape(self) -> None:
        folder, output = self.make_cert()
        key, cert = folder / "server.key", folder / "server.crt"
        self.assertEqual(stat.S_IMODE(key.stat().st_mode), 0o600)
        self.assertEqual(stat.S_IMODE(cert.stat().st_mode), 0o644)
        self.assertEqual(stat.S_IMODE(folder.stat().st_mode), 0o700)
        text = openssl("x509", "-noout", "-text", "-in", str(cert))
        self.assertIn("Subject: CN = arbor-gateway.studio.lan", text)
        self.assertIn("Issuer: CN = arbor-gateway.studio.lan", text)
        self.assertIn("DNS:arbor-gateway.studio.lan, IP Address:192.168.50.10", text)
        self.assertIn("ASN1 OID: prime256v1", text)
        self.assertIn("Signature Algorithm: ecdsa-with-SHA256", text)
        released = openssl("x509", "-noout", "-text", data=released_pem())
        self.assertEqual(extensions(text), extensions(released))
        self.assertEqual(extensions(text), [("X509v3 Subject Key Identifier", ""),
                                            ("X509v3 Authority Key Identifier", ""),
                                            ("X509v3 Subject Alternative Name", ""),
                                            ("X509v3 Basic Constraints", " critical")])
        self.assertIn("CA:TRUE", text)
        info = gateway_trust.describe(cert.read_text())
        self.assertEqual(info.not_after - info.not_before, timedelta(days=3650))
        self.assertIn("Lifetime: 3650 days", output)
        # The key matches the certificate, is never printed and never encrypted.
        self.assertEqual(openssl("pkey", "-in", str(key), "-pubout"),
                         openssl("x509", "-noout", "-pubkey", "-in", str(cert)))
        self.assertNotIn("PRIVATE KEY", output)
        for line in key.read_text().splitlines()[1:-1]:
            self.assertNotIn(line, output)
        self.assertNotIn("ENCRYPTED", key.read_text())

    def test_new_cert_without_ip_and_with_days(self) -> None:
        folder, _ = self.make_cert(name="Gateway.Example.Test", ips=(), days="30")
        info = gateway_trust.describe((folder / "server.crt").read_text())
        self.assertEqual(info.dns, ["gateway.example.test"])
        self.assertEqual(info.ips, [])
        self.assertEqual(info.not_after - info.not_before, timedelta(days=30))

    def test_new_cert_refuses_to_overwrite(self) -> None:
        for existing in ("server.key", "server.crt"):
            with self.subTest(existing=existing):
                folder = self.directory / f"has-{existing}"
                folder.mkdir()
                (folder / existing).write_text("keep me\n")
                code, _, err = run("new-cert", "--name", "gw.example.test", "--out-dir", str(folder))
                self.assertEqual(code, 1)
                self.assertIn("Refusing to overwrite", err)
                self.assertEqual((folder / existing).read_text(), "keep me\n")
                self.assertEqual(sorted(p.name for p in folder.iterdir()), [existing])
        folder, _ = self.make_cert(folder="twice")
        before = (folder / "server.key").read_bytes()
        code, _, err = run("new-cert", "--name", "gw.example.test", "--out-dir", str(folder))
        self.assertEqual(code, 1)
        self.assertEqual((folder / "server.key").read_bytes(), before)

    def test_new_cert_refuses_bad_names(self) -> None:
        for argv in (["--name", "192.168.1.5"], ["--name", "bad_name.lan"], ["--name=-x.lan"],
                     ["--name", "ok.lan", "--ip", "fe80::1"], ["--name", "ok.lan", "--ip", "nope"],
                     ["--name", "ok.lan", "--days", "0"]):
            with self.subTest(argv=argv):
                folder = self.directory / "bad"
                code, _, err = run("new-cert", *argv, "--out-dir", str(folder))
                self.assertEqual(code, 1)
                self.assertTrue(err.startswith("Error:"), err)
                self.assertFalse(folder.exists())

    def test_header_round_trip(self) -> None:
        folder, _ = self.make_cert()
        cert = folder / "server.crt"
        url = "https://arbor-gateway.studio.lan:18443/v1/poll"
        shutil.copyfile(Path(__file__).resolve().parents[1] / "direct_trust.h", self.header)
        released = self.header.read_text()
        code, out, err = run("write-header", "--cert", str(cert), "--url", url, "--header", str(self.header))
        self.assertEqual(code, 0, err)
        # The header that was there first is kept for undoing without git.
        self.assertEqual(self.header.with_name(self.header.name + ".released").read_text(), released)
        self.assertIn(".released", out)
        self.assertIn("arbor-gateway.studio.lan, 192.168.50.10", out)
        text = self.header.read_text()
        self.assertNotIn("PRIVATE KEY", text)
        parsed_url, pems = gateway_trust.parse_header(text)
        self.assertEqual(parsed_url, url)
        self.assertEqual(pems, [openssl("x509", "-in", str(cert))])
        code, shown, err = run("show", "--header", str(self.header))
        self.assertEqual(code, 0, err)
        info = gateway_trust.describe(cert.read_text())
        self.assertIn(f"URL:     {url}", shown)
        self.assertIn("CN=arbor-gateway.studio.lan", shown)
        self.assertIn("Names:   arbor-gateway.studio.lan, 192.168.50.10", shown)
        self.assertIn(f"to {info.not_after:%Y-%m-%d}", shown)
        self.assertNotIn("Warning", shown)
        # The IP in the certificate is also accepted as the URL's host.
        code, _, err = run("write-header", "--cert", str(cert), "--url", "https://192.168.50.10:18443/v1/poll",
                           "--header", str(self.header))
        self.assertEqual(code, 0, err)

    def test_header_compiles_to_the_same_strings(self) -> None:
        compiler = shutil.which(os.environ.get("CXX", "")) or shutil.which("g++") or shutil.which("clang++")
        if not compiler:
            self.skipTest("no C++ compiler")
        folder, _ = self.make_cert()
        url = "https://arbor-gateway.studio.lan:18443/v1/poll"
        self.assertEqual(run("write-header", "--cert", str(folder / "server.crt"), "--url", url,
                             "--header", str(self.header))[0], 0)
        source = self.directory / "main.cpp"
        source.write_text('#include <cstdio>\n#include "direct_trust.h"\n'
                          'int main() { std::fputs(kDirectGatewayUrl, stdout); std::fputs("\\n--\\n", stdout);'
                          ' std::fputs(kDirectGatewayCa, stdout); }\n')
        subprocess.run([compiler, "-std=c++17", "-Wall", "-Werror", "-I", str(self.directory), str(source),
                        "-o", str(self.directory / "main")], check=True)
        output = subprocess.run([str(self.directory / "main")], capture_output=True, text=True, check=True).stdout
        self.assertEqual(output, url + "\n--\n" + openssl("x509", "-in", str(folder / "server.crt")))

    def test_released_certificate_regenerates_the_same_trust(self) -> None:
        url, pems = gateway_trust.parse_header(REAL_HEADER.read_text())
        cert = self.directory / "released.crt"
        cert.write_text(pems[0])
        code, _, err = run("write-header", "--cert", str(cert), "--url", url, "--header", str(self.header))
        self.assertEqual(code, 0, err)
        self.assertEqual(gateway_trust.parse_header(self.header.read_text()), (url, pems))

    def test_show_reports_the_released_deadline(self) -> None:
        code, out, err = run("show")
        self.assertEqual(code, 0, err)
        self.assertIn("URL:     https://arbor.device.rit.edu:18443/v1/poll", out)
        self.assertIn("Names:   arbor.device.rit.edu, 129.21.29.18", out)
        self.assertIn("2026-10-16 to 2027-10-16", out)

    def test_url_host_not_in_certificate_is_refused(self) -> None:
        folder, _ = self.make_cert()
        self.header.write_text("untouched\n")
        for url in ("https://arbor.device.rit.edu:18443/v1/poll", "https://192.168.50.11:18443/v1/poll",
                    "https://studio.lan:18443/v1/poll"):
            with self.subTest(url=url):
                code, _, err = run("write-header", "--cert", str(folder / "server.crt"), "--url", url,
                                   "--header", str(self.header))
                self.assertEqual(code, 1)
                self.assertIn("does not cover", err)
                self.assertEqual(self.header.read_text(), "untouched\n")

    def test_bad_urls_are_refused(self) -> None:
        folder, _ = self.make_cert()
        for url in ("http://arbor-gateway.studio.lan:18443/v1/poll", "https://arbor-gateway.studio.lan:18443/",
                    "https://arbor-gateway.studio.lan:18443/v1/poll?x=1", 'https://arbor-gateway.studio.lan"/v1/poll',
                    "https://user@arbor-gateway.studio.lan:18443/v1/poll", "https://arbor-gateway.studio.lan:99999/v1/poll"):
            with self.subTest(url=url):
                code, _, err = run("write-header", "--cert", str(folder / "server.crt"), "--url", url,
                                   "--header", str(self.header))
                self.assertEqual(code, 1)
                self.assertTrue(err.startswith("Error:"), err)
                self.assertFalse(self.header.exists())

    def test_expired_certificate_is_refused(self) -> None:
        cert = dated_cert(self.directory / "old", "old.example.test", "20200101000000Z", "20210101000000Z")
        code, _, err = run("write-header", "--cert", str(cert), "--url", "https://old.example.test:18443/v1/poll",
                           "--header", str(self.header))
        self.assertEqual(code, 1)
        self.assertIn("expired on 2021-01-01", err)
        self.assertFalse(self.header.exists())
        # A header holding it shows the expiry.
        self.header.write_text(gateway_trust.render_header("https://old.example.test:18443/v1/poll",
                                                           [cert.read_text()], []))
        code, out, _ = run("show", "--header", str(self.header))
        self.assertEqual(code, 0)
        self.assertIn("EXPIRED", out)

    def test_not_yet_valid_certificate_warns(self) -> None:
        cert = dated_cert(self.directory / "future", "future.example.test", "20900101000000Z", "20990101000000Z")
        code, out, err = run("write-header", "--cert", str(cert), "--url",
                             "https://future.example.test:18443/v1/poll", "--header", str(self.header))
        self.assertEqual(code, 0, err)
        self.assertIn("is not valid until 2090-01-01", out)

    def test_private_key_and_bundles_are_refused(self) -> None:
        folder, _ = self.make_cert()
        url = "https://arbor-gateway.studio.lan:18443/v1/poll"
        combined = self.directory / "combined.pem"
        combined.write_text((folder / "server.crt").read_text() + (folder / "server.key").read_text())
        bundle = self.directory / "bundle.pem"
        bundle.write_text((folder / "server.crt").read_text() + released_pem())
        for path, message in ((folder / "server.key", "private key"), (combined, "private key"),
                              (bundle, "exactly one")):
            with self.subTest(path=path.name):
                code, _, err = run("write-header", "--cert", str(path), "--url", url, "--header", str(self.header))
                self.assertEqual(code, 1)
                self.assertIn(message, err)
                self.assertFalse(self.header.exists())

    def test_also_trust_keeps_both_certificates(self) -> None:
        old, _ = self.make_cert(folder="old")
        new, _ = self.make_cert(folder="new", ips=())
        url = "https://arbor-gateway.studio.lan:18443/v1/poll"
        code, _, err = run("write-header", "--cert", str(new / "server.crt"), "--also-trust", str(old / "server.crt"),
                           "--url", url, "--header", str(self.header))
        self.assertEqual(code, 0, err)
        self.assertEqual(gateway_trust.parse_header(self.header.read_text())[1],
                         [openssl("x509", "-in", str(new / "server.crt")), openssl("x509", "-in", str(old / "server.crt"))])
        code, shown, _ = run("show", "--header", str(self.header))
        self.assertIn("Certificate 2 of 2", shown)
        # A second certificate that does not cover the URL's host would be dead weight: refused.
        code, _, err = run("write-header", "--cert", str(new / "server.crt"), "--also-trust", str(self.released()),
                           "--url", url, "--header", str(self.header))
        self.assertEqual(code, 1)
        self.assertIn("does not cover", err)

    def released(self) -> Path:
        path = self.directory / "released.crt"
        path.write_text(released_pem())
        return path

    def test_expiry_check_uses_the_clock(self) -> None:
        info = gateway_trust.describe(released_pem())
        later = datetime(2027, 10, 17, tzinfo=timezone.utc)
        with self.assertRaisesRegex(gateway_trust.TrustError, "expired on 2027-10-16"):
            gateway_trust.check_cert(info, "arbor.device.rit.edu", "released", later)
        warnings = gateway_trust.check_cert(info, "129.21.29.18", "released", datetime(2027, 1, 1, tzinfo=timezone.utc))
        self.assertEqual(warnings, ["released expires within a year (2027-10-16)."])


def tearDownModule() -> None:
    assert hashlib.sha256(REAL_HEADER.read_bytes()).hexdigest() == REAL_HEADER_HASH, "direct_trust.h changed"


if __name__ == "__main__":
    unittest.main()
