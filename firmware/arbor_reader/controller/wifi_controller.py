#!/usr/bin/env python3
"""Wireless ESP32 controller and signed project-backend adapter.

Reader link protocol 2 (firmware 1.9+): every request and reply is signed
over "arbor/2 request|response", the method/path and the body, and the badge
UID arrives sealed (uid_sealed) so only the link-key holder can read it. The
first protocol-2 message latches the reader; older firmware keeps working on
protocol 1 (bare-body signatures, clear UID).

Point reader_url at the reader's RIT DNS name (http://nfc-reader.device.rit.edu),
not an IP: campus DHCP moves the reader, and the DNS record (from the RIT device
registration) follows its lease.
"""
from __future__ import annotations
import argparse
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime, timezone
import hashlib
import hmac
import json
import math
from pathlib import Path
import re
import signal
import threading
import time
from urllib.parse import urlsplit
import urllib.error
import urllib.request
import uuid


class BridgeError(Exception):
    pass


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *_args, **_kwargs):
        return None


def base_url(value, *, backend=False):
    parsed = urlsplit(value)
    schemes = {'https'} if backend else {'http', 'https'}
    if parsed.scheme not in schemes or not parsed.hostname or parsed.username or parsed.password or parsed.query or parsed.fragment or parsed.path not in ('', '/'):
        raise ValueError('Invalid bridge URL')
    return value.rstrip('/')


def open_request(request, timeout):
    return urllib.request.build_opener(NoRedirect()).open(request, timeout=timeout)


def body_json(value):
    return json.dumps(value, separators=(',', ':'), ensure_ascii=True).encode()


def read_response(response):
    raw = response.read(16385)
    if len(raw) > 16384:
        raise BridgeError('response_too_large')
    return raw


def v2_request_input(method, path, body):
    return b'arbor/2 request\n' + method.encode() + b'\n' + path.encode() + b'\n' + body


def v2_response_input(path, body):
    return b'arbor/2 response\n' + path.encode() + b'\n' + body


def unseal_uid(key, session, scan_id, sealed):
    """Inverse of the reader's sealUid: uid XOR HMAC(key, "arbor/2 uid\n<session>\n<scan>")."""
    if not isinstance(sealed, str) or not re.fullmatch('(?:[0-9a-f]{2}){0,32}', sealed):
        raise BridgeError('reader_uid_invalid')
    stream = hmac.new(key, f'arbor/2 uid\n{session}\n{scan_id}'.encode(), hashlib.sha256).digest()
    try:
        return bytes(a ^ b for a, b in zip(bytes.fromhex(sealed), stream)).decode('ascii')
    except UnicodeDecodeError as error:
        raise BridgeError('reader_uid_invalid') from error


class ReaderClient:
    def __init__(self, url, key, opener=open_request, *, require_protocol_2=False):
        self.url = base_url(url)
        if len(key) != 32:
            raise ValueError('Reader link key must contain 32 bytes')
        self.key, self.opener = key, opener
        self.session, self.counter, self.max_scan = None, 0, 0
        # Once the reader has answered with protocol 2, never accept a
        # protocol-1 reply from it again (no silent downgrade). Once every
        # reader runs 1.9+, set require_protocol_2 so that an attacker who
        # strips the protocol-2 headers cannot keep the link on protocol 1.
        self.require_protocol_2 = require_protocol_2
        self.protocol = 2 if require_protocol_2 else 1

    def mac(self, data):
        return hmac.new(self.key, data, hashlib.sha256).hexdigest()

    def request(self, path, value=None, *, raw_body=None, timeout=0.8):
        body = raw_body if raw_body is not None else None if value is None else body_json(value)
        method = 'GET' if body is None else 'POST'
        headers = {'Accept': 'application/json'}
        if body is not None:
            signed = body if raw_body is None else raw_body.split(b'\n', 1)[0]
            headers['Content-Type'] = 'application/json' if raw_body is None else 'application/octet-stream'
            headers['X-Arbor-Signature-V2'] = self.mac(v2_request_input(method, path, signed))
            if raw_body is None and self.protocol == 1 and not self.require_protocol_2:
                # Firmware before 1.9 only knows protocol 1; 1.9 ignores this
                # header whenever the protocol-2 one is present.
                headers['X-Arbor-Signature'] = self.mac(body)
        req = urllib.request.Request(self.url + path, data=body, headers=headers, method=method)
        try:
            with self.opener(req, timeout=timeout) as response:
                raw = read_response(response)
                v1 = response.headers.get('X-Arbor-Signature', '')
                v2 = response.headers.get('X-Arbor-Signature-V2', '')
        except urllib.error.HTTPError as error:
            # Signed refusals (stale counter, busy, bad image) carry a reason.
            raw = read_response(error)
            v1 = error.headers.get('X-Arbor-Signature', '')
            v2 = error.headers.get('X-Arbor-Signature-V2', '')
        if v2:
            if not hmac.compare_digest(self.mac(v2_response_input(path, raw)), v2):
                raise BridgeError('reader_signature_invalid')
            self.protocol = 2
        elif self.protocol == 2 or not hmac.compare_digest(self.mac(raw), v1):
            raise BridgeError('reader_signature_invalid')
        value = json.loads(raw)
        if not isinstance(value, dict):
            raise BridgeError('reader_response_invalid')
        return value

    def state(self):
        value = self.request('/api/controller/state')
        session = value.get('session')
        if value.get('type') != 'reader_state' or not isinstance(session, str) or not re.fullmatch('[0-9a-f]{8}', session):
            raise BridgeError('reader_state_invalid')
        for name in ('scan_id', 'last_counter', 'uptime_ms'):
            if type(value.get(name)) is not int or not 0 <= value[name] <= 0xffffffff:
                raise BridgeError('reader_state_invalid')
        if type(value.get('reader_ready')) is not bool or type(value.get('pending')) is not bool:
            raise BridgeError('reader_state_invalid')
        if 'uid_sealed' in value:
            value['uid'] = unseal_uid(self.key, session, value['scan_id'], value['uid_sealed'])
        elif self.protocol == 2:
            value['uid'] = ''  # A protocol-2 reader never sends the UID in clear.
        if self.session != session:
            self.session, self.counter, self.max_scan = session, value['last_counter'], value['scan_id']
        else:
            if value['scan_id'] < self.max_scan:
                raise BridgeError('reader_state_replayed')
            self.max_scan = value['scan_id']
            self.counter = max(self.counter, value['last_counter'])
        value['_received_at'] = time.monotonic()
        return value

    def command(self, state, value):
        if state['session'] != self.session or self.counter >= 0xffffffff:
            raise BridgeError('reader_session_changed')
        self.counter += 1
        message = {'session': self.session, 'counter': self.counter, **value}
        response = self.request('/api/controller/command', message)
        if response.get('error') == 'STALE_MESSAGE':
            # Another signed client (reader_admin.py) used this counter; the
            # next state read resynchronises from last_counter.
            raise BridgeError('reader_counter_stale')
        if response.get('type') != 'controller_ack' or response.get('session') != self.session or response.get('counter') != self.counter or type(response.get('accepted')) is not bool:
            raise BridgeError('reader_ack_invalid')
        return response['accepted']


class BackendClient:
    def __init__(self, url, reader_id, secret, opener=open_request):
        self.url = base_url(url, backend=True)
        if not re.fullmatch('[a-zA-Z0-9_-]{1,64}', reader_id) or len(secret) < 32:
            raise ValueError('Invalid backend reader credential')
        self.reader_id, self.secret, self.opener = reader_id, secret, opener

    def health(self):
        # Reachable HTTP health is not proof that this reader is authenticated.
        # The signed idle heartbeat also updates production's last_seen_at and
        # reads staff-controlled enrollment/disable mode, without inventing taps.
        event = str(uuid.uuid4())
        body = body_json({'action': 'heartbeat', 'eventId': event})
        stamp = str(int(time.time() * 1000))
        signature = hmac.new(self.secret.encode(), stamp.encode() + b'\n' + body, hashlib.sha256).hexdigest()
        request = urllib.request.Request(self.url + '/api/devices/decision', data=body, headers={
            'Content-Type': 'application/json', 'X-Reader-ID': self.reader_id,
            'X-Reader-Timestamp': stamp, 'X-Reader-Signature': signature}, method='POST')
        started = time.monotonic()
        with self.opener(request, timeout=1.8) as response:
            data = json.loads(read_response(response)).get('data', {})
        if (time.monotonic() - started >= 1.8 or data.get('eventId') != event
                or data.get('readerId') != self.reader_id or data.get('allowed') is not False
                or data.get('reason') != 'HEARTBEAT' or data.get('leaseSeconds') != 0
                or data.get('mode') not in ('access', 'enroll', 'disabled')):
            raise BridgeError('backend_heartbeat_invalid')
        return data['mode'] != 'disabled'

    def decide(self, uid):
        if not isinstance(uid, str) or not re.fullmatch('(?:[A-Fa-f0-9]{8}|[A-Fa-f0-9]{14}|[A-Fa-f0-9]{20})', re.sub('[: -]', '', uid)):
            raise BridgeError('invalid_uid')
        event = str(uuid.uuid4())
        body = body_json({'uid': uid, 'eventId': event, 'checkIn': True})
        stamp = str(int(time.time() * 1000))
        signature = hmac.new(self.secret.encode(), stamp.encode() + b'\n' + body, hashlib.sha256).hexdigest()
        request = urllib.request.Request(self.url + '/api/devices/decision', data=body, headers={
            'Content-Type': 'application/json', 'X-Reader-ID': self.reader_id,
            'X-Reader-Timestamp': stamp, 'X-Reader-Signature': signature}, method='POST')
        started = time.monotonic()
        with self.opener(request, timeout=1.8) as response:
            data = json.loads(read_response(response)).get('data', {})
        now = time.monotonic()
        if now - started >= 1.8 or data.get('eventId') != event or data.get('readerId') != self.reader_id or type(data.get('allowed')) is not bool:
            raise BridgeError('backend_decision_invalid')
        reason = data.get('reason', 'UNKNOWN')
        if not isinstance(reason, str) or len(reason) > 100:
            raise BridgeError('backend_reason_invalid')
        result = {'allowed': data['allowed'], 'reason': reason, 'eventId': event, 'decisionId': data.get('decisionId'), 'uidFingerprint': hashlib.sha256(re.sub('[: -]', '', uid).upper().encode()).hexdigest()}
        if result['allowed']:
            lease = data.get('leaseSeconds')
            if type(lease) not in (int, float) or not math.isfinite(lease) or not 0 < lease <= 5:
                raise BridgeError('backend_lease_invalid')
            expiry = datetime.fromisoformat(data['expiresAt'].replace('Z', '+00:00'))
            if expiry.tzinfo is None:
                raise BridgeError('backend_expiry_invalid')
            wall_remaining = (expiry - datetime.now(timezone.utc)).total_seconds()
            # Subtract the entire round trip conservatively, independent of clock skew.
            result['valid_until'] = min(started + lease, now + wall_remaining)
            if result['valid_until'] <= now:
                raise BridgeError('backend_decision_expired')
        return result


def decision_message(state, result, now=None):
    now = time.monotonic() if now is None else now
    message = {'type': 'access_decision', 'scan_id': state['scan_id'], 'decision': 'approved' if result['allowed'] else 'denied'}
    if result['allowed']:
        remaining_ms = int((result['valid_until'] - now) * 1000) - 50
        if remaining_ms <= 0:
            raise BridgeError('backend_decision_expired')
        elapsed_ms = max(0, int((now - state['_received_at']) * 1000))
        grant = min(2000, remaining_ms)
        message.update({'grant_ms': grant, 'valid_until_ms': (state['uptime_ms'] + elapsed_ms + grant) & 0xffffffff})
    return message


def reader_label(state):
    if state and state.get('reader_ready'):
        return 'Ready'
    if state and state.get('needs_power_cycle') is True:
        return 'Power-cycle needed'
    return 'Unavailable'


def write_status(path, reader_ok, backend_ok, reason, state=None, result=None):
    def item(label, detail, status):return {'label': label, 'detail': detail, 'state': status}
    device = state.get('device') if state and isinstance(state.get('device'), dict) else {}
    nfc_detail = 'PN7160 state from the reader' if device.get('board') == 'obsidian' else 'PN532 state from the ESP32'
    doc = {'updated_at': int(time.time()), 'readerHandlingEnabled': True, 'accessDecisionsEnabled': backend_ok and reader_ok and bool(state and state.get('reader_ready')),
           'esp32': item('Connected' if reader_ok else 'Unavailable', 'Authenticated Wi-Fi channel', 'ready' if reader_ok else 'error'),
           'reader': item(reader_label(state), nfc_detail, 'ready' if state and state.get('reader_ready') else 'error'),
           'cloud': item('Authorization ready' if backend_ok else 'Authorization unavailable', reason, 'ready' if backend_ok else 'error'),
           'backendReachable': backend_ok, 'reason': reason}
    if result:doc['last_decision'] = {key: result[key] for key in ('allowed','reason','eventId','decisionId','uidFingerprint') if key in result}
    if state:
        doc['readerDevice'] = {'version': state.get('version'), 'protocol': 2 if state.get('protocol_latched') else 1,
                               'fault': state.get('reader_fault'), 'ip': state.get('ip'), 'rssi': state.get('wifi_rssi'),
                               'hostname': device.get('hostname'), 'board': device.get('board'),
                               'resetReason': device.get('reset_reason'), 'bootCount': device.get('boot_count'),
                               'ota': device.get('ota')}
        if isinstance(device.get('obsidian'), dict):  # Power and antenna self-test details (obsidian board).
            doc['readerDevice']['obsidian'] = device['obsidian']
    target = Path(path);target.parent.mkdir(parents=True, exist_ok=True)
    temp = target.with_suffix('.tmp');temp.write_text(json.dumps(doc) + '\n');temp.replace(target)


def run(config, stop):
    reader = ReaderClient(config['reader_url'], bytes.fromhex(Path(config['reader_link_key_file']).read_text().strip()),
                          require_protocol_2=config.get('require_protocol_2') is True)
    secret_path = Path(config['backend_reader_secret_file'])
    backend = BackendClient(config['backend_url'], config['backend_reader_id'], secret_path.read_text().strip()) if secret_path.exists() else None
    future = None;identity = None;handled = None;last_session = None
    heartbeat_at = health_at = 0.0;backend_ok = False;reason = 'backend_credential_missing' if backend is None else 'starting'
    last_result = None;logged = None
    with ThreadPoolExecutor(max_workers=1) as executor:
        while not stop.is_set():
            state = None;reader_ok = False
            try:
                now = time.monotonic()
                if backend and now >= health_at:
                    try:
                        backend_ok = backend.health();reason = 'ready' if backend_ok else 'backend_unhealthy'
                    except Exception:
                        backend_ok = False;reason = 'backend_unavailable'
                    health_at = now + 10
                state = reader.state();reader_ok = True
                if state['session'] != last_session:
                    handled = None;last_session = state['session'];heartbeat_at = 0
                current = (state['session'], state['scan_id'])
                if now >= heartbeat_at:
                    reader.command(state, {'type': 'controller_status', 'ready': backend_ok and state['reader_ready']})
                    heartbeat_at = now + 1
                if future and future.done():
                    retry = False
                    try:
                        result = future.result()
                        if identity == current and state['pending'] and backend_ok:
                            accepted = reader.command(state, decision_message(state, result))
                            last_result = result;reason = result['reason'] if accepted else 'decision_not_accepted'
                    except BridgeError as error:
                        if error.args and error.args[0] == 'reader_counter_stale':
                            # reader_admin.py used this counter. Not a backend
                            # fault: resync on the next state read, then send
                            # the same decision again (it still has to be
                            # within its lease and match the waiting scan).
                            retry = True;reason = 'reader_counter_stale'
                        else:
                            backend_ok = False;reason = 'authorization_request_failed'
                            reader.command(state, {'type': 'controller_status', 'ready': False})
                    except Exception:
                        backend_ok = False;reason = 'authorization_request_failed'
                        reader.command(state, {'type': 'controller_status', 'ready': False})
                    if not retry:
                        future = None
                if backend and backend_ok and state['reader_ready'] and state['pending'] and current != handled and future is None:
                    handled = current;identity = current
                    future = executor.submit(backend.decide, state.get('uid'))
            except Exception as error:
                reason = error.args[0] if isinstance(error, BridgeError) else type(error).__name__
            write_status(config['status_file'], reader_ok, backend_ok, reason, state, last_result)
            summary = (reader_ok, backend_ok, reason)
            if summary != logged:
                print(json.dumps({'readerConnected': reader_ok, 'authorizationReady': backend_ok and reader_ok and bool(state and state.get('reader_ready')), 'reason': reason}), flush=True);logged = summary
            stop.wait(0.2)


def main():
    parser = argparse.ArgumentParser();parser.add_argument('--config', required=True);args = parser.parse_args()
    config = json.loads(Path(args.config).read_text());stop = threading.Event()
    for sig in (signal.SIGTERM, signal.SIGINT):signal.signal(sig, lambda *_: stop.set())
    run(config, stop)


if __name__ == '__main__':main()
