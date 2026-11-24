#!/usr/bin/env python3
"""Build the reader firmware for every board from this one source tree.

  python3 tools/build.py            # both boards
  python3 tools/build.py big        # one board

Writes dist/<version>/:
  arbor-reader-<version>-<board>.bin   application image (OTA, or USB at 0x10000)
  <board>-bootloader.bin, <board>-partitions.bin (only for a blank chip)
  SHA256SUMS
Set ARDUINO_CLI to the arduino-cli to use (default: arduino-cli on PATH).
"""
from __future__ import annotations

import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
BOARDS = {
    "big": "esp32:esp32:esp32",
    # The mini polls the TLS gateway (HTTPS client), which does not fit the
    # default 1.25 MB app slots: it uses the core's min_spiffs layout (two
    # 1.875 MB slots; NVS, otadata and app0 stay where they were).
    "mini": "esp32:esp32:esp32c3:CDCOnBoot=cdc,FlashMode=dio,PartitionScheme=min_spiffs",
}
CHIP_IDS = {"big": 0x0000, "mini": 0x0005}
SLOT_BYTES = {"big": 0x140000, "mini": 0x1E0000}


def version() -> str:
    match = re.search(r'constexpr char kAppVersion\[\] = "([^"]+)";', (ROOT / "arbor_reader.ino").read_text())
    if not match:
        raise SystemExit("kAppVersion not found in arbor_reader.ino")
    return match.group(1)


def main(argv: list[str]) -> int:
    boards = argv or list(BOARDS)
    unknown = [board for board in boards if board not in BOARDS]
    if unknown:
        raise SystemExit(f"Unknown board(s) {unknown}; choose from {list(BOARDS)}")
    subprocess.run([sys.executable, str(ROOT / "tools/embed_web.py"), "--check"], check=True)
    release = version()
    dist = ROOT / "dist" / release
    dist.mkdir(parents=True, exist_ok=True)
    cli = os.environ.get("ARDUINO_CLI", "arduino-cli")
    sums = []
    for board in boards:
        out = ROOT / "build" / board
        subprocess.run([cli, "compile", "--fqbn", BOARDS[board], "--warnings", "all",
                        "--output-dir", str(out), str(ROOT)], check=True)
        app = (out / "arbor_reader.ino.bin").read_bytes()
        if app[0] != 0xE9 or (app[12] | app[13] << 8) != CHIP_IDS[board]:
            raise SystemExit(f"{board}: built image has the wrong chip id")
        if len(app) > SLOT_BYTES[board]:
            raise SystemExit(f"{board}: {len(app)} bytes does not fit the {SLOT_BYTES[board]}-byte OTA slot")
        files = {
            f"arbor-reader-{release}-{board}.bin": out / "arbor_reader.ino.bin",
            f"{board}-bootloader.bin": out / "arbor_reader.ino.bootloader.bin",
            f"{board}-partitions.bin": out / "arbor_reader.ino.partitions.bin",
        }
        for name, source in files.items():
            shutil.copyfile(source, dist / name)
        print(f"{board}: {len(app)} bytes ({100 * len(app) // SLOT_BYTES[board]}% of the OTA slot)")
    for path in sorted(dist.glob("*.bin")):
        sums.append(f"{hashlib.sha256(path.read_bytes()).hexdigest()}  {path.name}")
    (dist / "SHA256SUMS").write_text("\n".join(sums) + "\n")
    print(f"Wrote {dist}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
