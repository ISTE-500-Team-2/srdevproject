#!/usr/bin/env python3
"""Build the reader firmware for every board from this one source tree.

  python3 tools/build.py            # every board: big, mini, obsidian
  python3 tools/build.py big        # one board
  python3 tools/build.py --out DIR mini   # write to DIR instead of dist/<version>/

Writes dist/<version>/ (or --out DIR):
  arbor-reader-<version>-<board>.bin   application image (OTA, or USB at 0x10000)
  <board>-bootloader.bin (USB at 0x1000 on big, 0x0 on mini and obsidian),
  <board>-partitions.bin (USB at 0x8000); both only for a blank chip
  SHA256SUMS (every *.bin in the folder, sorted by name)
Set ARDUINO_CLI to the arduino-cli to use (default: arduino-cli on PATH).

The obsidian board uses the mini's chip (ESP32-C3) and partition layout; it is
selected with -DARBOR_BOARD_OBSIDIAN=1, passed through the core's empty
compiler.c/cpp.extra_flags properties (build.extra_flags carries the core's own
USB flags and is left alone). Its image carries the NUL-terminated marker
"ARBOR-IMAGE-BOARD:obsidian", which OTA tools use to tell it from a mini image;
the build checks that the obsidian image has it and the others don't.
"""
from __future__ import annotations

import argparse
import gzip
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
    "obsidian": "esp32:esp32:esp32c3:CDCOnBoot=cdc,FlashMode=dio,PartitionScheme=min_spiffs",
}
BUILD_PROPERTIES = {
    "obsidian": ["compiler.c.extra_flags=-DARBOR_BOARD_OBSIDIAN=1",
                 "compiler.cpp.extra_flags=-DARBOR_BOARD_OBSIDIAN=1"],
}
CHIP_IDS = {"big": 0x0000, "mini": 0x0005, "obsidian": 0x0005}
SLOT_BYTES = {"big": 0x140000, "mini": 0x1E0000, "obsidian": 0x1E0000}
# Mini and obsidian share a chip id; only the obsidian image carries this.
BOARD_MARKER = b"ARBOR-IMAGE-BOARD:obsidian"


def version() -> str:
    match = re.search(r'constexpr char kAppVersion\[\] = "([^"]+)";', (ROOT / "arbor_reader.ino").read_text())
    if not match:
        raise SystemExit("kAppVersion not found in arbor_reader.ino")
    return match.group(1)


def check_web_ui() -> None:
    """web_ui.h must serve exactly web/index.html.

    The gzip bytes depend on the zlib that ran embed_web.py (the committed file
    differs from Linux's output), so compare what they decompress to.
    """
    sys.path.insert(0, str(ROOT / "tools"))
    import embed_web
    html = embed_web.SOURCE.read_text(encoding="utf-8")
    expected = embed_web.render_header(html)
    actual = embed_web.OUTPUT.read_text(encoding="utf-8") if embed_web.OUTPUT.exists() else ""
    if actual == expected:
        return
    marker = "const uint8_t kWebUiGzip[] PROGMEM = {"
    head, _, tail = actual.partition(marker)
    data = bytes(int(byte, 16) for byte in re.findall(r"0x([0-9a-f]{2})", tail.partition("};")[0]))
    try:
        same = head == expected.partition(marker)[0] and gzip.decompress(data) == html.encode("utf-8")
    except (OSError, EOFError):
        same = False
    if not same:
        raise SystemExit("web_ui.h is stale; run tools/embed_web.py")


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="Build the reader firmware.")
    parser.add_argument("boards", nargs="*", metavar="board", help=f"{' or '.join(BOARDS)} (default: all)")
    parser.add_argument("--out", help="write the images here instead of dist/<version>/ "
                        "(use it for a build with a changed direct_trust.h)")
    args = parser.parse_args(argv)
    boards = args.boards or list(BOARDS)
    unknown = [board for board in boards if board not in BOARDS]
    if unknown:
        raise SystemExit(f"Unknown board(s) {unknown}; choose from {list(BOARDS)}")
    check_web_ui()
    release = version()
    dist = Path(args.out).resolve() if args.out else ROOT / "dist" / release
    dist.mkdir(parents=True, exist_ok=True)
    cli = os.environ.get("ARDUINO_CLI", "arduino-cli")
    sums = []
    for board in boards:
        out = ROOT / "build" / board
        properties = [arg for prop in BUILD_PROPERTIES.get(board, []) for arg in ("--build-property", prop)]
        subprocess.run([cli, "compile", "--fqbn", BOARDS[board], "--warnings", "all", *properties,
                        "--output-dir", str(out), str(ROOT)], check=True)
        app = (out / "arbor_reader.ino.bin").read_bytes()
        if app[0] != 0xE9 or (app[12] | app[13] << 8) != CHIP_IDS[board]:
            raise SystemExit(f"{board}: built image has the wrong chip id")
        if board == "obsidian" and BOARD_MARKER + b"\0" not in app:
            raise SystemExit(f"{board}: built image has no {BOARD_MARKER.decode()} marker")
        if board != "obsidian" and BOARD_MARKER in app:
            raise SystemExit(f"{board}: built image carries the obsidian board marker")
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
