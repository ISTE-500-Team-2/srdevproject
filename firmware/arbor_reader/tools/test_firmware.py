#!/usr/bin/env python3
"""Host tests that compile real firmware code against deterministic stand-ins.

Sketch code is extracted verbatim from arbor_reader.ino rather than
reimplemented, and runs under AddressSanitizer and UBSan.
Run: python3 tools/test_firmware.py
"""
from __future__ import annotations

from pathlib import Path
import os
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
TOOLS = ROOT / "tools"
# ArduinoJson is header-only; use the copy arduino-cli installed.
def find_arduinojson() -> Path:
    if os.environ.get("ARDUINOJSON_SRC"):
        return Path(os.environ["ARDUINOJSON_SRC"])
    candidates = [Path.home() / "Documents/Arduino/libraries/ArduinoJson/src",
                  Path.home() / "Arduino/libraries/ArduinoJson/src"]
    for candidate in candidates:
        if (candidate / "ArduinoJson.h").exists():
            return candidate
    raise SystemExit("ArduinoJson 7 not found; set ARDUINOJSON_SRC to its src folder")


ARDUINOJSON = find_arduinojson()
SKETCH = (ROOT / "arbor_reader.ino").read_text()


def extract(start_marker: str, end_marker: str) -> str:
    start = SKETCH.index(start_marker)
    return SKETCH[start:SKETCH.index(end_marker, start)]


def compile_run(test: str, includes: dict[str, str] | None = None,
                defines: list[str] | None = None) -> None:
    with tempfile.TemporaryDirectory(prefix="arbor-reader-test-") as temporary:
        directory = Path(temporary)
        for name, text in (includes or {}).items():
            (directory / name).write_text(text)
        binary = directory / "test"
        compiler = os.environ.get("CXX", "clang++")
        # GCC's -Wextra adds -Wsign-compare, which clang leaves out; the
        # sketch's `step + 1 < kSteps` (int vs size_t) trips it.
        gcc_only = ["-Wno-sign-compare"] if "g++" in Path(compiler).name else []
        subprocess.run([compiler, "-std=c++17", "-Wall", "-Wextra", *gcc_only,
                        "-Werror", "-Wno-unused-function", "-fsanitize=address,undefined",
                        "-fno-omit-frame-pointer", "-I", str(directory),
                        "-I", str(TOOLS / "test_support"), "-I", str(ROOT),
                        "-I", str(ARDUINOJSON), *[f"-D{d}" for d in defines or []],
                        str(TOOLS / test), "-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True)


class FirmwareTests(unittest.TestCase):
    def test_access_leds(self):
        compile_run("test_status_leds.cpp")

    def test_controller_decisions(self):
        block = extract("bool applyControllerMessage(const JsonDocument &request) {",
                        "void handleControllerLine(")
        compile_run("test_decisions.cpp", {"decision_block.inc": block})

    def test_controller_link_and_ota(self):
        controller = extract("// Hostname and DNS domain (for the Host check)",
                             "void handleSerialLine(const char *line);")
        restart = extract("void serviceRestart() {", "void loop() {")
        for reset_pin in ("32", "-1"):  # Reset wire present, and absent.
            compile_run("test_commands.cpp", {"controller_block.inc": controller,
                                              "restart_block.inc": restart},
                        [f"TEST_RESET_PIN={reset_pin}"])

    def test_link_protocol(self):
        compile_run("test_link_protocol.cpp")

    def test_ota_stream(self):
        compile_run("test_ota.cpp")

    def test_loop_services(self):
        loop = extract("void loop() {", "\n}\n")
        self.assertIn("serviceRestart();", loop)
        self.assertIn("serviceOtaHealth();", loop)
        setup = extract("void setup() {", "void serviceOtaHealth() {")
        self.assertIn("enableLoopWDT();", setup)
        self.assertIn("configureWatchdog();", setup)
        # The core applies the DHCP hostname only when WiFi.mode() starts STA.
        self.assertLess(setup.index("WiFi.setHostname(deviceHostname.c_str());"),
                        setup.index("WiFi.mode(WIFI_STA);"))

    def test_rollback_is_deferred_to_the_sketch(self):
        self.assertIn('extern "C" bool verifyRollbackLater() { return true; }', SKETCH)

    def test_pn532_protocol_bounds(self):
        compile_run("test_protocol.cpp")

    def test_pn532_transport(self):
        compile_run("test_transport.cpp")

    def test_locked_reader_never_reads_badge_memory(self):
        tag_struct = extract("struct TagSnapshot {", "std::atomic<bool> pn532Ready")
        snapshot = extract("String bytesToString(const uint8_t *bytes, size_t length) {",
                           "// uid must hold 10 bytes.")
        compile_run("test_snapshot.cpp", {"tag_struct.inc": tag_struct,
                                          "snapshot_block.inc": snapshot})

    def test_reader_fault_recovery(self):
        block = (extract("void schedulePn532Retry() {", "// Runs on the NFC task only.") +
                 extract("// kReaderFailureLimit consecutive transport faults", "bool writeClassicBlocks("))
        compile_run("test_recovery.cpp", {"recovery_block.inc": block})

    def test_obsidian_policy(self):
        # LED caps and status mapping, buzzer gate, VSYS bands, USB_LIMITED.
        compile_run("test_obsidian.cpp")

    def test_pn7160_nci(self):
        # NCI framing and parsing, start-up sequence, tags, antenna self-test bands.
        compile_run("test_pn7160.cpp")

    def test_wifi_and_serial_provisioning(self):
        block = extract("// ---- Wi-Fi and serial provisioning", "}  // namespace")
        compile_run("test_wifi.cpp", {"wifi_block.inc": block})


if __name__ == "__main__":
    unittest.main(verbosity=2)
