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

    def test_hostname_is_set_after_wifi(self):
        reader = FakeReader("", "")
        reader.output += b'{"type":"hostname_configured","configured":true,"restarting":true}\r\n'
        provision.set_hostname(reader, "nfc-reader-2")
        self.assertEqual(reader.written[-1], b'{"type": "set_hostname", "hostname": "nfc-reader-2"}\n')
        refused = FakeReader("", "")
        refused.output += b'{"type":"hostname_configured","configured":false}\r\n'
        with self.assertRaisesRegex(RuntimeError, "refused"):
            provision.set_hostname(refused, "nfc-reader-2")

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
