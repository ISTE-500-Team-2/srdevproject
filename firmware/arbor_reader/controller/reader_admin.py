#!/usr/bin/env python3
"""Signed maintenance commands for an ARBOR reader (firmware 1.9+).

Uses the controller's config file (reader_url, reader_link_key_file):

  reader_admin.py --config wifi-controller.json state
  reader_admin.py --config wifi-controller.json identify
  reader_admin.py --config wifi-controller.json maintenance 10   # 0 closes
  reader_admin.py --config wifi-controller.json restart
  reader_admin.py --config wifi-controller.json ota build/big/arbor_reader.ino.bin

OTA streams the application image into the reader's spare slot. The reader
checks the signature, board, chip and SHA-256 before switching, restarts, and
keeps the new image only after it accepts a signed controller message within
five minutes (the running controller sends one every second); otherwise it
returns to the previous image on its own. This tool waits and reports which.

Before uploading, the tool checks that the image is for the reader's board
(device.board in its state). The chip id tells big (ESP32) from the ESP32-C3
boards; mini and obsidian share a chip, so an image holding the marker
ARBOR-IMAGE-BOARD:obsidian is an obsidian image and any other C3 image is a
mini image. A file name from tools/build.py must name the same board.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import re
import sys
import time

from wifi_controller import BridgeError, ReaderClient, body_json

CHIP_IDS = {'big': 0x0000, 'mini': 0x0005, 'obsidian': 0x0005}
# The mini and obsidian use the min_spiffs layout.
SLOT_BYTES = {'big': 0x140000, 'mini': 0x1E0000, 'obsidian': 0x1E0000}
# Only an obsidian image carries this (NUL-terminated); its firmware refuses an image without it.
OBSIDIAN_MARKER = b'ARBOR-IMAGE-BOARD:obsidian\0'
FILE_NAME = re.compile(r'arbor-reader-([0-9A-Za-z.+-]{1,31})-(big|mini|obsidian)\.bin')


def client_from_config(path):
    config = json.loads(Path(path).read_text())
    key = bytes.fromhex(Path(config['reader_link_key_file']).read_text().strip())
    return ReaderClient(config['reader_url'], key)


def image_info(image, path):
    """Validates an ESP application image and returns (chip_id, version).

    The version comes from tools/build.py's file name
    (arbor-reader-<version>-<board>.bin); the image descriptor only holds the
    Arduino core's build hash."""
    if len(image) < 0x70 or image[0] != 0xE9:
        raise SystemExit('Not an ESP application image (use the app .bin, not the merged or bootloader file)')
    chip = image[12] | (image[13] << 8)
    if int.from_bytes(image[32:36], 'little') != 0xABCD5432:
        raise SystemExit('Image has no application descriptor')
    match = FILE_NAME.fullmatch(Path(path).name)
    version = match.group(1) if match else image[48:80].split(b'\0', 1)[0].decode('ascii', 'replace') or 'unknown'
    return chip, version


def image_board(image, chip, path):
    """Returns the board an image was built for (None for an unknown chip).

    The marker decides first, because mini and obsidian share chip id 0x0005.
    A tools/build.py file name that names another board is refused."""
    if OBSIDIAN_MARKER in image:
        board = 'obsidian'
    else:
        board = {0x0000: 'big', 0x0005: 'mini'}.get(chip)
    match = FILE_NAME.fullmatch(Path(path).name)
    if match and match.group(2) != board:
        raise SystemExit(f'The file name says {match.group(2)!r}, but the image is for the {board!r} board')
    return board


def send_command(reader, state, message, attempts=3):
    """Commands share the reader's counter with the running controller; a
    collision is answered STALE_MESSAGE, so resynchronise and retry."""
    for _ in range(attempts):
        try:
            return reader.command(state, message)
        except BridgeError as error:
            if error.args[0] != 'reader_counter_stale':
                raise
            state = reader.state()
            reader.counter = max(reader.counter, state['last_counter']) + 5
    raise SystemExit('The reader kept refusing the counter; is another tool running?')


def ota(reader, image_path, wait_seconds):
    image = Path(image_path).read_bytes()
    chip, version = image_info(image, image_path)
    built_for = image_board(image, chip, image_path)
    state = reader.state()
    if reader.protocol != 2:
        raise SystemExit(f"Reader firmware {state.get('version')} has no OTA; flash 1.9+ over USB first")
    board = (state.get('device') or {}).get('board')
    if CHIP_IDS.get(board) != chip:
        raise SystemExit(f'Image is for chip id {chip:#06x}; the reader is the {board!r} board')
    if built_for != board:
        raise SystemExit(f'Image is for the {built_for!r} board; the reader is the {board!r} board')
    if len(image) > SLOT_BYTES[board]:
        raise SystemExit(f'Image is {len(image)} bytes; the OTA slot holds {SLOT_BYTES[board]}')
    if (state.get('device') or {}).get('ota', {}).get('pending_verify'):
        raise SystemExit('The running image has not been verified yet; wait for it first')
    for attempt in range(3):
        reader.counter = max(reader.counter, state['last_counter']) + 5 + attempt * 5
        manifest = body_json({'type': 'ota', 'session': state['session'], 'counter': reader.counter,
                              'size': len(image), 'sha256': hashlib.sha256(image).hexdigest(),
                              'board': board, 'version': version[:31]})
        print(f'Uploading {len(image)} bytes ({version}) to the {board} reader at {reader.url} ...', flush=True)
        reply = reader.request('/api/controller/ota', raw_body=manifest + b'\n' + image, timeout=180)
        if reply.get('error') == 'STALE_MESSAGE':
            state = reader.state()
            continue
        break
    if reply.get('type') != 'ota_ack' or reply.get('ok') is not True:
        raise SystemExit(f"Update refused: {reply.get('error', reply)}")
    print(f"Installed in {reply.get('slot')}; the reader is restarting.", flush=True)
    old_session = state['session']
    deadline = time.monotonic() + wait_seconds
    while time.monotonic() < deadline:
        time.sleep(3)
        try:
            current = reader.state()
        except Exception:  # Restarting or reconnecting to Wi-Fi.
            continue
        if current['session'] == old_session:
            continue
        status = (current.get('device') or {}).get('ota', {})
        if status.get('slot') != reply.get('slot'):
            raise SystemExit(f"Rolled back: the reader is running {status.get('slot')} ({current.get('version')})")
        if not status.get('pending_verify'):
            print(f"Verified: {current.get('version')} in {status.get('slot')}")
            return
    raise SystemExit('Timed out waiting for the reader to verify the new image')


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--config', required=True)
    sub = parser.add_subparsers(dest='action', required=True)
    sub.add_parser('state')
    sub.add_parser('identify')
    sub.add_parser('restart')
    maintenance = sub.add_parser('maintenance')
    maintenance.add_argument('minutes', type=int, choices=range(0, 31), metavar='MINUTES')
    update = sub.add_parser('ota')
    update.add_argument('image')
    update.add_argument('--wait', type=int, default=420, help='seconds to wait for verification')
    args = parser.parse_args(argv)

    reader = client_from_config(args.config)
    state = reader.state()
    if args.action == 'state':
        state.pop('_received_at', None)
        state.pop('uid', None)
        state.pop('uid_sealed', None)
        print(json.dumps(state, indent=2))
        return 0
    if args.action == 'ota':
        ota(reader, args.image, args.wait)
        return 0
    message = {'type': args.action}
    if args.action == 'maintenance':
        message['minutes'] = args.minutes
    accepted = send_command(reader, state, message)
    print(f"{args.action}: {'accepted' if accepted else 'refused'}")
    return 0 if accepted else 1


if __name__ == '__main__':
    sys.exit(main())
