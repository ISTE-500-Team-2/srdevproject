"""move_gateway.py against a fake Pi in a temp folder. No systemd, network or real Pi."""
import contextlib
import importlib.util
import io
import json
import os
from pathlib import Path
import socket
import stat
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import urllib.error

# Runnable as `python3 -m unittest deploy/reader/test_move_gateway.py` from the repo root too.
sys.path.insert(0, str(Path(__file__).resolve().parent))
import move_gateway  # noqa: E402

OLD = 'https://collaboratory.webdev.gccis.rit.edu'
NEW = 'https://arbor.studio.example'
GATEWAY_SECRET = 'a1' * 32
READER_SECRET = 'b2' * 32
CONTROLLER_SECRET = 'c3' * 32
LINK_KEY = 'd4' * 32
NEW_SECRET = 'e5' * 32
SECRETS = [GATEWAY_SECRET, READER_SECRET, CONTROLLER_SECRET, LINK_KEY, NEW_SECRET]


def private(path, text, mode=0o600):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)
    path.chmod(mode)
    return path


class FakeSystemd:
    """Answers the systemctl --user calls move_gateway makes; records the rest."""

    def __init__(self, units):
        self.units, self.calls = units, []

    def __call__(self, *args, timeout=120):
        self.calls.append(args)
        out, code = '', 0
        if args[0] == 'list-units':
            out = ''.join(f'{name} loaded {"active running" if unit["active"] else "inactive dead"} ARBOR\n'
                          for name, unit in self.units.items())
        elif args[0] == 'list-unit-files':
            out = ''.join(f'{name} enabled enabled\n' for name in self.units)
        elif args[0] == 'show':
            unit = self.units[args[-1]]
            out = (f'ExecStart={{ path={unit["argv"][0]} ; argv[]={" ".join(unit["argv"])} ; ignore_errors=no ; '
                   f'start_time=[n/a] ; stop_time=[n/a] ; pid=0 ; code=(null) ; status=0/0 }}\n'
                   f'FragmentPath={unit.get("fragment", "")}\nActiveState={"active" if unit["active"] else "inactive"}\n'
                   f'WorkingDirectory={unit.get("workdir", "")}\n')
        elif args[0] == 'is-active':
            out = 'active\n'
        return subprocess.CompletedProcess(args, code, out, '')

    def changed(self):
        return [c for c in self.calls if c[0] in ('stop', 'start', 'restart', 'try-restart')]


class FakeGateway:
    error = None
    def __init__(self, url, gateway_id, secret):
        assert secret == GATEWAY_SECRET or len(secret) == 64
        self.url = url
    def poll(self, devices, updates):
        if FakeGateway.error: raise FakeGateway.error
        return []


class FakeReader:
    errors = {}
    def __init__(self, url, reader_id, secret, opener=None):
        self.reader_id = reader_id
    def status(self):
        if self.reader_id in FakeReader.errors: raise FakeReader.errors[self.reader_id]
        return {'mode': 'access', 'enrollmentExpiresAt': None}


class Pi:
    """A fake Orange Pi home: host config, three profiles, big-reader controller, legacy config."""

    def __init__(self, home):
        self.home = home
        setup = home / 'arbor-reader-setup-20261030'
        self.profiles = setup / 'profiles'
        self.key = private(setup / 'gateway.key', GATEWAY_SECRET + '\n')
        self.legacy = private(home / 'arbor-reader-ingest/direct-controller.json', json.dumps({
            'backend_url': OLD, 'backend_reader_id': 'c3-direct', 'backend_reader_secret_file': str(home / 'arbor-reader-ingest/backend.secret'),
            'reader_link_key_file': str(home / 'arbor-reader-ingest/reader-link.key'), 'tls_cert': '/x.crt'}))
        private(home / 'arbor-reader-ingest/backend.secret', READER_SECRET)
        self.host = private(setup / 'private-host.json', json.dumps({
            'backend_url': OLD, 'gateway_id': 'orange-pi-01', 'gateway_secret_file': str(self.key),
            'state_dir': str(setup / 'state'), 'profiles': str(self.profiles), 'tls_cert': '/x.crt', 'tls_key': '/x.key',
            'port': 18443, 'legacy_config': str(self.legacy)}, indent=2) + '\n')
        self.active = private(self.profiles / ('usb-' + 'a' * 24 + '.json'), json.dumps({
            'deviceId': 'usb-' + 'a' * 24, 'jobId': 'legacy-adopted', 'readerId': 'c3-direct', 'readerSecret': READER_SECRET,
            'linkKey': LINK_KEY, 'backendUrl': OLD, 'activated': True}))
        self.pending = private(self.profiles / ('usb-' + 'b' * 24 + '.json'), json.dumps({
            'deviceId': 'usb-' + 'b' * 24, 'jobId': 'j', 'readerId': 'mini-2', 'readerSecret': READER_SECRET,
            'linkKey': LINK_KEY, 'backendUrl': OLD, 'activated': False}))
        self.stale = private(self.profiles / ('usb-' + 'c' * 24 + '.json'), json.dumps({
            'deviceId': 'usb-' + 'c' * 24, 'readerId': 'old-dev', 'readerSecret': READER_SECRET,
            'linkKey': LINK_KEY, 'backendUrl': 'https://dev.example', 'activated': True}))
        demo = home / 'arbor-class-demo-20261027'
        private(demo / 'prod-backend.secret', CONTROLLER_SECRET + '\n')
        private(demo / 'classic-reader-link.key', LINK_KEY)
        self.controller = private(demo / 'controller.json', json.dumps({
            'reader_url': 'http://nfc-reader.device.rit.edu', 'reader_link_key_file': str(demo / 'classic-reader-link.key'),
            'backend_url': OLD, 'backend_reader_id': 'arbor-pi-01-prod',
            'backend_reader_secret_file': str(demo / 'prod-backend.secret'), 'status_file': str(demo / 'status.json')}, indent=2) + '\n', 0o640)
        # Not ours to change, but worth a person's look:
        self.stray = private(home / 'reader-watch/watch.env', f'BACKEND={OLD}/api\n')
        private(setup / 'venv/pyvenv.cfg', 'home = /usr/bin\n')
        private(setup / 'venv/lib/site.py', OLD)
        private(setup / 'code/setup-host.example.json', OLD)
        units = home / '.config/systemd/user'
        python = str(setup / 'venv/bin/python')
        fragment = private(units / 'arbor-reader-network.service',
                           f'[Service]\nExecStart="{python}" "{setup}/code/setup_gateway.py" --config "{self.host}"\n', 0o644)
        self.systemd = FakeSystemd({
            'arbor-reader-network.service': {'argv': [python, f'{setup}/code/setup_gateway.py', '--config', str(self.host)],
                                             'active': True, 'fragment': str(fragment)},
            'arbor-reader-setup.service': {'argv': [python, f'{setup}/code/setup_agent.py', f'--config={self.host}'], 'active': True},
            'arbor-classic-demo-wifi.service': {'argv': ['/usr/bin/python3', str(demo / 'wifi_controller.py'), '--config', 'controller.json'],
                                                'active': True, 'workdir': str(demo)},
            'arbor-reader-watch.service': {'argv': ['/usr/bin/python3', str(home / 'reader-watch/reader_watch.py')], 'active': True},
            'arbor-c3-direct.service': {'argv': ['/usr/bin/python3', '/opt/old/direct.py', '--config', str(self.legacy)], 'active': False},
        })


class MoveGatewayTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.home = Path(self.directory.name).resolve()
        self.pi = Pi(self.home)
        FakeGateway.error, FakeReader.errors = None, {}
        for patcher in (patch.dict(os.environ, {'HOME': str(self.home)}),
                        patch.object(move_gateway, 'systemctl', self.pi.systemd),
                        patch.object(move_gateway, 'system_roots', lambda: []),
                        patch.object(move_gateway, 'clients', lambda: (FakeGateway, FakeReader)),
                        patch.object(move_gateway.os, 'geteuid', lambda: 1000)):
            patcher.start()
            self.addCleanup(patcher.stop)
        self.addCleanup(self.directory.cleanup)

    def run_tool(self, *argv):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = move_gateway.main(list(argv))
        for secret in SECRETS:
            self.assertNotIn(secret, out.getvalue() + err.getvalue())
        return code, out.getvalue(), err.getvalue()

    def snapshot(self):
        return {p: (p.read_bytes(), p.stat().st_mode) for p in self.home.rglob('*') if p.is_file()}

    def test_check_skips_a_stopped_disabled_controller_so_it_cannot_block_the_move(self):
        found = move_gateway.discover()
        targets = move_gateway.check_targets(found, NEW)
        skipped = [t for t in targets if t[0] == 'skipped']
        self.assertEqual([t[1] for t in skipped], [f'controller {self.pi.legacy}'])
        self.assertNotIn('c3-direct', [t[3] for t in targets if t[0] == 'reader' and 'legacy' in t[1]])

    def test_check_skips_switched_off_setup_services_and_their_profiles_for_a_big_reader_only_site(self):
        for name in ('arbor-reader-network.service', 'arbor-reader-setup.service'):
            self.pi.systemd.units[name]['active'] = False
        targets = move_gateway.check_targets(move_gateway.discover(), NEW)
        self.assertEqual([t[1] for t in targets if t[0] == 'skipped'],
                         [f'gateway orange-pi-01 ({self.pi.host})', f'controller {self.pi.legacy}'])
        self.assertEqual([t[3] for t in targets if t[0] != 'skipped'], ['arbor-pi-01-prod'])
        FakeGateway.error = AssertionError('a switched-off gateway must not be polled')
        code, out, _ = self.run_tool('check', '--to', NEW)
        self.assertEqual(code, 0, out)
        self.assertIn('reader arbor-pi-01-prod', out)

    def test_check_suggests_the_setup_services_python_even_when_a_plain_python_unit_comes_first(self):
        units = self.pi.systemd.units
        self.pi.systemd.units = {'arbor-c3-direct.service': units.pop('arbor-c3-direct.service'), **units}
        found = move_gateway.discover()
        self.assertEqual(found.pythons[0], str(self.home / 'arbor-reader-setup-20261030/venv/bin/python'))

    def test_discovery_reads_units_fragments_profiles_and_legacy_config(self):
        found = move_gateway.discover()
        kinds = {f.path: f.kind for f in found.files}
        self.assertEqual(kinds[self.pi.host], 'host')
        self.assertEqual(kinds[self.pi.controller], 'controller')  # relative --config resolved against WorkingDirectory
        self.assertEqual(kinds[self.pi.legacy], 'controller')
        for profile in (self.pi.active, self.pi.pending, self.pi.stale):
            self.assertEqual(kinds[profile], 'profile')
        host = next(f for f in found.files if f.path == self.pi.host)
        self.assertEqual(host.units, {'arbor-reader-network.service', 'arbor-reader-setup.service'})
        self.assertEqual(next(f for f in found.files if f.path == self.pi.active).units, host.units)
        self.assertFalse(found.active['arbor-c3-direct.service'])
        self.assertEqual(found.problems, [])

    def test_extra_config_without_units(self):
        found = move_gateway.discover([str(self.pi.controller)], use_units=False)
        self.assertEqual([f.path for f in found.files], [self.pi.controller])

    def test_plan_lists_changes_and_strays_and_writes_nothing(self):
        before = self.snapshot()
        code, out, _ = self.run_tool('plan', '--to', NEW + '/')
        self.assertEqual(code, 0)
        self.assertEqual(self.snapshot(), before)
        self.assertIn(f'backend_url: {OLD} -> {NEW}', out)
        self.assertIn(f'backendUrl: {OLD} -> {NEW}', out)
        self.assertIn('left alone: points at https://dev.example', out)
        self.assertIn('reader_url stays http://nfc-reader.device.rit.edu', out)
        self.assertIn('Services apply would restart: arbor-classic-demo-wifi.service, arbor-reader-network.service, '
                      'arbor-reader-setup.service', out)
        self.assertIn(f'{self.pi.stray}  (mentions collaboratory.webdev.gccis.rit.edu)', out)
        self.assertNotIn('site.py', out)                    # virtualenvs are skipped
        self.assertNotIn('setup-host.example.json', out)    # examples are not live config
        self.assertEqual(self.pi.systemd.changed(), [])

    def test_plan_json(self):
        code, out, _ = self.run_tool('plan', '--to', NEW, '--json', '--reader-url', f'{self.pi.controller}=http://10.0.0.5')
        self.assertEqual(code, 0)
        plan = json.loads(out)
        self.assertEqual(plan['from'], [OLD])
        files = {item['path']: item for item in plan['files']}
        self.assertEqual(files[str(self.pi.controller)]['changes'], [
            {'field': 'backend_url', 'old': OLD, 'new': NEW},
            {'field': 'reader_url', 'old': 'http://nfc-reader.device.rit.edu', 'new': 'http://10.0.0.5'}])
        self.assertEqual(files[str(self.pi.stale)]['changes'], [])
        self.assertEqual(plan['checkByHand'], [{'path': str(self.pi.stray), 'mentions': ['collaboratory.webdev.gccis.rit.edu']}])

    def test_refuses_non_https_target_and_root(self):
        for bad in ('http://arbor.studio.example', 'https://arbor.studio.example/app', 'https://user:pw@x.example'):
            code, _, err = self.run_tool('plan', '--to', bad)
            self.assertEqual(code, 1)
            self.assertIn('Refusing', err)
        with patch.object(move_gateway.os, 'geteuid', lambda: 0):
            code, _, err = self.run_tool('plan', '--to', NEW)
        self.assertEqual(code, 3)
        self.assertIn('not root', err)

    def test_apply_moves_everything_keeps_permissions_backs_up_and_restarts_running_units(self):
        originals = {p: (p.read_text(), p.stat().st_mode & 0o777) for p in
                     (self.pi.host, self.pi.active, self.pi.pending, self.pi.controller, self.pi.legacy)}
        stale = self.pi.stale.read_bytes()
        code, out, err = self.run_tool('apply', '--to', NEW, '--reader-url', f'{self.pi.controller}=http://nfc-reader.studio.lan')
        self.assertEqual(code, 0, out + err)
        host = json.loads(self.pi.host.read_text())
        self.assertEqual(host['backend_url'], NEW)
        self.assertEqual(host['gateway_id'], 'orange-pi-01')
        self.assertTrue(self.pi.host.read_text().startswith('{\n  "backend_url"'))  # stays pretty-printed
        for profile in (self.pi.active, self.pi.pending):
            data = json.loads(profile.read_text())
            self.assertEqual((data['backendUrl'], data['readerSecret'], data['linkKey']), (NEW, READER_SECRET, LINK_KEY))
        self.assertEqual(self.pi.stale.read_bytes(), stale)
        controller = json.loads(self.pi.controller.read_text())
        self.assertEqual((controller['backend_url'], controller['reader_url']), (NEW, 'http://nfc-reader.studio.lan'))
        self.assertEqual(json.loads(self.pi.legacy.read_text())['backend_url'], NEW)
        for path, (text, mode) in originals.items():
            self.assertEqual(path.stat().st_mode & 0o777, 0o600)  # owner-only, the 0640 controller tightened
            backups = list(path.parent.glob(path.name + '.before-move-*'))
            self.assertEqual(len(backups), 1)
            self.assertEqual(backups[0].read_text(), text)
            self.assertEqual(backups[0].stat().st_mode & 0o777, 0o600)
        self.assertEqual(list(self.home.rglob('*.tmp')), [])
        running = ('arbor-classic-demo-wifi.service', 'arbor-reader-network.service', 'arbor-reader-setup.service')
        self.assertEqual(self.pi.systemd.changed(), [('stop', *running), ('start', *running)])
        # Gateway, both profiles (the adopted one's legacy config is the same reader) and the big reader.
        self.assertIn('All 4 checks passed (1 skipped).', out)
        # Setup never finished, but the gateway's listener loads it anyway, so it's checked and named.
        self.assertIn('reader mini-2 (profile usb-' + 'b' * 24 + '.json, setup not finished)', out)
        self.assertNotIn('old-dev', out)   # on another site; the gateway ignores it

    def test_second_apply_changes_nothing(self):
        self.assertEqual(self.run_tool('apply', '--to', NEW)[0], 0)
        before, calls = self.snapshot(), len(self.pi.systemd.changed())
        code, out, _ = self.run_tool('apply', '--to', NEW)
        self.assertEqual(code, 0)
        self.assertIn(f'Nothing to change: every config already points at {NEW}.', out)
        self.assertEqual(self.snapshot(), before)
        self.assertEqual(len(self.pi.systemd.changed()), calls)

    def test_check_retries_when_it_collides_with_the_setup_service_poll(self):
        calls = []
        def poll(self, devices, updates):
            calls.append(1)
            if len(calls) == 1:
                raise urllib.error.HTTPError(NEW, 409, 'Conflict', {}, None)
            return []
        with patch.object(FakeGateway, 'poll', poll), patch.object(move_gateway.time, 'sleep'):
            code, out, _ = self.run_tool('check', '--to', NEW)
        self.assertEqual(code, 0, out)
        self.assertEqual(len(calls), 2)
        self.assertIn('ok      gateway orange-pi-01', out)

    def test_check_reports_a_lasting_409_as_a_clock_problem(self):
        FakeGateway.error = urllib.error.HTTPError(NEW, 409, 'Conflict', {}, None)
        with patch.object(move_gateway.time, 'sleep'):
            code, out, _ = self.run_tool('check', '--to', NEW)
        self.assertNotEqual(code, 0)
        self.assertIn('timedatectl', out)

    def test_apply_refuses_before_changing_anything_when_new_site_rejects(self):
        before = self.snapshot()
        FakeGateway.error = urllib.error.HTTPError(NEW, 401, 'Unauthorized', {}, None)
        code, out, err = self.run_tool('apply', '--to', NEW)
        self.assertEqual(code, 3)
        self.assertIn('ACCESS_SETUP_GATEWAYS_JSON', out)
        self.assertIn('Nothing changed', err)
        self.assertEqual(self.snapshot(), before)
        self.assertEqual(self.pi.systemd.changed(), [])

    def test_check_classifies_ok_unknown_reader_and_unreachable(self):
        FakeReader.errors = {
            'arbor-pi-01-prod': urllib.error.HTTPError(NEW, 401, 'Unauthorized', {}, None),
            'c3-direct': urllib.error.URLError(socket.gaierror(-2, 'Name or service not known'))}
        code, out, _ = self.run_tool('check', '--to', NEW)
        self.assertEqual(code, 1)
        lines = out.splitlines()
        self.assertTrue(any(l.startswith('ok      gateway orange-pi-01') for l in lines), out)
        self.assertTrue(any(l.startswith('FAILED  reader arbor-pi-01-prod') and "website refused this reader's ID or secret" in l for l in lines), out)
        self.assertTrue(any(l.startswith('FAILED  reader c3-direct') and "can't reach the site (Name or service not known)" in l for l in lines), out)
        self.assertIn('2 of 4 checks failed (1 skipped).', out)
        FakeReader.errors = {}
        code, out, _ = self.run_tool('check', '--json')
        self.assertEqual(code, 0)
        result = json.loads(out)
        self.assertTrue(result['ok'])
        self.assertEqual({r['url'] for r in result['checks']}, {OLD})

    def test_check_gateway_rejection_names_the_setting(self):
        FakeGateway.error = urllib.error.HTTPError(NEW, 403, 'Forbidden', {}, None)
        code, out, _ = self.run_tool('check')
        self.assertEqual(code, 1)
        self.assertIn("FAILED  gateway orange-pi-01", out)
        self.assertIn("add the gateway entry to the site's ACCESS_SETUP_GATEWAYS_JSON", out)

    @unittest.skipUnless(importlib.util.find_spec('serial'), 'setup_agent needs pyserial (the setup virtualenv)')
    def test_check_with_real_clients_signs_and_never_prints_secrets(self):
        import access_client, setup_agent
        def respond(_director, request, *args, **kwargs):
            body = json.loads(request.data)
            if request.get_header('X-gateway-id'):
                class Reply(io.BytesIO):
                    def __enter__(self): return self
                    def __exit__(self, *_): pass
                return Reply(json.dumps({'data': {'eventId': body['eventId'], 'gatewayId': 'orange-pi-01', 'jobs': []}}).encode())
            raise urllib.error.HTTPError(request.full_url, 401, 'Unauthorized', {}, None)
        with patch.object(move_gateway, 'clients', lambda: (setup_agent.GatewayClient, access_client.AccessClient)), \
                patch('urllib.request.OpenerDirector.open', respond):
            code, out, _ = self.run_tool('check', '--to', NEW)
        self.assertEqual(code, 1)
        self.assertIn('ok      gateway orange-pi-01', out)
        self.assertIn("website refused this reader's ID or secret", out)

    def test_gateway_key_writes_owner_only_entry_and_secret(self):
        out_file = self.home / 'gateway-entry.json'
        code, out, _ = self.run_tool('gateway-key', '--out', str(out_file), '--name', 'Studio front desk Pi')
        self.assertEqual(code, 0)
        entry = json.loads(out_file.read_text())
        self.assertEqual(len(out_file.read_text().splitlines()), 1)
        self.assertEqual([sorted(e) for e in entry], [['id', 'name', 'secret']])
        self.assertEqual((entry[0]['id'], entry[0]['name']), ('orange-pi-01', 'Studio front desk Pi'))
        new_secret = entry[0]['secret']
        self.assertRegex(new_secret, '^[0-9a-f]{64}$')
        self.assertEqual(self.pi.key.read_text(), new_secret + '\n')
        for path in (out_file, self.pi.key):
            self.assertEqual(stat.S_IMODE(path.stat().st_mode), 0o600)
        backups = list(self.pi.key.parent.glob('gateway.key.before-move-*'))
        self.assertEqual([b.read_text() for b in backups], [GATEWAY_SECRET + '\n'])
        self.assertEqual(stat.S_IMODE(backups[0].stat().st_mode), 0o600)
        self.assertNotIn(new_secret, out)
        self.assertIn(str(out_file), out)
        self.assertIn('npm run aws -- secret ACCESS_SETUP_GATEWAYS_JSON < gateway-entry.json', out)
        self.assertEqual(self.pi.systemd.changed(), [])
        # Never overwrites an existing entry file.
        self.assertEqual(self.run_tool('gateway-key', '--out', str(out_file))[0], 1)
        self.assertEqual(self.pi.key.read_text(), new_secret + '\n')

    def test_unreadable_referenced_config_blocks_apply(self):
        self.pi.systemd.units['arbor-extra.service'] = {'argv': ['/usr/bin/python3', 'x.py', '--config', str(self.home / 'missing.json')], 'active': True}
        before = self.snapshot()
        code, _, err = self.run_tool('apply', '--to', NEW)
        self.assertEqual(code, 3)
        self.assertIn('missing.json', err)
        self.assertEqual(self.snapshot(), before)


    # ------------------------------------------------ reader (fresh database on the new site)

    def secret_file(self, text=NEW_SECRET + '\n', name='new-reader.secret'):
        return private(self.home / name, text)

    def test_reader_puts_new_id_and_secret_into_a_profile(self):
        before = self.pi.active.read_text()
        code, out, err = self.run_tool('reader', '--config', str(self.pi.active), '--id', 'studio-mini-1',
                                       '--secret-file', str(self.secret_file()))
        self.assertEqual(code, 0, out + err)
        data = json.loads(self.pi.active.read_text())
        self.assertEqual((data['readerId'], data['readerSecret']), ('studio-mini-1', NEW_SECRET))
        self.assertEqual((data['linkKey'], data['backendUrl'], data['deviceId']), (LINK_KEY, OLD, 'usb-' + 'a' * 24))
        self.assertEqual(stat.S_IMODE(self.pi.active.stat().st_mode), 0o600)
        self.assertEqual(sorted(p.name for p in self.pi.profiles.glob('*.json')),
                         sorted(p.name for p in (self.pi.active, self.pi.pending, self.pi.stale)))
        backups = list(self.pi.profiles.glob(self.pi.active.name + '.before-move-*'))
        self.assertEqual([b.read_text() for b in backups], [before])
        self.assertEqual(stat.S_IMODE(backups[0].stat().st_mode), 0o600)
        running = ('arbor-reader-network.service', 'arbor-reader-setup.service')
        self.assertEqual(self.pi.systemd.changed(), [('stop', *running), ('start', *running)])
        self.assertIn('readerId c3-direct -> studio-mini-1', out)
        self.assertIn(f'rm -- {self.home / "new-reader.secret"}', out)

    def test_reader_updates_a_controller_and_its_secret_file(self):
        controller = json.loads(self.pi.controller.read_text())
        secret_path = Path(controller['backend_reader_secret_file'])
        code, out, err = self.run_tool('reader', '--config', str(self.pi.controller), '--id', 'studio-big-1',
                                       '--secret-file', str(self.secret_file()), '--to', NEW)
        self.assertEqual(code, 0, out + err)
        updated = json.loads(self.pi.controller.read_text())
        self.assertEqual(updated['backend_reader_id'], 'studio-big-1')
        self.assertEqual({k: v for k, v in updated.items() if k != 'backend_reader_id'},
                         {k: v for k, v in controller.items() if k != 'backend_reader_id'})
        self.assertEqual(secret_path.read_text(), NEW_SECRET + '\n')
        for path, old in ((secret_path, CONTROLLER_SECRET + '\n'), (self.pi.controller, None)):
            self.assertEqual(stat.S_IMODE(path.stat().st_mode), 0o600)
            backups = list(path.parent.glob(path.name + '.before-move-*'))
            self.assertEqual(len(backups), 1)
            self.assertEqual(stat.S_IMODE(backups[0].stat().st_mode), 0o600)
            if old:
                self.assertEqual(backups[0].read_text(), old)
        self.assertEqual(self.pi.systemd.changed(), [('stop', 'arbor-classic-demo-wifi.service'),
                                                     ('start', 'arbor-classic-demo-wifi.service')])
        self.assertIn(f'ok      reader studio-big-1 ({self.pi.controller}) at {NEW}: ok', out)
        self.assertIn(f'{secret_path}: reader secret replaced', out)

    def test_reader_precheck_refusal_changes_nothing(self):
        FakeReader.errors = {'studio-big-1': urllib.error.HTTPError(NEW, 401, 'Unauthorized', {}, None)}
        secret = self.secret_file()
        before = self.snapshot()
        code, out, err = self.run_tool('reader', '--config', str(self.pi.controller), '--id', 'studio-big-1',
                                       '--secret-file', str(secret), '--to', NEW)
        self.assertEqual(code, 3)
        self.assertIn("website refused this reader's ID or secret", out)
        self.assertIn('Nothing changed', err)
        self.assertEqual(self.snapshot(), before)
        self.assertEqual(self.pi.systemd.changed(), [])
        # --skip-precheck writes anyway; the check afterwards still reports the problem.
        code, out, _ = self.run_tool('reader', '--config', str(self.pi.controller), '--id', 'studio-big-1',
                                     '--secret-file', str(self.secret_file()), '--to', NEW, '--skip-precheck')
        self.assertEqual(code, 3)
        self.assertEqual(json.loads(self.pi.controller.read_text())['backend_reader_id'], 'studio-big-1')

    def test_reader_refuses_bad_input_without_writing(self):
        good = self.secret_file()
        renamed = private(self.pi.profiles / 'copy.json', self.pi.active.read_text())
        cases = [
            (self.pi.active, 'studio-1', self.secret_file(NEW_SECRET.upper(), 'upper.secret')),  # not lowercase hex
            (self.pi.active, 'studio-1', self.secret_file(NEW_SECRET[:-2], 'short.secret')),
            (self.pi.active, 'studio-1', self.secret_file(NEW_SECRET + '\n' + NEW_SECRET, 'two.secret')),
            (self.pi.active, 'bad id!', good),
            (renamed, 'studio-1', good),        # the gateway would not load a profile with this name
            (self.pi.host, 'studio-1', good),   # not a reader config
        ]
        before = self.snapshot()
        for config, reader_id, secret in cases:
            code, _, err = self.run_tool('reader', '--config', str(config), '--id', reader_id, '--secret-file', str(secret))
            self.assertEqual(code, 1, f'{config.name} {reader_id} {secret.name}: {err}')
        self.assertEqual(self.snapshot(), before)
        self.assertEqual(self.pi.systemd.changed(), [])

    def test_gateway_key_says_to_restart_the_setup_service_or_does_it(self):
        code, out, _ = self.run_tool('gateway-key', '--out', str(self.home / 'one.json'))
        self.assertEqual(code, 0)
        self.assertIn(f'arbor-reader-setup.service still uses the old key until it restarts. The host config points at {OLD}', out)
        self.assertIn('restart it now: systemctl --user restart arbor-reader-setup.service', out)
        self.assertEqual(self.pi.systemd.changed(), [])
        code, out, _ = self.run_tool('gateway-key', '--out', str(self.home / 'two.json'), '--restart')
        self.assertEqual(code, 0)
        self.assertEqual(self.pi.systemd.changed(), [('restart', 'arbor-reader-setup.service')])  # not the TLS gateway
        self.assertIn('Restarted arbor-reader-setup.service so it uses the new key.', out)

if __name__ == '__main__':
    unittest.main()
