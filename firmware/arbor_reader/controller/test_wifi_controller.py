#!/usr/bin/env python3
"""Controller-side link protocol against a simulated 1.8 and 1.9 reader.

The vectors are the ones the firmware's own host tests assert
(tools/test_link_protocol.cpp, tools/test_commands.cpp), so a mismatch between
the C++ and Python sides fails one of the two suites.
Run: python3 controller/test_wifi_controller.py
"""
from __future__ import annotations

import hashlib
import hmac
import io
import json
from pathlib import Path
import sys
import tempfile
import time
import unittest
import urllib.error

sys.path.insert(0, str(Path(__file__).resolve().parent))
import reader_admin  # noqa: E402
import wifi_controller as wc  # noqa: E402

KEY = bytes(range(32))


class Response(io.BytesIO):
    def __init__(self, body, headers):
        super().__init__(body)
        self.headers = headers

    def __enter__(self):
        return self

    def __exit__(self, *_):
        return False


class FakeReader:
    """Behaves like the firmware's controller endpoints."""

    def __init__(self, protocol=2, latched=False, uid='04:53:D2:95:22:02:89'):
        self.protocol, self.latched = protocol, latched
        self.session, self.scan_id, self.counter, self.uid = '0123abcd', 9, 0, uid
        self.requests, self.ota_bodies = [], []
        self.board = 'big'
        self.forge_v1_only = False
        self.commands = []
        self.stale_next_decision = False
        self.stale_hits = 0

    def mac(self, data):
        return hmac.new(KEY, data, hashlib.sha256).hexdigest()

    def reply(self, path, value, code=200):
        raw = json.dumps(value, separators=(',', ':')).encode()
        headers = {}
        if self.protocol == 2 and not self.forge_v1_only:
            headers['X-Arbor-Signature-V2'] = self.mac(wc.v2_response_input(path, raw))
        headers['X-Arbor-Signature'] = self.mac(raw)  # 1.9 signs replies both ways.
        if code != 200:
            raise urllib.error.HTTPError('http://reader' + path, code, 'error', headers, io.BytesIO(raw))
        return Response(raw, headers)

    def __call__(self, request, timeout):
        path = request.full_url.split('http://nfc-reader.device.rit.edu', 1)[1]
        headers = {k.lower(): v for k, v in request.header_items()}
        self.requests.append((request.get_method(), path, headers))
        if request.get_method() == 'GET':
            state = {'type': 'reader_state', 'version': '1.9.0', 'session': self.session, 'scan_id': self.scan_id,
                     'pending': True, 'reader_ready': True, 'last_counter': self.counter, 'uptime_ms': 5000,
                     'device': {'board': self.board, 'hostname': 'nfc-reader', 'ota': {'slot': 'app0', 'pending_verify': False}},
                     'reader_fault': 'none', 'needs_power_cycle': False, 'protocol_latched': self.latched}
            if self.protocol == 2:
                stream = hmac.new(KEY, f'arbor/2 uid\n{self.session}\n{self.scan_id}'.encode(), hashlib.sha256).digest()
                state['uid_sealed'] = bytes(a ^ b for a, b in zip(self.uid.encode(), stream)).hex()
            if self.protocol == 1 or not self.latched:
                state['uid'] = self.uid
            return self.reply(path, state)
        body = request.data
        if path == '/api/controller/ota':
            manifest = body.split(b'\n', 1)[0]
            assert headers['x-arbor-signature-v2'] == self.mac(wc.v2_request_input('POST', path, manifest))
            self.ota_bodies.append(body)
            value = json.loads(manifest)
            if value['counter'] <= self.counter:
                return self.reply(path, {'type': 'ota_ack', 'ok': False, 'error': 'STALE_MESSAGE'}, 409)
            self.counter = value['counter']
            return self.reply(path, {'type': 'ota_ack', 'ok': True, 'session': self.session,
                                     'counter': value['counter'], 'slot': 'app1', 'version': value['version']})
        if 'x-arbor-signature-v2' in headers and self.protocol == 2:
            ok = headers['x-arbor-signature-v2'] == self.mac(wc.v2_request_input('POST', path, body))
            if ok and json.loads(body)['type'] == 'controller_status':
                self.latched = True  # Only the heartbeat latches.
        else:
            ok = not self.latched and headers.get('x-arbor-signature') == self.mac(body)
        if not ok:
            return self.reply(path, {'error': 'INVALID_SIGNATURE'}, 401)
        message = json.loads(body)
        if self.stale_next_decision and message['type'] == 'access_decision':
            # reader_admin.py took counters just before this decision arrived.
            self.stale_next_decision = False
            self.counter = message['counter'] + 4
            self.stale_hits += 1
        if message['counter'] <= self.counter:
            return self.reply(path, {'error': 'STALE_MESSAGE'}, 409)
        self.counter = message['counter']
        self.commands.append(message)
        return self.reply(path, {'type': 'controller_ack', 'session': self.session, 'accepted': True,
                                 'counter': message['counter']})


def client(reader):
    return wc.ReaderClient('http://nfc-reader.device.rit.edu', KEY, opener=reader)


class LinkProtocolTests(unittest.TestCase):
    def test_vectors_match_firmware(self):
        body = b'{"type":"controller_status","session":"0123abcd","ready":true,"counter":1}'
        mac = lambda data: hmac.new(KEY, data, hashlib.sha256).hexdigest()
        self.assertEqual(mac(wc.v2_request_input('POST', '/api/controller/command', body)),
                         'efa09101cfcacbf7718d6f78e5eeecd540cf5d07fb49cc6e75c8311dbbd721cf')
        self.assertEqual(mac(wc.v2_response_input('/api/controller/state', b'{"type":"reader_state"}')),
                         '260d7525c77b55a285de9899557e8f90371ae9da61e2d07f0db99cad1534bfbf')
        self.assertEqual(wc.unseal_uid(KEY, '0123abcd', 9, 'f1668bda267627b67d9a383e96510e29474b7b84'),
                         '04:53:D2:95:22:02:89')
        with self.assertRaises(wc.BridgeError):
            wc.unseal_uid(KEY, '0123abcd', 9, 'zz')

    def test_new_reader_latches_protocol_2_and_unseals_the_uid(self):
        reader = FakeReader(protocol=2)
        c = client(reader)
        state = c.state()
        self.assertEqual(c.protocol, 2)
        self.assertEqual(state['uid'], '04:53:D2:95:22:02:89')
        self.assertTrue(c.command(state, {'type': 'controller_status', 'ready': True}))
        method, path, headers = reader.requests[-1]
        self.assertIn('x-arbor-signature-v2', headers)
        self.assertNotIn('x-arbor-signature', headers)
        self.assertTrue(reader.latched)
        # Latched: no clear UID any more, still unsealed correctly.
        self.assertEqual(c.state()['uid'], '04:53:D2:95:22:02:89')

    def test_old_reader_still_works_on_protocol_1(self):
        reader = FakeReader(protocol=1)
        c = client(reader)
        state = c.state()
        self.assertEqual((c.protocol, state['uid']), (1, '04:53:D2:95:22:02:89'))
        self.assertTrue(c.command(state, {'type': 'controller_status', 'ready': True}))
        headers = reader.requests[-1][2]
        self.assertIn('x-arbor-signature', headers)  # What 1.8 checks.

    def test_no_downgrade_after_protocol_2(self):
        reader = FakeReader(protocol=2)
        c = client(reader)
        c.state()
        reader.forge_v1_only = True  # An attacker replaying protocol-1 signed data.
        with self.assertRaises(wc.BridgeError):
            c.state()

    def test_signature_bound_to_path(self):
        reader = FakeReader(protocol=2)
        c = client(reader)
        good = reader.reply('/api/controller/state', {'type': 'reader_state'})
        moved = Response(good.getvalue(), {'X-Arbor-Signature-V2': reader.mac(
            wc.v2_response_input('/api/controller/command', good.getvalue()))})
        c.opener = lambda *_args, **_kw: moved
        with self.assertRaises(wc.BridgeError):
            c.request('/api/controller/state')

    def test_stale_counter_is_reported_and_resynchronised(self):
        reader = FakeReader(protocol=2)
        c = client(reader)
        state = c.state()
        reader.counter = 50  # reader_admin.py used counters meanwhile.
        with self.assertRaises(wc.BridgeError) as raised:
            c.command(state, {'type': 'controller_status', 'ready': True})
        self.assertEqual(raised.exception.args[0], 'reader_counter_stale')
        state = c.state()
        self.assertTrue(c.command(state, {'type': 'controller_status', 'ready': True}))

    def test_require_protocol_2_refuses_a_stripped_link(self):
        reader = FakeReader(protocol=1)  # Or a 1.9 reader behind a header-stripping attacker.
        c = wc.ReaderClient('http://nfc-reader.device.rit.edu', KEY, opener=reader, require_protocol_2=True)
        with self.assertRaises(wc.BridgeError):
            c.state()
        ok = FakeReader(protocol=2)
        c = wc.ReaderClient('http://nfc-reader.device.rit.edu', KEY, opener=ok, require_protocol_2=True)
        state = c.state()
        c.command(state, {'type': 'controller_status', 'ready': True})
        self.assertNotIn('x-arbor-signature', ok.requests[-1][2])

    def test_stale_counter_during_a_decision_retries_without_dropping_authorization(self):
        reader = FakeReader(protocol=2)
        decided = []

        class Backend:
            def __init__(self, *_args, **_kwargs):
                pass

            def health(self):
                return True

            def decide(self, uid):
                decided.append(uid)
                return {'allowed': False, 'reason': 'CARD_REVOKED', 'eventId': 'e', 'decisionId': 1, 'uidFingerprint': 'f'}

        class Loop:
            """Stops run() after a fixed number of passes."""
            def __init__(self, passes):
                self.passes = passes

            def is_set(self):
                return self.passes <= 0

            def wait(self, _seconds):
                self.passes -= 1
                time.sleep(0.01)  # Lets the backend worker thread finish.

        reader.stale_next_decision = True
        original = (wc.BackendClient, wc.ReaderClient)
        real_client = wc.ReaderClient
        wc.BackendClient = Backend
        wc.ReaderClient = lambda url, key, **kwargs: real_client(url, key, opener=reader, **kwargs)
        try:
            with tempfile.TemporaryDirectory() as folder:
                folder = Path(folder)
                (folder / 'key').write_text(KEY.hex())
                (folder / 'secret').write_text('s' * 40)
                config = {'reader_url': 'http://nfc-reader.device.rit.edu', 'reader_link_key_file': str(folder / 'key'),
                          'backend_url': 'https://backend.example', 'backend_reader_id': 'r1',
                          'backend_reader_secret_file': str(folder / 'secret'), 'status_file': str(folder / 'status.json')}
                wc.run(config, Loop(12))
                status = json.loads((folder / 'status.json').read_text())
        finally:
            wc.BackendClient, wc.ReaderClient = original
        decisions = [m for m in reader.commands if m['type'] == 'access_decision']
        not_ready = [m for m in reader.commands if m['type'] == 'controller_status' and m['ready'] is False]
        self.assertEqual(reader.stale_hits, 1)  # The collision really happened.
        self.assertEqual(decided, ['04:53:D2:95:22:02:89'])
        self.assertEqual(len(decisions), 1)  # Delivered after the resync, exactly once.
        self.assertEqual(not_ready, [])      # Authorization never reported down.
        self.assertTrue(status['backendReachable'])

    def test_status_file_reports_power_cycle_and_device(self):
        with tempfile.TemporaryDirectory() as folder:
            target = Path(folder) / 'status.json'
            state = {'reader_ready': False, 'needs_power_cycle': True, 'version': '1.9.0', 'protocol_latched': True,
                     'reader_fault': 'scl_held_low', 'ip': '129.21.41.118', 'device': {'hostname': 'nfc-reader', 'board': 'big'}}
            wc.write_status(target, True, True, 'ready', state)
            doc = json.loads(target.read_text())
            self.assertEqual(doc['reader']['label'], 'Power-cycle needed')
            self.assertEqual(doc['readerDevice']['fault'], 'scl_held_low')
            self.assertEqual(doc['readerDevice']['protocol'], 2)
            self.assertEqual(doc['readerDevice']['hostname'], 'nfc-reader')
            self.assertEqual(doc['reader']['detail'], 'PN532 state from the ESP32')
            self.assertNotIn('obsidian', doc['readerDevice'])

    def test_status_file_names_the_pn7160_and_passes_obsidian_details_through(self):
        details = {'power': {'vsys_v': 4.38, 'vsys_state': 'normal', 'usb_limited': False},
                   'selftest': {'current_ma': 182.5, 'agc': 812, 'band': 'ok', 'txldo_v': 3.3}}
        with tempfile.TemporaryDirectory() as folder:
            target = Path(folder) / 'status.json'
            state = {'reader_ready': True, 'version': '1.9.1', 'protocol_latched': True,
                     'device': {'hostname': 'obsidian-reader', 'board': 'obsidian', 'obsidian': details}}
            wc.write_status(target, True, True, 'ready', state)
            doc = json.loads(target.read_text())
            self.assertEqual(doc['reader']['detail'], 'PN7160 state from the reader')
            self.assertEqual(doc['readerDevice']['board'], 'obsidian')
            self.assertEqual(doc['readerDevice']['obsidian'], details)
            # Without the object (or without any state) nothing is added.
            del state['device']['obsidian']
            wc.write_status(target, True, True, 'ready', state)
            doc = json.loads(target.read_text())
            self.assertEqual(doc['reader']['detail'], 'PN7160 state from the reader')
            self.assertNotIn('obsidian', doc['readerDevice'])
            wc.write_status(target, False, True, 'reader_unreachable')
            doc = json.loads(target.read_text())
            self.assertEqual(doc['reader']['detail'], 'PN532 state from the ESP32')
            self.assertNotIn('readerDevice', doc)


def fake_image(chip, size=0x1000, marker=False):
    image = bytearray((i * 7) & 0xff for i in range(size))
    image[0], image[12], image[13] = 0xE9, chip & 0xff, chip >> 8
    image[32:36] = (0xABCD5432).to_bytes(4, 'little')
    image[48:80] = b'6671d0b'.ljust(32, b'\0')
    if marker:  # Where the firmware's string constants would be.
        image[0x800:0x800 + 27] = b'ARBOR-IMAGE-BOARD:obsidian\0'
    return bytes(image)


class AdminToolTests(unittest.TestCase):
    def test_image_checks(self):
        self.assertEqual(reader_admin.image_info(fake_image(0), 'arbor-reader-1.9.0-big.bin'), (0, '1.9.0'))
        self.assertEqual(reader_admin.image_info(fake_image(5), 'x.bin'), (5, '6671d0b'))
        with self.assertRaises(SystemExit):
            reader_admin.image_info(b'\x00' * 0x100, 'x.bin')
        bad = bytearray(fake_image(0))
        bad[32] = 0
        with self.assertRaises(SystemExit):
            reader_admin.image_info(bytes(bad), 'x.bin')

    def test_image_board_comes_from_the_marker_then_the_chip(self):
        board = lambda image, name='x.bin': reader_admin.image_board(image, image[12] | image[13] << 8, name)
        self.assertEqual(board(fake_image(0)), 'big')
        self.assertEqual(board(fake_image(5)), 'mini')
        self.assertEqual(board(fake_image(5, marker=True)), 'obsidian')
        self.assertIsNone(board(fake_image(9)))
        # The marker must be NUL-terminated.
        unterminated = bytearray(fake_image(5, marker=True))
        unterminated[0x800 + 26] = ord('x')
        self.assertEqual(board(bytes(unterminated)), 'mini')
        # build.py file names: the board must agree, and the version is read from them.
        self.assertEqual(board(fake_image(5, marker=True), 'arbor-reader-1.9.1-obsidian.bin'), 'obsidian')
        self.assertEqual(reader_admin.image_info(fake_image(5, marker=True), 'arbor-reader-1.9.1-obsidian.bin'),
                         (5, '1.9.1'))
        for image, name in [(fake_image(5), 'arbor-reader-1.9.1-obsidian.bin'),
                            (fake_image(5, marker=True), 'arbor-reader-1.9.1-mini.bin'),
                            (fake_image(0), 'arbor-reader-1.9.1-mini.bin')]:
            with self.assertRaises(SystemExit) as refused:
                board(image, name)
            self.assertIn('file name says', str(refused.exception))

    def ota_refusal(self, reader_board, image, name):
        reader = FakeReader(protocol=2)
        reader.board = reader_board
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / name
            path.write_bytes(image)
            with self.assertRaises(SystemExit) as refused:
                reader_admin.ota(client(reader), path, 1)
        self.assertEqual(reader.ota_bodies, [])
        return str(refused.exception)

    def test_ota_never_crosses_mini_and_obsidian(self):
        # Same chip id, so only the marker tells them apart; refused both ways, before uploading.
        self.assertEqual(self.ota_refusal('mini', fake_image(5, marker=True), 'arbor-reader-1.9.1-obsidian.bin'),
                         "Image is for the 'obsidian' board; the reader is the 'mini' board")
        self.assertEqual(self.ota_refusal('obsidian', fake_image(5), 'arbor-reader-1.9.1-mini.bin'),
                         "Image is for the 'mini' board; the reader is the 'obsidian' board")
        # Without a build.py file name too.
        self.assertIn("'obsidian' board", self.ota_refusal('mini', fake_image(5, marker=True), 'arbor_reader.ino.bin'))
        self.assertIn("'mini' board", self.ota_refusal('obsidian', fake_image(5), 'arbor_reader.ino.bin'))
        # A renamed file is refused before the reader is asked anything.
        self.assertIn('file name says', self.ota_refusal('obsidian', fake_image(5), 'arbor-reader-1.9.1-obsidian.bin'))
        # Big images and big readers keep the chip check and its message.
        self.assertEqual(self.ota_refusal('obsidian', fake_image(0), 'arbor-reader-1.9.1-big.bin'),
                         "Image is for chip id 0x0000; the reader is the 'obsidian' board")
        self.assertEqual(self.ota_refusal('big', fake_image(5, marker=True), 'arbor-reader-1.9.1-obsidian.bin'),
                         "Image is for chip id 0x0005; the reader is the 'big' board")

    def test_obsidian_ota_manifest_names_the_obsidian_board(self):
        reader = FakeReader(protocol=2)
        reader.board = 'obsidian'
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'arbor-reader-1.9.1-obsidian.bin'
            image = fake_image(5, marker=True)
            path.write_bytes(image)
            with self.assertRaises(SystemExit) as waited:  # The fake reader never restarts.
                reader_admin.ota(client(reader), path, 0)
            self.assertIn('Timed out', str(waited.exception))
        manifest, payload = reader.ota_bodies[0].split(b'\n', 1)
        manifest = json.loads(manifest)
        self.assertEqual(payload, image)
        self.assertEqual((manifest['board'], manifest['version'], manifest['size']), ('obsidian', '1.9.1', len(image)))
        self.assertEqual(reader_admin.SLOT_BYTES['obsidian'], reader_admin.SLOT_BYTES['mini'])

    def test_ota_refuses_wrong_board_before_uploading(self):
        reader = FakeReader(protocol=2)
        with tempfile.TemporaryDirectory() as folder:
            image = Path(folder) / 'arbor-reader-1.9.0-mini.bin'
            image.write_bytes(fake_image(5))
            with self.assertRaises(SystemExit):
                reader_admin.ota(client(reader), image, 1)
        self.assertEqual(reader.ota_bodies, [])

    def test_ota_refuses_protocol_1_readers(self):
        reader = FakeReader(protocol=1)
        with tempfile.TemporaryDirectory() as folder:
            image = Path(folder) / 'arbor-reader-1.9.0-big.bin'
            image.write_bytes(fake_image(0))
            with self.assertRaises(SystemExit):
                reader_admin.ota(client(reader), image, 1)
        self.assertEqual(reader.ota_bodies, [])

    def test_ota_upload_format(self):
        reader = FakeReader(protocol=2)
        c = client(reader)
        reader.counter = 40
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'arbor-reader-1.9.0-big.bin'
            image = fake_image(0)
            path.write_bytes(image)
            with self.assertRaises(SystemExit) as waited:  # The fake reader never restarts.
                reader_admin.ota(c, path, 0)
            self.assertIn('Timed out', str(waited.exception))
        manifest, payload = reader.ota_bodies[0].split(b'\n', 1)
        manifest = json.loads(manifest)
        self.assertEqual(payload, image)
        self.assertEqual(manifest['sha256'], hashlib.sha256(image).hexdigest())
        self.assertEqual((manifest['board'], manifest['version'], manifest['size']), ('big', '1.9.0', len(image)))
        self.assertGreater(manifest['counter'], 40)


if __name__ == '__main__':
    unittest.main(verbosity=2)
