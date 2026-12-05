"""USB onboarding for verified C3 reader firmware. Never invent an access grant.

Two firmware families are accepted, each identified from its own startup output
before anything is written:
  - the retained Fieldnote 1.7.1-c3-* build (``FIELDNOTE version=...``), and
  - ARBOR mini firmware 1.9.1 (``ARBOR version=... board=mini``), whose serial
    dialogue is taken from firmware/arbor_reader/arbor_reader.ino and provision.py.
Big (classic ESP32) ARBOR readers are refused: the Pi calls those readers
instead of being polled by them, which this flow does not set up.

All backups and process output stay private on the Pi. No firmware image,
bootloader or partition table is written; failed provisioning restores only the
validated original NVS partition. The USB by-id identity is retained throughout.
"""
from __future__ import annotations
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import time

import serial
from serial.tools import list_ports


# ARBOR firmware versions whose serial dialogue and gateway poll this code follows.
# Add a version only after checking its arbor_reader.ino against this file.
ARBOR_MINI_VERSIONS = frozenset({'1.9.1'})
ARBOR_BANNER = re.compile(r'ARBOR version=(\S+) board=(\S+) chip=(\S+) sda=(\d+) scl=(\d+)')
# Printed by ARBOR firmware after start-up; the command opens the Wi-Fi prompt.
ARBOR_PROMPT = 'PROVISION_AVAILABLE command=ARBOR WIFI'
ARBOR_WIFI_COMMAND = 'ARBOR WIFI'
# Lines that end an ARBOR Wi-Fi attempt without a usable, saved connection.
ARBOR_WIFI_FAILURES = ('WIFI_FAILED', 'WIFI_INPUT_INVALID', 'WIFI_INPUT_TIMEOUT',
                       'WIFI_CREDENTIALS_SAVE_FAILED', 'WIFI_STORAGE_INPUT_INVALID', 'WIFI_STORAGE_OPEN_FAILED')


def supported_firmware(version):
    return isinstance(version, str) and (version.startswith('1.7.1-c3-') or version in ARBOR_MINI_VERSIONS)


def arbor_wifi_lines_ok(ssid, password):
    # The firmware reads one line each. An SSID equal to the command or starting
    # with '{' would be taken as a command or controller JSON (provision.py).
    return (0 < len(ssid.encode()) <= 32 and len(password.encode()) <= 64
            and ssid != ARBOR_WIFI_COMMAND and not ssid.startswith('{')
            and not any(c in ssid + password for c in '\n\r\0'))


class SetupError(Exception):
    def __init__(self, code):
        self.code = code
        super().__init__(code)  # Fixed codes only; never SSID/password/serial lines.


def private_bytes(path, data):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
    temp = path.with_suffix('.tmp')
    with temp.open('wb') as handle:
        os.chmod(temp, 0o600)
        handle.write(data)
    temp.replace(path)


def private_json(path, value):
    private_bytes(path, json.dumps(value).encode())


def usb_devices():
    result = {}
    aliases = list(Path('/dev/serial/by-id').glob('*'))
    for port in list_ports.comports():
        if port.vid != 0x303a or not port.serial_number:
            continue
        alias = next((p for p in aliases if os.path.realpath(p) == os.path.realpath(port.device)), None)
        if not alias:
            continue  # Do not provision through an unstable ttyACM number.
        identity = hashlib.sha256(f'{port.vid}:{port.pid}:{port.serial_number}'.encode()).hexdigest()[:24]
        result['usb-' + identity] = {'path': str(alias), 'id': 'usb-' + identity,
                                    'model': 'Espressif USB reader', 'transport': 'usb'}
    return result


# Validate the flash partition table/checksum before trusting backup offsets for credential restoration.
def validated_nvs(data):
    if len(data) not in (4*1024*1024, 8*1024*1024):
        raise SetupError('backup_failed')
    table = data[0x8000:0x9000]
    found = []
    checksum = False
    for offset in range(0, 0x1000, 32):
        entry = table[offset:offset+32]
        magic, = struct.unpack_from('<H', entry)
        if magic == 0xebeb:
            checksum = hashlib.md5(table[:offset]).digest() == entry[16:32]
            break
        if magic != 0x50aa:
            raise SetupError('backup_failed')
        _, kind, subtype, start, size, label, _ = struct.unpack('<HBBII16sI', entry)
        if start + size > len(data):
            raise SetupError('backup_failed')
        if kind == 1 and subtype == 2 and label.rstrip(b'\0') == b'nvs':
            found.append((start, size))
    if not checksum or len(found) != 1 or found[0] != (0x9000, 0x5000):
        raise SetupError('backup_failed')
    # The retained supported C3 profile has app0 here. No arbitrary-board writes.
    if data[0x10000] != 0xe9 or struct.unpack_from('<H', data, 0x10000+12)[0] != 5:
        raise SetupError('unsupported_firmware')
    return found[0]


class USBProvisioner:
    def __init__(self, device, directory, cancelled, stage):
        self.path, self.root = device['path'], Path(directory)
        self.root.mkdir(parents=True, exist_ok=True, mode=0o700)
        self.root.chmod(0o700)
        self.cancelled, self.stage = cancelled, stage
        self.changed = False
        self.nvs = None
        self.port = None

    def check(self):
        if self.cancelled.is_set():
            raise SetupError('cancelled')
        if not Path(self.path).exists():
            raise SetupError('disconnected')

    def open(self):
        end = time.monotonic() + 10
        while not Path(self.path).exists() and time.monotonic() < end:
            if self.cancelled.is_set():
                raise SetupError('cancelled')
            time.sleep(.2)
        self.check()
        port = serial.Serial()
        port.port, port.baudrate, port.timeout = self.path, 115200, .25
        port.dtr = port.rts = False
        port.open()
        self.port = port
        return port

    def reset(self):
        # Native USB can re-enumerate. Reopen the SAME by-id identity afterward.
        from esptool.reset import HardReset
        port = self.open()
        try:
            HardReset(port, uses_usb=True)()
        finally:
            port.close()

    def esptool(self, arguments, label):
        self.check()
        with (self.root / (label + '.private.log')).open('wb') as output:
            os.chmod(output.name, 0o600)
            try:
                subprocess.run([sys.executable, '-m', 'esptool', '--chip', 'esp32c3',
                    '--port', self.path, '--baud', '460800', '--before', 'usb_reset',
                    '--after', 'hard_reset', *arguments], stdout=output, stderr=subprocess.STDOUT,
                    timeout=600 if label=='backup' else 60, check=True)
            except (subprocess.SubprocessError, OSError) as error:
                # A failed ROM read must not strand the original app in loader mode.
                try:
                    from esptool.reset import HardReset
                    port=serial.Serial();port.port=self.path;port.baudrate=115200;port.timeout=.25
                    port.dtr=port.rts=False;port.open()
                    try:HardReset(port,uses_usb=True)()
                    finally:port.close()
                except (serial.SerialException,OSError):
                    pass
                raise SetupError('backup_failed' if label == 'backup' else 'verification_failed') from error

    # Capture a validated flash/NVS backup before provisioning can overwrite the device's saved
    # configuration.
    def backup(self):
        self.stage('backing_up')
        destination = self.root / 'full-flash-before.private.bin'
        if destination.exists():
            # A retained recovery copy is immutable, never overwrite it on retry.
            proof = json.loads((self.root / 'backup-proof.json').read_text())
            data = destination.read_bytes()
            if hashlib.sha256(data).hexdigest() != proof['sha256']:
                raise SetupError('backup_failed')
        else:
            self.esptool(['read_flash', '0', 'ALL', str(destination)], 'backup')
            destination.chmod(0o600)
            data = destination.read_bytes()
            self.nvs = validated_nvs(data)
            private_json(self.root / 'backup-proof.json', {'bytes': len(data), 'sha256': hashlib.sha256(data).hexdigest()})
        self.nvs = validated_nvs(data)
        offset, size = self.nvs
        (self.root / 'original-nvs.private.bin').write_bytes(data[offset:offset+size])
        (self.root / 'original-nvs.private.bin').chmod(0o600)

    def next_line(self, port):
        """One stripped line ('' on timeout). Reopens the same by-id port if USB re-enumerated."""
        if self.cancelled.is_set():
            raise SetupError('cancelled')
        try:
            return port, port.readline().decode('utf-8', errors='replace').strip()
        except (serial.SerialException, OSError):
            port.close()
            time.sleep(.5)
            try:
                return self.open(), ''
            except (serial.SerialException, OSError):
                return port, ''

    @staticmethod
    def identify(state, family, version, board, chip, pins):
        if family == 'fieldnote':
            supported = version.startswith('1.7.1-c3-') and chip == 'ESP32-C3' and pins == ('0', '1')
        else:
            supported = version in ARBOR_MINI_VERSIONS and board == 'mini' and chip == 'ESP32-C3' and pins in (None, ('0', '1'))
        if not supported or state['family'] not in (None, family) or state['version'] not in (None, version):
            raise SetupError('unsupported_firmware')
        state.update(family=family, version=version, chip=chip)

    def read_boot(self, port, timeout=45):
        deadline = time.monotonic() + timeout
        state = {'version': None, 'chip': None, 'ip': None, 'pn532': False, 'readyForWifi': False,
                 'family': None, 'arborPrompt': False, 'savedWifi': None, 'wifiReady': False}
        while time.monotonic() < deadline:
            port, line = self.next_line(port)
            match = re.fullmatch(r'FIELDNOTE version=(\S+) chip=(\S+) sda=(\d+) scl=(\d+)', line)
            arbor = ARBOR_BANNER.fullmatch(line)
            if match:
                self.identify(state, 'fieldnote', match[1], None, match[2], match.groups()[2:])
            elif arbor:
                self.identify(state, 'arbor', arbor[1], arbor[2], arbor[3], arbor.groups()[3:])
            elif line == ARBOR_PROMPT and state['family'] != 'fieldnote':
                state['arborPrompt'] = True
            elif line in ('WIFI_CREDENTIALS_FOUND', 'WIFI_CREDENTIALS_NOT_FOUND') and (state['arborPrompt'] or state['family'] == 'arbor'):
                # ARBOR start-up is complete; its Wi-Fi is driven by explicit commands.
                state['savedWifi'] = line == 'WIFI_CREDENTIALS_FOUND'
                return port, state
            elif line.startswith('{"type":"reader_session"') and state['family'] != 'fieldnote':
                # ARBOR prints its session at start-up. Only a matching one identifies;
                # anything else leaves the reader unidentified (and so refused).
                try:
                    session = json.loads(line)
                except ValueError:
                    continue
                if session.get('version') in ARBOR_MINI_VERSIONS and session.get('board') == 'mini':
                    self.identify(state, 'arbor', session['version'], 'mini', 'ESP32-C3', None)
            elif line.startswith('IP='):
                from ipaddress import ip_address
                try:
                    state['ip'] = str(ip_address(line[3:]))
                except ValueError:
                    raise SetupError('verification_failed')
            elif line.startswith('PN532_READY '):
                state['pn532'] = True
            elif line == 'READY_FOR_WIFI':
                state['readyForWifi'] = True
                return port, state
            elif line == 'NFC_WEB_READY':
                state['wifiReady'] = True
                return port, state
            elif line.startswith('WIFI_FAILED '):
                state['wifiFailed'] = True
        raise SetupError('wifi_failed')

    def ask_session(self, port, state):
        """Identify ARBOR firmware whose start-up banner was lost while USB re-enumerated.

        Sent only after the ARBOR-only prompt line: `hello` is a read-only query
        that the firmware answers with its version and board, and a line starting
        with '{' is never taken as an SSID by it.
        """
        if state['version'] is not None or not state['arborPrompt']:
            return port
        self.check()
        port.write(b'{"type":"hello"}\n')
        port.flush()
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            port, line = self.next_line(port)
            try:
                value = json.loads(line)
            except ValueError:
                continue
            if isinstance(value, dict) and value.get('type') == 'reader_session':
                self.identify(state, 'arbor', str(value.get('version')), value.get('board'), 'ESP32-C3', None)
                return port
        raise SetupError('unsupported_firmware')

    def send_link_key(self, port, link_key):
        self.stage('pairing')
        self.check()
        self.changed = True
        port.write((json.dumps({'type': 'provision_controller_key', 'key': link_key}) + '\n').encode())
        port.flush()
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            port, line = self.next_line(port)
            try:
                value = json.loads(line)
            except ValueError:
                continue
            if isinstance(value, dict) and value.get('type') == 'controller_key_configured':
                if value.get('configured') is True:
                    return port
                raise SetupError('pairing_failed')
        raise SetupError('pairing_failed')

    def wait_arbor_wifi(self, port, state, provisioned, timeout=50):
        """Follow ARBOR's Wi-Fi output to a fresh IP= and NFC_WEB_READY.

        For new details, nothing counts until the firmware has started THIS attempt
        (WIFI_CONNECTING): a saved network may connect while the prompt is open.
        The firmware saves new details only once they connect (WIFI_CREDENTIALS_SAVED,
        then WIFI_CONNECTED); on WIFI_FAILED it goes back to the saved network itself.
        """
        started, connected, address = not provisioned, False, None
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            port, line = self.next_line(port)
            if line.startswith('PN532_READY '):
                state['pn532'] = True
            elif line in ('WIFI_INPUT_INVALID', 'WIFI_INPUT_TIMEOUT') or (started and line.startswith(ARBOR_WIFI_FAILURES)):
                raise SetupError('wifi_failed')
            elif provisioned and line == 'WIFI_CONNECTING':
                started = True
            elif started and line == ('WIFI_CONNECTED' if provisioned else 'WIFI_STORED_CONNECTED'):
                connected = True
            elif not provisioned and line == 'WIFI_RECONNECTED':
                connected = True
            elif connected and line.startswith('IP='):
                from ipaddress import ip_address
                try:
                    address = str(ip_address(line[3:]))
                except ValueError:
                    raise SetupError('verification_failed')
            elif connected and address and line == 'NFC_WEB_READY':
                state['ip'] = address
                return port
        raise SetupError('wifi_failed')

    def configure_arbor(self, port, state, ssid, password, link_key, reuse_saved):
        self.stage('connecting')
        if reuse_saved:
            if state['savedWifi'] is False:
                raise SetupError('wifi_failed')
            if not (state['wifiReady'] and state['ip']):
                port = self.wait_arbor_wifi(port, state, provisioned=False)
        else:
            if not arbor_wifi_lines_ok(ssid, password):
                raise SetupError('wifi_failed')
            self.check()
            # 1.9.1 changes a working network too, so no "already connected" refusal.
            port.write((ARBOR_WIFI_COMMAND + '\n').encode())
            port.flush()
            deadline = time.monotonic() + 5
            while True:
                if time.monotonic() >= deadline:
                    raise SetupError('wifi_failed')
                port, line = self.next_line(port)
                if line.startswith('PN532_READY '):
                    state['pn532'] = True
                elif line == 'READY_FOR_WIFI':
                    break
            self.check()
            self.changed = True
            port.write((ssid + '\n' + password + '\n').encode())
            port.flush()
            port = self.wait_arbor_wifi(port, state, provisioned=True)
        # PN532 readiness is proven afterwards by the signed poll's reader_ready
        # (verification); its PN532_READY line can be printed before the port opens.
        self.send_link_key(port, link_key)
        return {'ip': state['ip'], 'firmware': state['version'], 'readerReady': state['pn532']}

    def configure(self, ssid, password, link_key, reuse_saved=False):
        port = None
        try:
            # Positively identify supported application firmware before entering ROM.
            self.reset()
            port, initial = self.read_boot(self.open())
            port = self.ask_session(port, initial)
            port.close()
            if initial['chip'] != 'ESP32-C3' or initial['version'] is None:
                raise SetupError('unsupported_firmware')
            self.backup()
            self.check()
            # esptool's checked backup resets into the existing application.
            port = self.open()
            port, state = self.read_boot(port)
            port = self.ask_session(port, state)
            if state['version'] is None or (state['family'], state['version']) != (initial['family'], initial['version']):
                # A missed startup marker must not authorize a write to unknown firmware.
                raise SetupError('unsupported_firmware')
            if state['family'] == 'arbor':
                return self.configure_arbor(port, state, ssid, password, link_key, reuse_saved)
            self.stage('connecting')
            if state['readyForWifi']:
                if reuse_saved or not ssid:
                    raise SetupError('wifi_failed')
                self.check()
                self.changed = True
                port.write((ssid + '\n' + password + '\n').encode())
                port.flush()
                port, connected = self.read_boot(port)
                state.update({k: v for k, v in connected.items() if v is not None})
                if connected['readyForWifi'] or not connected['ip']:
                    raise SetupError('wifi_failed')
            elif not reuse_saved:
                # Never silently ignore a requested network change.
                raise SetupError('wifi_already_connected')
            if not state['ip'] or not state['pn532']:
                raise SetupError('verification_failed')
            self.send_link_key(port, link_key)
            return {'ip': state['ip'], 'firmware': state['version'], 'readerReady': state['pn532']}
        finally:
            if self.port is not None:
                self.port.close()

    # Restore the saved configuration after an interrupted or rejected provisioning attempt.
    def rollback(self):
        if not self.changed:
            return
        if not self.nvs:
            raise SetupError('verification_failed')
        # Cancellation blocks new work, but must not prevent restoring our changes.
        was_cancelled = self.cancelled.is_set()
        self.cancelled.clear()
        try:
            self.esptool(['write_flash', '--flash_size', 'keep', '--flash_mode', 'keep', '--flash_freq', 'keep',
                          hex(self.nvs[0]), str(self.root / 'original-nvs.private.bin')], 'restore-nvs')
        finally:
            if was_cancelled:
                self.cancelled.set()
