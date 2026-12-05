"""Guided USB setup against the ARBOR 1.9.1 mini firmware's own serial dialogue.

FakeMini prints and answers exactly what firmware/arbor_reader/arbor_reader.ino
1.9.1 does on an ESP32-C3 mini: setup()'s start-up lines, handleSerialLine()'s
Controller/Ssid/Password phases, serviceWifi()/reportWifiConnected() output and
handleControllerLine()'s JSON replies. No real reader has run these steps yet.
"""
from collections import deque
import hashlib
import hmac
import json
from pathlib import Path
import re
import tempfile
import threading
import time
import unittest
from unittest.mock import MagicMock, patch

from setup_agent import Agent
from setup_gateway import Profiles
from setup_usb import SetupError, USBProvisioner, private_json

KEY = 'ab' * 32
SESSION = '1a2b3c4d'


class FakeMini:
    def __init__(self, saved_wifi=True, version='1.9.1', board='mini', network_ok=True, key_ok=True,
                 banner=True, session_line=True, stored_connects_during_prompt=False):
        self.saved_wifi, self.version, self.board = saved_wifi, version, board
        self.network_ok, self.key_ok = network_ok, key_ok
        self.banner, self.session_line = banner, session_line
        self.stored_connects_during_prompt = stored_connects_during_prompt
        self.written, self.link_key, self.boots, self.quiet = [], None, 0, 0
        self.reboot()

    def println(self, *lines):
        self.output.extend(line.encode() + b'\r\n' for line in lines)  # Serial.println

    def emit_json(self, value):
        self.output.append(json.dumps(value, separators=(',', ':')).encode() + b'\n')  # emitAccessJson

    def session(self):
        return {'type': 'reader_session', 'session': SESSION, 'version': self.version, 'board': self.board,
                'hostname': 'nfc-reader-mini', 'decision_timeout_ms': 2500,
                'network_key_configured': self.link_key is not None}

    def stored_connection(self):
        return ['WIFI_STORED_CONNECTED', 'IP=192.0.2.20', 'MDNS=nfc-reader-mini.local',
                'DNS=nfc-reader-mini.device.rit.edu', 'NFC_WEB_READY']

    def reboot(self):
        # A reset drops unread output; NVS (Wi-Fi, link key) survives.
        self.output, self.phase, self.ssid, self.partial = deque(), 'controller', None, b''
        self.boots += 1
        self.println('STATUS_LED pins=red:7,yellow:6,green:5 mode=controller')
        if self.banner:
            self.println(f'ARBOR version={self.version} board={self.board} chip=ESP32-C3 sda=0 scl=1')
        if self.session_line:
            self.emit_json(self.session())
        self.println(f'BOOT reset=usb count={self.boots} slot=app0 ota=valid hostname=nfc-reader-mini',
                     'NFC_POLL_TASK_READY', 'PROVISION_AVAILABLE command=ARBOR WIFI')
        if self.saved_wifi:
            self.println('WIFI_STORED_CONNECTING', 'WIFI_CREDENTIALS_FOUND', 'PN532_INIT bus=I2C sda=0 scl=1',
                         'PN532_READY chip=0x32 firmware=1.6')
            self.pending_stored = True
            if not self.stored_connects_during_prompt:
                self.println(*self.stored_connection())
                self.pending_stored = False
        else:
            self.println('WIFI_CREDENTIALS_NOT_FOUND', 'READY_FOR_WIFI', 'PN532_READY chip=0x32 firmware=1.6')
            self.phase, self.pending_stored = 'ssid', False

    # pyserial surface used by setup_usb
    def readline(self):
        if self.output:
            return self.output.popleft()
        self.quiet += 1
        if self.quiet > 200:
            raise AssertionError('setup kept reading after the reader went quiet')
        return b''

    def write(self, data):
        self.partial += data
        while b'\n' in self.partial:
            line, self.partial = self.partial.split(b'\n', 1)
            line = line.replace(b'\r', b'').decode()  # pollSerial drops '\r'
            self.written.append(line)
            self.handle(line)

    def flush(self):
        pass

    def close(self):
        pass

    # handleSerialLine()
    def handle(self, line):
        if self.phase == 'password':
            self.phase = 'controller'
            self.println('WIFI_CONNECTING')
            if self.network_ok:
                self.saved_wifi = True
                self.println('WIFI_CREDENTIALS_SAVED', 'WIFI_CONNECTED', 'IP=192.0.2.30',
                             'MDNS=nfc-reader-mini.local', 'DNS=nfc-reader-mini.device.rit.edu', 'NFC_WEB_READY')
            else:
                self.println('WIFI_FAILED status=1; saved credentials retained; retrying')
            return
        if not line:
            return
        if line == 'ARBOR WIFI':
            self.phase = 'ssid'
            self.println('READY_FOR_WIFI')
            if self.pending_stored:
                # serviceWifi() keeps connecting the saved network while the prompt is open.
                self.println(*self.stored_connection())
                self.pending_stored = False
            return
        if self.phase == 'ssid' and not line.startswith('{'):
            if len(line.encode()) > 32:
                self.phase = 'controller'
                self.println('WIFI_INPUT_INVALID')
            else:
                self.ssid, self.phase = line, 'password'
            return
        try:
            request = json.loads(line)
        except ValueError:
            return
        if request.get('type') == 'hello':
            self.emit_json(self.session())
        elif request.get('type') == 'provision_controller_key':
            configured = self.key_ok and bool(re.fullmatch('[0-9a-fA-F]{64}', request.get('key', '')))
            if configured:
                self.link_key = request['key']
            self.emit_json({'type': 'controller_key_configured', 'configured': configured})


def run_setup(reader, ssid='Lab', password='secret-pass', reuse_saved=False):
    with tempfile.TemporaryDirectory() as directory:
        stages = []
        provisioner = USBProvisioner({'path': '/dev/serial/by-id/mini'}, directory, threading.Event(), stages.append)
        def opened():
            provisioner.port = reader
            return reader
        def backup():
            stages.append('backing_up')
            reader.reboot()  # esptool --after hard_reset
        with patch.object(provisioner, 'check'), patch.object(provisioner, 'open', side_effect=opened), \
                patch.object(provisioner, 'reset', side_effect=reader.reboot), \
                patch.object(provisioner, 'backup', side_effect=backup) as backed_up:
            try:
                return provisioner.configure(ssid, password, KEY, reuse_saved=reuse_saved), provisioner, stages
            except SetupError as error:
                error.provisioner, error.backed_up = provisioner, backed_up.called
                raise


class ArborMiniSetupTests(unittest.TestCase):
    def test_new_network_on_a_saved_mini_uses_the_wifi_command_then_pairs(self):
        reader = FakeMini(saved_wifi=True, stored_connects_during_prompt=True)
        result, provisioner, stages = run_setup(reader)
        # The saved network's IP printed while the prompt was open is not taken as the new one.
        self.assertEqual(result, {'ip': '192.0.2.30', 'firmware': '1.9.1', 'readerReady': True})
        self.assertEqual(reader.written, ['ARBOR WIFI', 'Lab', 'secret-pass',
                                          json.dumps({'type': 'provision_controller_key', 'key': KEY})])
        self.assertEqual(reader.link_key, KEY)
        self.assertTrue(provisioner.changed)
        self.assertEqual(stages, ['backing_up', 'connecting', 'pairing'])

    def test_first_boot_mini_that_prompts_by_itself(self):
        reader = FakeMini(saved_wifi=False)
        result, _, _ = run_setup(reader)
        self.assertEqual(result['ip'], '192.0.2.30')
        self.assertEqual(reader.written[:3], ['ARBOR WIFI', 'Lab', 'secret-pass'])
        self.assertEqual(reader.link_key, KEY)

    def test_use_saved_wifi_only_sends_the_link_key(self):
        reader = FakeMini(saved_wifi=True)
        result, _, _ = run_setup(reader, ssid='', password='', reuse_saved=True)
        self.assertEqual(result['ip'], '192.0.2.20')
        self.assertEqual(reader.written, [json.dumps({'type': 'provision_controller_key', 'key': KEY})])

    def test_use_saved_wifi_without_saved_details_changes_nothing(self):
        reader = FakeMini(saved_wifi=False)
        with self.assertRaises(SetupError) as caught:
            run_setup(reader, ssid='', password='', reuse_saved=True)
        self.assertEqual(caught.exception.code, 'wifi_failed')
        self.assertEqual(reader.written, [])
        self.assertFalse(caught.exception.provisioner.changed)

    def test_network_that_does_not_connect_stops_before_pairing(self):
        reader = FakeMini(network_ok=False)
        with self.assertRaises(SetupError) as caught:
            run_setup(reader)
        self.assertEqual(caught.exception.code, 'wifi_failed')
        self.assertIsNone(reader.link_key)
        self.assertNotIn('provision_controller_key', ''.join(reader.written))
        self.assertTrue(caught.exception.provisioner.changed)  # The agent restores NVS.

    def test_refused_link_key_fails_pairing(self):
        reader = FakeMini(key_ok=False)
        with self.assertRaises(SetupError) as caught:
            run_setup(reader)
        self.assertEqual(caught.exception.code, 'pairing_failed')

    def test_ssids_the_firmware_would_read_as_a_command_are_never_sent(self):
        for ssid in ['ARBOR WIFI', '{"type":"hello"}', 'x' * 33]:
            with self.subTest(ssid=ssid):
                reader = FakeMini()
                with self.assertRaises(SetupError) as caught:
                    run_setup(reader, ssid=ssid)
                self.assertEqual(caught.exception.code, 'wifi_failed')
                self.assertEqual(reader.written, [])

    def test_big_reader_or_unchecked_version_is_refused_before_backup_or_any_write(self):
        for options in [{'board': 'big'}, {'version': '1.9.0'}, {'version': '1.9.2'},
                        {'version': '1.9.0', 'banner': False}]:
            with self.subTest(**options):
                reader = FakeMini(**options)
                with self.assertRaises(SetupError) as caught:
                    run_setup(reader)
                self.assertEqual(caught.exception.code, 'unsupported_firmware')
                self.assertFalse(caught.exception.backed_up)
                self.assertFalse(caught.exception.provisioner.changed)
                self.assertTrue(all(line == '{"type":"hello"}' for line in reader.written))

    def test_lost_banner_is_identified_from_the_session_line(self):
        reader = FakeMini(banner=False)
        result, _, _ = run_setup(reader)
        self.assertEqual(result['firmware'], '1.9.1')
        self.assertNotIn('{"type":"hello"}', reader.written)

    def test_lost_banner_and_session_line_are_asked_for_with_hello(self):
        reader = FakeMini(banner=False, session_line=False)
        result, _, _ = run_setup(reader)
        self.assertEqual(result['firmware'], '1.9.1')
        # Once before the backup, once after its reset; both before any Wi-Fi or key.
        self.assertEqual(reader.written[:3], ['{"type":"hello"}', '{"type":"hello"}', 'ARBOR WIFI'])


class FakeFieldnote:
    """The 1.7.1-c3-checkin dialogue as setup_usb.py expects it (that source is lost)."""

    def __init__(self):
        self.written, self.output = [], deque()
        self.reboot()

    def reboot(self):
        self.output = deque(line.encode() + b'\r\n' for line in [
            'FIELDNOTE version=1.7.1-c3-checkin chip=ESP32-C3 sda=0 scl=1', 'WIFI_FAILED saved', 'READY_FOR_WIFI'])

    def readline(self):
        if not self.output:
            raise AssertionError('quiet')
        return self.output.popleft()

    def write(self, data):
        for line in data.decode().splitlines():
            self.written.append(line)
            if line.startswith('{'):
                self.output.append(b'{"type":"controller_key_configured","configured":true}\n')
            elif len(self.written) == 2:
                # setup_usb.py takes PN532 readiness from the output after Wi-Fi connects.
                self.output.extend([b'IP=192.0.2.40\r\n', b'PN532_READY chip=0x32\r\n', b'NFC_WEB_READY\r\n'])

    def flush(self):
        pass

    def close(self):
        pass


class FieldnoteStillSupportedTests(unittest.TestCase):
    def test_fieldnote_1_7_1_flow_is_unchanged(self):
        reader = FakeFieldnote()
        result, _, _ = run_setup(reader)
        self.assertEqual(result, {'ip': '192.0.2.40', 'firmware': '1.7.1-c3-checkin', 'readerReady': True})
        self.assertEqual(reader.written, ['Lab', 'secret-pass', json.dumps({'type': 'provision_controller_key', 'key': KEY})])


class ArborMiniGatewayTests(unittest.TestCase):
    def firmware_poll(self, counter, uid=''):
        # runDirectGatewayTask(): ArduinoJson keeps insertion order, compact output.
        return json.dumps({'type': 'reader_poll', 'session': SESSION, 'nonce': '0f' * 16, 'counter': counter,
                           'scan_id': 0, 'pending': False, 'reader_ready': True, 'uid': uid,
                           'uptime_ms': 51234}, separators=(',', ':')).encode()

    def test_gateway_answers_the_firmwares_poll_with_a_reply_it_accepts(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            private_json(root / ('usb-' + 'c' * 24 + '.json'), {'deviceId': 'usb-' + 'c' * 24, 'jobId': 'job',
                         'readerId': 'mini', 'readerSecret': 'd' * 64, 'linkKey': KEY, 'backendUrl': 'https://backend.example'})
            profiles, key = Profiles(root, 'https://backend.example'), bytes.fromhex(KEY)
            raw = self.firmware_poll(1)
            signature = hmac.new(key, b'reader-poll\n' + raw, hashlib.sha256).hexdigest()
            with patch('wireless.reader_bridge.BackendClient.health', return_value=True):
                body, reply_signature = profiles.signed_poll(raw, signature)
            # The checks the firmware makes before trusting a reply.
            reply = json.loads(body)
            self.assertLessEqual(len(body), 2048)
            self.assertEqual(reply_signature, hmac.new(key, b'gateway-reply\n' + body, hashlib.sha256).hexdigest())
            self.assertEqual((reply['type'], reply['session'], reply['nonce'], reply['counter']),
                             ('gateway_reply', SESSION, '0f' * 16, 1))
            self.assertIs(reply['ready'], True)
            status = json.loads((root / ('usb-' + 'c' * 24 + '.status')).read_text())
            self.assertEqual(status['pairingProof'], hashlib.sha256(key).hexdigest())
            self.assertEqual(status['reader']['state'], 'ready')

    def test_setup_verification_accepts_1_9_1_and_refuses_other_versions(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            agent = Agent({'state_dir': str(root / 'state'), 'profiles': str(root / 'profiles'),
                           'backend_url': 'https://backend.example'}, client=MagicMock())
            device = 'usb-' + 'c' * 24
            job = {'id': 'job', 'deviceId': device, 'readerId': 'mini', 'readerSecret': 'd' * 64}
            private_json(agent.profiles / (device + '.status'), {'updated_at': time.time(), 'esp32': {'state': 'ready'},
                         'reader': {'state': 'ready'}, 'pairingProof': hashlib.sha256(bytes.fromhex(KEY)).hexdigest()})
            with patch('setup_agent.AccessClient') as backend:
                backend.return_value.status.return_value = {'mode': 'disabled'}
                agent.verify(job, {'firmware': '1.9.1'}, KEY, threading.Event())
                with self.assertRaises(SetupError):
                    agent.verify(job, {'firmware': '1.9.0'}, KEY, threading.Event())


if __name__ == '__main__':
    unittest.main()
