import json
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from gateway.server import StatusCollector, _load_json, _status


class StatusServiceTests(unittest.TestCase):
    def test_load_json_rejects_invalid_and_non_object_values(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "state.json"
            path.write_text("not json", encoding="utf-8")
            self.assertEqual(_load_json(path), {})
            path.write_text("[]", encoding="utf-8")
            self.assertEqual(_load_json(path), {})

    @patch("gateway.server._serial_devices", return_value=[])
    @patch("gateway.server._wired_interfaces", return_value=[])
    @patch("gateway.server._temperature_c", return_value=42.5)
    @patch("gateway.server._uptime_seconds", return_value=125)
    def test_default_state_is_explicitly_unconfigured(self, *_mocks):
        with tempfile.TemporaryDirectory() as directory:
            result = StatusCollector(Path(directory) / "missing.json").collect()
        self.assertEqual(result["esp32"]["state"], "waiting")
        self.assertEqual(result["cloud"]["label"], "Not configured")
        self.assertEqual(result["access_mode"]["label"], "Fail closed")
        self.assertEqual(result["system"]["temperature_c"], 42.5)

    @patch("gateway.server._serial_devices", return_value=["/dev/ttyACM0"])
    @patch("gateway.server._wired_interfaces", return_value=["eth0"])
    @patch("gateway.server._ipv4_for", return_value="192.0.2.10")
    def test_external_status_overrides_hardware_defaults(self, *_mocks):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "state.json"
            path.write_text(json.dumps({
                "reader": _status("Ready", "PN532 responding", "ready"),
                "cloud": _status("Connected", "Authorization service reachable", "ready"),
                "activity": [{"title": "Reader ready", "detail": "SPI check passed", "state": "ready"}],
            }), encoding="utf-8")
            result = StatusCollector(path).collect()
        self.assertEqual(result["reader"]["state"], "ready")
        self.assertEqual(result["cloud"]["state"], "ready")
        self.assertEqual(result["esp32"]["state"], "ready")
        self.assertEqual(len(result["activity"]), 1)


if __name__ == "__main__":
    unittest.main()
