#!/usr/bin/env python3
"""Exercise provision.py's serial dialogue against a scripted fake reader."""
from __future__ import annotations

import importlib.util
from pathlib import Path
import unittest

spec = importlib.util.spec_from_file_location(
    "provision", Path(__file__).resolve().parents[1] / "provision.py")
provision = importlib.util.module_from_spec(spec)
spec.loader.exec_module(provision)


class FakeReader:
    """Answers like the firmware: boot banner, prompt on command, then result."""

    def __init__(self, boot: str, result: str) -> None:
        self.output = bytearray(boot.encode())
        self.result = result
        self.written: list[bytes] = []

    def read(self, _size: int) -> bytes:
        if not self.output:
            return b""
        value = bytes(self.output[:1])
        del self.output[:1]
        return value

    def write(self, data: bytes) -> None:
        self.written.append(bytes(data))
        if data == provision.COMMAND:
            self.output += b"READY_FOR_WIFI\r\n"
        elif len(self.written) >= 2 and self.written[-2] != provision.COMMAND:
            self.output += self.result.encode()

    def flush(self) -> None:
        pass


CONNECTED = "WIFI_CONNECTING\r\nWIFI_CONNECTED\r\nIP=192.0.2.9\r\nNFC_WEB_READY\r\n"
# An obsidian reader in USB_LIMITED stores the credentials without joining.
SAVED_FOR_LATER = "WIFI_CREDENTIALS_SAVED\r\nWIFI_SAVED_FOR_LATER reason=usb_limited\r\n"


class ProvisionTests(unittest.TestCase):
    def test_saved_board_is_asked_for_the_prompt(self):
        reader = FakeReader("ARBOR version=x\r\nPROVISION_AVAILABLE command=ARBOR WIFI\r\n", CONNECTED)
        self.assertEqual(provision.provision(reader, "Lab", bytearray(b"pw")), "192.0.2.9")
        self.assertEqual(reader.written, [provision.COMMAND, b"Lab\n", b"pw\n"])

    def test_first_boot_prompt(self):
        # A board with nothing saved prompts on its own after the banner. The
        # extra command only restarts that prompt, and an empty password works.
        reader = FakeReader("PROVISION_AVAILABLE command=ARBOR WIFI\r\n"
                            "WIFI_CREDENTIALS_NOT_FOUND\r\nREADY_FOR_WIFI\r\n", CONNECTED)
        self.assertEqual(provision.provision(reader, "Lab", bytearray(b"")), "192.0.2.9")
        self.assertEqual(reader.written, [provision.COMMAND, b"Lab\n", b"\n"])

    def test_prompt_without_banner_is_answered_directly(self):
        # Older boot output may show only the prompt.
        reader = FakeReader("READY_FOR_WIFI\r\n", CONNECTED)
        self.assertEqual(provision.provision(reader, "Lab", bytearray(b"pw")), "192.0.2.9")
        self.assertEqual(reader.written, [b"Lab\n", b"pw\n"])

    def test_connection_failure_is_reported(self):
        reader = FakeReader("PROVISION_AVAILABLE command=ARBOR WIFI\r\n",
                            "WIFI_CONNECTING\r\nWIFI_FAILED status=6; saved credentials retained; retrying\r\n")
        with self.assertRaisesRegex(RuntimeError, "WIFI_FAILED"):
            provision.provision(reader, "Lab", bytearray(b"wrong"))

    def test_old_network_retry_failing_before_the_new_attempt_is_ignored(self):
        # At the studio the saved RIT network keeps failing in the background; one can land just before WIFI_CONNECTING.
        reader = FakeReader("PROVISION_AVAILABLE command=ARBOR WIFI\r\n",
                            "WIFI_FAILED status=1; saved credentials retained; retrying\r\n" + CONNECTED)
        self.assertEqual(provision.provision(reader, "Lab", bytearray(b"pw")), "192.0.2.9")

    def test_hostname_is_set_after_wifi(self):
        reader = FakeReader("", "")
        reader.output += b'{"type":"hostname_configured","configured":true,"restarting":true}\r\n'
        provision.set_hostname(reader, "nfc-reader-2")
        self.assertEqual(reader.written[-1], b'{"type": "set_hostname", "hostname": "nfc-reader-2"}\n')
        refused = FakeReader("", "")
        refused.output += b'{"type":"hostname_configured","configured":false}\r\n'
        with self.assertRaisesRegex(RuntimeError, "refused"):
            provision.set_hostname(refused, "nfc-reader-2")

    def test_domain_is_sent_with_the_hostname(self):
        reader = FakeReader("", "")
        reader.output += b'{"type":"hostname_configured","configured":true,"restarting":true}\r\n'
        provision.set_hostname(reader, "nfc-reader", "studio.lan")
        self.assertEqual(reader.written[-1], b'{"type": "set_hostname", "hostname": "nfc-reader", "domain": "studio.lan"}\n')
        for domain in ["lan", "studio.lan", "device.rit.edu"]:
            provision.validate_domain(domain)
        for domain in ["", ".lan", "lan.", "Studio.lan", "a..b", "x" * 65, "a_b.lan"]:
            with self.assertRaises(ValueError):
                provision.validate_domain(domain)

    def test_link_key_is_read_from_an_owner_only_file_and_confirmed(self):
        import os, tempfile
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, "link.key")
            with open(path, "w") as handle:
                handle.write("AB" * 32 + "\n")
            os.chmod(path, 0o644)
            with self.assertRaisesRegex(ValueError, "chmod 600"):
                provision.read_link_key(path)
            os.chmod(path, 0o600)
            self.assertEqual(provision.read_link_key(path), "ab" * 32)
            with open(path, "w") as handle:
                handle.write("abc")
            with self.assertRaisesRegex(ValueError, "64 hex"):
                provision.read_link_key(path)
        reader = FakeReader("", "")
        reader.output += b'{"type":"controller_key_configured","configured":true}\r\n'
        provision.set_link_key(reader, "ab" * 32)
        self.assertEqual(reader.written[-1], ('{"type": "provision_controller_key", "key": "%s"}\n' % ("ab" * 32)).encode())
        refused = FakeReader("", "")
        refused.output += b'{"type":"controller_key_configured","configured":false}\r\n'
        with self.assertRaisesRegex(RuntimeError, "refused the link key"):
            provision.set_link_key(refused, "ab" * 32)

    def test_wifi_password_file_is_owner_only_and_keeps_the_password_exact(self):
        import os, tempfile
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, "wifi.txt")
            with open(path, "w") as handle:
                handle.write(" pass word \n")
            os.chmod(path, 0o644)
            with self.assertRaisesRegex(ValueError, "chmod 600"):
                provision.read_password_file(path)
            os.chmod(path, 0o600)
            self.assertEqual(provision.read_password_file(path), b" pass word ")

    def test_network_name_is_required(self):
        import subprocess, sys
        script = Path(__file__).resolve().parents[1] / "provision.py"
        result = subprocess.run([sys.executable, str(script), "--port", "/dev/null"], capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("--ssid is required", result.stderr)

    def test_joined_but_not_saved_is_a_failure(self):
        reader = FakeReader("READY_FOR_WIFI\r\n", "WIFI_CONNECTING\r\nWIFI_CONNECTED\r\nWIFI_CREDENTIALS_SAVE_FAILED\r\nIP=192.0.2.9\r\nNFC_WEB_READY\r\n")
        with self.assertRaisesRegex(RuntimeError, "couldn't save it"):
            provision.provision(reader, "Studio", bytearray(b"pw"))

    def test_usb_limited_obsidian_saves_the_network_for_later(self):
        reader = FakeReader("PROVISION_AVAILABLE command=ARBOR WIFI\r\n", SAVED_FOR_LATER)
        self.assertEqual(provision.provision(reader, "Studio", bytearray(b"pw")), provision.SAVED_FOR_LATER)
        self.assertEqual(reader.written, [provision.COMMAND, b"Studio\n", b"pw\n"])

    def test_wifi_off_lines_from_boot_are_not_the_result(self):
        # Printed at boot, before the credentials: they only say Wi-Fi is off.
        boot = "READY_FOR_WIFI\r\nWIFI_DEFERRED reason=usb_limited\r\nWIFI_SAVED_FOR_LATER reason=usb_limited\r\n"
        failed = FakeReader(boot, "WIFI_CREDENTIALS_SAVE_FAILED\r\n")
        with self.assertRaisesRegex(RuntimeError, "couldn't save the network"):
            provision.provision(failed, "Studio", bytearray(b"pw"))
        joined = FakeReader(boot, CONNECTED)
        self.assertEqual(provision.provision(joined, "Studio", bytearray(b"pw")), "192.0.2.9")
        later = FakeReader(boot, SAVED_FOR_LATER)
        self.assertEqual(provision.provision(later, "Studio", bytearray(b"pw")), provision.SAVED_FOR_LATER)

    def test_saved_for_later_run_prints_the_result_then_sets_key_and_hostname(self):
        import contextlib, io, os, sys, tempfile, types

        class Port(FakeReader):
            def __init__(self, *_args, **_kwargs):
                super().__init__("PROVISION_AVAILABLE command=ARBOR WIFI\r\n", SAVED_FOR_LATER)

            def write(self, data):
                super().write(data)
                if b"provision_controller_key" in data:
                    self.output += b'{"type":"controller_key_configured","configured":true}\r\n'
                elif b"set_hostname" in data:
                    self.output += b'{"type":"hostname_configured","configured":true,"restarting":true}\r\n'

            def __enter__(self):
                return self

            def __exit__(self, *_):
                return False

        with tempfile.TemporaryDirectory() as folder:
            key, password = os.path.join(folder, "link.key"), os.path.join(folder, "wifi.txt")
            for path, text in [(key, "ab" * 32), (password, "pw")]:
                with open(path, "w") as handle:
                    handle.write(text + "\n")
                os.chmod(path, 0o600)
            argv = ["provision.py", "--port", "PORT", "--ssid", "Studio", "--password-file", password,
                    "--link-key", key, "--hostname", "obsidian-reader"]
            output = io.StringIO()
            saved = sys.argv, sys.modules.get("serial")
            sys.argv, sys.modules["serial"] = argv, types.SimpleNamespace(Serial=Port)
            try:
                with contextlib.redirect_stdout(output):
                    self.assertEqual(provision.main(), 0)
            finally:
                sys.argv = saved[0]
                if saved[1] is None:
                    del sys.modules["serial"]
                else:
                    sys.modules["serial"] = saved[1]
        lines = output.getvalue().splitlines()
        self.assertIn("RESULT_WIFI=saved_for_later", lines)
        self.assertFalse(any(line.startswith("RESULT_IP=") for line in lines))
        self.assertLess(lines.index("RESULT_WIFI=saved_for_later"), lines.index("RESULT_LINK_KEY=saved"))
        self.assertEqual(lines[-1], "RESULT_HOSTNAME=obsidian-reader")
        self.assertNotIn("ab" * 32, output.getvalue())

    def test_a_board_that_does_not_restart_is_asked_for_the_prompt(self):
        # The mini's built-in USB may not restart when the port opens: no banner at all.
        reader = FakeReader("", CONNECTED)
        started = __import__("time").monotonic()
        self.assertEqual(provision.provision(reader, "Studio", bytearray(b"pw")), "192.0.2.9")
        self.assertEqual(reader.written[0], provision.COMMAND)
        self.assertLess(__import__("time").monotonic() - started, 10)

    def test_an_address_from_the_old_network_is_not_taken_as_the_result(self):
        reader = FakeReader("READY_FOR_WIFI\r\n", "WIFI_CONNECTING\r\nIP=192.0.2.50\r\nNFC_WEB_READY\r\n")
        reader.output = bytearray(b"IP=10.0.0.9\r\nREADY_FOR_WIFI\r\n")
        self.assertEqual(provision.provision(reader, "Studio", bytearray(b"pw")), "192.0.2.50")

    def test_hostname_rules_match_the_firmware(self):
        for name in ["nfc-reader", "a", "nfc-reader-mini2", "x" * 32]:
            provision.validate_hostname(name)
        for name in ["", "-a", "a-", "NFC", "a.b", "x" * 33, "nfc_reader"]:
            with self.assertRaises(ValueError):
                provision.validate_hostname(name)

    def test_unprovisionable_ssids_are_rejected(self):
        for ssid in ["", "x" * 33, "ARBOR WIFI", "{json", "a\nb"]:
            with self.assertRaises(ValueError):
                provision.validate_ssid(ssid)
        provision.validate_ssid("RIT Lab 2.4")


if __name__ == "__main__":
    unittest.main(verbosity=2)
