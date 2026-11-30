#!/usr/bin/env python3
"""Move the Orange Pi reader gateway from one ARBOR website to another.

  plan --to URL         show every config field that would change; writes nothing
  apply --to URL        back up and rewrite those fields, restart the services that
                        use them, then check
  check [--to URL]      one signed gateway poll and one signed heartbeat per reader
  gateway-key --out F   new gateway secret, plus the ACCESS_SETUP_GATEWAYS_JSON
                        value the new website needs
  reader --config P --id ID --secret-file F
                        put a reader ID and secret the website issued into one
                        reader profile or big-reader controller config

Configs are found from the user's arbor-* systemd units (their --config
argument); --config adds more. Every reader profile moves together with its host
config, because setup_gateway.Profiles ignores a profile whose backendUrl differs
from the host's backend_url. Secrets are read only to sign requests and are never
printed. Exit codes: 0 done, 1 failed, 3 a person must act (the message says what).
"""
from __future__ import annotations
import argparse
from dataclasses import dataclass, field
from datetime import datetime, timezone
import json
import os
from pathlib import Path
import re
import secrets
import shlex
import socket
import ssl
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
from urllib.parse import urlsplit

DONE, FAILED, PERSON = 0, 1, 3
# Folders that hold code, caches or history rather than live configuration.
SKIP_DIRS = {'.git', '.cache', '.local', '.npm', '.cargo', '.rustup', '.ssh', '.mozilla', '.vscode-server',
             '.pyenv', 'node_modules', '__pycache__', 'site-packages', 'venv', '.venv', 'snap'}
MAX_SCAN_BYTES = 1 << 20
MAX_SCAN_FILES = 20000
KIND_LABEL = {'host': 'host config', 'profile': 'reader profile', 'controller': 'big-reader controller config'}


class Stop(Exception):
    def __init__(self, code, message):
        super().__init__(message)
        self.code = code


@dataclass
class Found:
    path: Path
    kind: str                      # host, profile or controller
    data: dict
    text: str
    units: set = field(default_factory=set)
    via: str = ''                  # why it was picked up, when not from a unit
    host: 'Found | None' = None    # a profile's host config


@dataclass
class Discovery:
    files: list = field(default_factory=list)
    problems: list = field(default_factory=list)    # (path, reason): referenced but unusable
    other_dirs: set = field(default_factory=set)    # folders of configs this tool doesn't manage
    active: dict = field(default_factory=dict)      # unit -> running?
    enabled: dict = field(default_factory=dict)     # unit -> starts at boot?
    pythons: list = field(default_factory=list)     # interpreters the units run, for check's imports
    scripts: dict = field(default_factory=dict)     # unit -> file names on its command lines


# ---------------------------------------------------------------- systemd

def systemctl(*args, timeout=120):
    try:
        return subprocess.run(['systemctl', '--user', *args], capture_output=True, text=True, timeout=timeout)
    except (OSError, subprocess.SubprocessError):
        return subprocess.CompletedProcess(args, 1, '', '')


def unit_names():
    names = set()
    for args in (('list-units', 'arbor-*', '--all'), ('list-unit-files', 'arbor-*')):
        for line in systemctl(*args, '--plain', '--no-legend', '--no-pager').stdout.splitlines():
            for token in line.split()[:2]:  # list-units can prefix a status bullet
                if re.fullmatch(r'arbor-[\w.@-]+\.service', token) and not token.endswith('@.service'):
                    names.add(token)
                    break
    return sorted(names)


def exec_lines(name):
    """Each ExecStart argv of a unit, from systemctl show and from its unit file."""
    out = systemctl('show', '-p', 'ExecStart', '-p', 'FragmentPath', '-p', 'ActiveState',
                    '-p', 'WorkingDirectory', '--no-pager', name).stdout
    props, argvs = {}, []
    for line in out.splitlines():
        key, _, value = line.partition('=')
        if key == 'ExecStart':
            argvs += [text.split() for text in re.findall(r'argv\[\]=(.*?) ;', value)]
        else:
            props.setdefault(key, value)
    fragment = props.get('FragmentPath', '')
    if fragment:
        try:
            for line in Path(fragment).read_text().splitlines():
                if line.startswith('ExecStart='):
                    try:
                        argvs.append(shlex.split(line[len('ExecStart='):].lstrip('-@:+!')))
                    except ValueError:
                        pass
        except OSError:
            pass
    return argvs, props.get('ActiveState') in ('active', 'activating', 'reloading'), props.get('WorkingDirectory', '')


def config_args(argv):
    for i, token in enumerate(argv):
        if token == '--config' and i + 1 < len(argv):
            yield argv[i + 1]
        elif token.startswith('--config='):
            yield token.split('=', 1)[1]


# ---------------------------------------------------------------- discovery

def load_json(path):
    text = path.read_text()
    data = json.loads(text)
    if not isinstance(data, dict):
        raise ValueError('not a JSON object')
    return data, text


def discover(extra=(), use_units=True):
    found = Discovery()
    refs = []  # (path, unit or None)
    if use_units:
        for name in unit_names():
            argvs, active, workdir = exec_lines(name)
            found.active[name] = active
            found.enabled[name] = systemctl('is-enabled', name).stdout.strip() == 'enabled'
            for argv in argvs:
                found.scripts.setdefault(name, set()).update(Path(a).name for a in argv)
                configs = list(config_args(argv))
                if configs and argv and 'python' in Path(argv[0]).name and argv[0] not in found.pythons:
                    # The setup services' interpreter has the modules check needs (pyserial); list it first.
                    setup = any(Path(a).name in ('setup_agent.py', 'setup_gateway.py') for a in argv[1:])
                    found.pythons.insert(0, argv[0]) if setup else found.pythons.append(argv[0])
                for value in configs:
                    path = Path(value).expanduser()
                    if not path.is_absolute():
                        path = Path(workdir or Path.home()) / path
                    refs.append((path, name))
    refs += [(Path(value).expanduser().absolute(), None) for value in extra]
    by_path = {}
    for path, unit in refs:
        path = path.resolve()
        if path in by_path:
            if unit:
                by_path[path].units.add(unit)
            continue
        try:
            data, text = load_json(path)
        except (OSError, ValueError) as error:
            reason = error.strerror if isinstance(error, OSError) and error.strerror else 'not readable JSON'
            if (path, reason) not in found.problems:
                found.problems.append((path, reason))
            continue
        kind = 'host' if 'profiles' in data and 'gateway_id' in data else 'controller' if 'backend_reader_id' in data else None
        if not kind:
            found.other_dirs.add(path.parent)
            continue
        item = Found(path, kind, data, text, {unit} if unit else set(), '' if unit else '--config')
        by_path[path] = item
        found.files.append(item)
    for host in [f for f in found.files if f.kind == 'host']:
        legacy = host.data.get('legacy_config')
        if isinstance(legacy, str) and legacy:
            path = Path(legacy).resolve()
            if path not in by_path and path.is_file():
                try:
                    data, text = load_json(path)
                    if 'backend_reader_id' in data:
                        item = Found(path, 'controller', data, text, via='legacy_config of ' + str(host.path))
                        by_path[path] = item
                        found.files.append(item)
                except (OSError, ValueError):
                    found.problems.append((path, 'legacy_config is not readable JSON'))
        folder = Path(str(host.data.get('profiles', '')))
        if not folder.is_absolute() or not folder.is_dir():
            found.problems.append((host.path, 'its profiles folder is missing'))
            continue
        for path in sorted(folder.glob('*.json')):
            if path.is_symlink() or path.resolve() in by_path:
                continue
            try:
                data, text = load_json(path)
            except (OSError, ValueError):
                found.problems.append((path, 'reader profile is not readable JSON'))
                continue
            if 'backendUrl' in data:
                item = Found(path.resolve(), 'profile', data, text, host=host)
                by_path[item.path] = item
                found.files.append(item)
    for item in found.files:
        if item.host:
            item.units = item.host.units
    return found


# ---------------------------------------------------------------- planning

def site_url(value, schemes=('https',)):
    parts = urlsplit(value if isinstance(value, str) else '')
    if (parts.scheme not in schemes or not parts.hostname or parts.username or parts.password
            or parts.query or parts.fragment or parts.path not in ('', '/')):
        return None
    return value.rstrip('/')


def same(a, b):
    return isinstance(a, str) and isinstance(b, str) and a.rstrip('/') == b.rstrip('/')


def url_field(item):
    return 'backendUrl' if item.kind == 'profile' else 'backend_url'


def build_plan(found, new, from_urls=(), reader_urls=None):
    reader_urls = reader_urls or {}
    olds = {f.data['backend_url'].rstrip('/') for f in found.files
            if f.kind != 'profile' and isinstance(f.data.get('backend_url'), str)}
    olds |= {u.rstrip('/') for u in from_urls}
    olds.discard(new)
    controllers = {f.path: f for f in found.files if f.kind == 'controller'}
    for path in reader_urls:
        if path not in controllers:
            raise Stop(FAILED, f'--reader-url names {path}, which is not one of the controller configs found.')
        if 'reader_url' not in controllers[path].data:
            raise Stop(FAILED, f'{path} has no reader_url field to change.')
    entries = []
    for item in found.files:
        name, current = url_field(item), item.data.get(url_field(item))
        changes, note = [], ''
        if not isinstance(current, str):
            note = f'has no {name}'
        elif same(current, new):
            note = 'already points at the new site'
        elif current.rstrip('/') in olds:
            changes.append((name, current, new))
        else:
            note = (f'left alone: points at {current}, not the site its gateway uses, so the gateway already '
                    'ignores it (pass --from that address to move it too)')
        if item.path in reader_urls and item.data['reader_url'] != reader_urls[item.path]:
            changes.append(('reader_url', item.data['reader_url'], reader_urls[item.path]))
            note = '' if note == 'already points at the new site' else note
        entries.append((item, changes, note))
    return olds, entries


def describe(item):
    label = KIND_LABEL[item.kind] if item.kind != 'controller' or 'reader_url' in item.data else 'reader controller config'
    if item.units:
        label += '; ' + ('service ' if len(item.units) == 1 else 'services ') + ', '.join(sorted(item.units))
    elif item.via:
        label += '; ' + item.via
    return label


def restart_set(found, entries):
    units = set()
    for item, changes, _ in entries:
        if changes:
            units |= item.units
    return sorted(u for u in units if found.active.get(u))


# ---------------------------------------------------------------- stray files

def system_roots():
    roots = [Path('/etc/arbor-gateway')]
    try:
        roots += sorted(Path('/opt').glob('arbor-*'))
    except OSError:
        pass
    return [r for r in roots if os.access(r, os.R_OK | os.X_OK)]


def stray_files(found, hosts):
    """Files outside this tool's reach that still mention an old site's host name."""
    needles = sorted({h.lower().encode() for h in hosts if h})
    if not needles:
        return []
    skip = {f.path for f in found.files}
    dirs = {f.path.parent for f in found.files} | found.other_dirs | {p.parent for p, _ in found.problems}
    roots = [(Path.home(), 4)] + [(r, 4) for r in system_roots()] + [(d, 2) for d in dirs]
    depth_seen, hits, budget = {}, {}, [MAX_SCAN_FILES]

    def walk(directory, depth, root):
        try:
            real = directory.resolve()
            entries = list(os.scandir(directory))
        except OSError:
            return
        if depth_seen.get(real, -1) >= depth:
            return
        depth_seen[real] = depth
        # Virtualenvs and repository checkouts are code, not live configuration.
        if not root and any(e.name in ('pyvenv.cfg', '.git') for e in entries):
            return
        for entry in entries:
            try:
                if entry.is_symlink():
                    continue
                if entry.is_dir():
                    if depth > 0 and entry.name not in SKIP_DIRS:
                        walk(Path(entry.path), depth - 1, False)
                    continue
                name = entry.name
                if (not entry.is_file() or '.before-move-' in name or '.example.' in name or name.endswith(('.md', '.pyc'))
                        or name.endswith('_history') or name == '.viminfo' or entry.stat().st_size > MAX_SCAN_BYTES):
                    continue
                path = Path(entry.path).resolve()
                if path in skip or path in hits or budget[0] <= 0:
                    continue
                budget[0] -= 1
                with open(path, 'rb') as handle:
                    data = handle.read(MAX_SCAN_BYTES).lower()
                matched = [n.decode() for n in needles if n in data]
                if matched:
                    hits[path] = matched
            except OSError:
                continue

    for root, depth in roots:
        walk(root, depth, True)
    return sorted(hits.items())


# ---------------------------------------------------------------- writing

def owner_mode(path):
    return (path.stat().st_mode & 0o700) | 0o600  # keep the owner's bits; never group or others


def write_private(path, data, mode=0o600):
    """Atomic owner-only write in the same folder, like setup_usb.private_bytes."""
    path = Path(path)
    descriptor, temp = tempfile.mkstemp(dir=path.parent, prefix='.' + path.name + '.', suffix='.tmp')
    try:
        with os.fdopen(descriptor, 'wb') as handle:
            os.fchmod(handle.fileno(), mode)
            handle.write(data)
            handle.flush()
            os.fsync(handle.fileno())
        os.replace(temp, path)
    except BaseException:
        try:
            os.unlink(temp)
        except OSError:
            pass
        raise


def backup(path, stamp):
    target = path.with_name(f'{path.name}.before-move-{stamp}')
    count = 1
    while target.exists():
        target = path.with_name(f'{path.name}.before-move-{stamp}-{count}')
        count += 1
    write_private(target, path.read_bytes(), 0o600)
    return target


def render(data, text):
    """Keep a file's layout: pretty-printed stays pretty, one-line stays one line."""
    match = re.search(r'\n([ \t]+)"', text)
    if match:
        indent = match.group(1) if '\t' in match.group(1) else len(match.group(1))
        return json.dumps(data, indent=indent, ensure_ascii=False) + '\n'
    return json.dumps(data) + ('\n' if text.endswith('\n') else '')


def utc_stamp():
    return datetime.now(timezone.utc).strftime('%Y%m%dT%H%M%SZ')


def rewrite(found, units, writes):
    """Stop the running units, back up and write each (path, bytes, mode), start them again.

    All or nothing: a failed write puts every earlier file back. Returns
    ([(path, backup or None)], units that did not come back up).
    """
    units = sorted(u for u in units if found.active.get(u))
    if units and systemctl('stop', *units, timeout=900).returncode != 0:
        systemctl('start', *units)
        raise Stop(FAILED, 'Could not stop ' + ', '.join(units) + '; nothing changed.')
    stamp, written = utc_stamp(), []
    try:
        for path, data, mode in writes:
            saved = backup(path, stamp) if path.exists() else None
            write_private(path, data, mode)
            written.append((path, saved, mode))
    except OSError as error:
        for path, saved, mode in reversed(written):
            try:
                if saved:
                    write_private(path, saved.read_bytes(), mode)
                else:
                    path.unlink()
            except OSError:
                pass
        if units:
            systemctl('start', *units, timeout=900)
        raise Stop(FAILED, f'Could not write {getattr(error, "filename", "") or "a file"} '
                           f'({error.strerror or type(error).__name__}); every file was put back.')
    down = []
    if units:
        systemctl('start', *units, timeout=900)
        down = [u for u in units if systemctl('is-active', u).stdout.strip() != 'active']
        print('Restarted: ' + (', '.join(u for u in units if u not in down) or 'none'))
    else:
        print('No running service uses these files; nothing restarted.')
    return [(path, saved) for path, saved, _ in written], down


# ---------------------------------------------------------------- checking

class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *_args, **_kwargs):
        return None


def clients():
    """The setup service's GatewayClient needs pyserial, so it is imported only when used."""
    here = str(Path(__file__).resolve().parent)
    if here not in sys.path:
        sys.path.insert(0, here)
    from access_client import AccessClient

    def gateway_client(*args, **kwargs):
        # Only a site with the setup services running has a gateway to check; a Pi with
        # big readers only runs this with the system python3, without pyserial.
        from setup_agent import GatewayClient
        return GatewayClient(*args, **kwargs)
    return gateway_client, AccessClient


def failure_reason(kind, error):
    if isinstance(error, urllib.error.HTTPError):
        if error.code in (401, 403):
            if kind == 'gateway':
                return ("the website doesn't know this gateway key: add the gateway entry to the site's "
                        'ACCESS_SETUP_GATEWAYS_JSON (gateway-key makes one). A Pi clock more than 15 seconds off '
                        'gets the same answer')
            return ("the website refused this reader's ID or secret. On a fresh database it doesn't have the "
                    'reader yet: add it again in the website (Reader access, Readers) and run reader with the new '
                    "secret. On moved records, check the reader exists there and the card key was copied, rather "
                    'than adding it again')
        if 300 <= error.code < 400:
            return f'the website redirected (HTTP {error.code}): use the final https address with --to'
        if error.code == 409 and kind == 'gateway':
            return ("the website kept refusing the check as a repeat of the Pi's own poll (HTTP 409). "
                    "Usually the Pi's clock is wrong: check it with timedatectl")
        if error.code == 404:
            return 'the website answered 404: wrong address, or the site runs an ARBOR version without this endpoint'
        return f'the website answered HTTP {error.code}'
    if isinstance(error, urllib.error.URLError):
        reason = error.reason
        if isinstance(reason, ssl.SSLCertVerificationError):
            return "the Pi can't reach the site: its HTTPS certificate isn't trusted"
        text = reason.strerror if isinstance(reason, OSError) and reason.strerror else str(reason)
        return f"the Pi can't reach the site ({text[:120]})"
    if isinstance(error, (TimeoutError, socket.timeout)):
        return "the Pi can't reach the site (timed out)"
    if isinstance(error, OSError):
        return f"the Pi can't reach the site ({(error.strerror or type(error).__name__)[:120]})"
    if isinstance(error, ValueError):
        return "the site's answer wasn't a valid ARBOR reply (wrong address, or an older ARBOR version)"
    return f'unexpected {type(error).__name__}'


def read_secret(value):
    path = Path(str(value or ''))
    if not path.is_absolute():
        raise Stop(FAILED, 'secret file path is not absolute')
    try:
        return path.read_text().strip()
    except OSError as error:
        raise Stop(FAILED, f'secret file {path} is unreadable ({error.strerror or "error"})')


def dormant(found, item):
    """Its services are all stopped and off at boot, so it talks to no website."""
    return bool(item.units) and not any(found.active.get(u) or found.enabled.get(u) for u in item.units)


def check_targets(found, to=None):
    """(kind, label, url, credential getter) for everything that talks to a website."""
    targets, seen = [], set()
    for item in found.files:
        if item.kind == 'host':
            url = to or item.data.get('backend_url')
            if dormant(found, item):
                # Setup services switched off (a site with big readers only): nothing polls with this key.
                targets.append(('skipped', f'gateway {item.data.get("gateway_id")} ({item.path})', url, None, None))
                continue
            targets.append(('gateway', f'gateway {item.data.get("gateway_id")} ({item.path})', url,
                            item.data.get('gateway_id'), lambda i=item: read_secret(i.data.get('gateway_secret_file'))))
    for item in found.files:
        if item.kind == 'profile':
            if dormant(found, item.host):
                continue
            # Only profiles the gateway actually loads: those on the host's site. It loads them whether
            # or not guided setup finished (activated), so an unfinished one is checked too.
            if not same(item.data.get('backendUrl'), item.host.data.get('backend_url')):
                continue
            reader, secret = item.data.get('readerId'), (lambda i=item: str(i.data.get('readerSecret', '')))
            pending = '' if item.data.get('activated') else ', setup not finished'
            url, label = to or item.data.get('backendUrl'), f'reader {item.data.get("readerId")} (profile {item.path.name}{pending})'
        elif item.kind == 'controller':
            if dormant(found, item):
                # A leftover controller whose services are stopped and off at boot talks to no website.
                targets.append(('skipped', f'controller {item.path}', to or item.data.get('backend_url'), None, None))
                continue
            reader = item.data.get('backend_reader_id')
            secret = lambda i=item: read_secret(i.data.get('backend_reader_secret_file'))
            url, label = to or item.data.get('backend_url'), f'reader {reader} (controller {item.path})'
        else:
            continue
        if (str(url).rstrip('/'), reader) in seen:
            continue
        seen.add((str(url).rstrip('/'), reader))
        targets.append(('reader', label, url, reader, secret))
    return targets


def gateway_poll(client, tries=3, wait=1.5):
    """The running setup service polls with the same gateway ID every 2 seconds. The site
    refuses a poll that isn't newer than the last one it took (409), so a collision is retried."""
    for attempt in range(tries):
        try:
            return client.poll([], [])
        except urllib.error.HTTPError as error:
            if error.code != 409 or attempt == tries - 1:
                raise
            time.sleep(wait)


def run_check(found, to=None, targets=None):
    targets = check_targets(found, to) if targets is None else targets
    if not targets:
        raise Stop(PERSON, 'No gateway or reader configs found. Pass --config with the host or controller config.')
    try:
        gateway_client, access_client = clients()
    except ImportError as error:
        python = found.pythons[0] if found.pythons else "the setup service's virtualenv python"
        raise Stop(PERSON, f'check needs the setup service modules (missing {error.name}). '
                           f'Run this tool with {python} from the folder that holds setup_agent.py.')
    opener = urllib.request.build_opener(NoRedirect()).open
    results = []
    for kind, label, raw, identity, credential in targets:
        url = site_url(raw) or str(raw)
        if kind == 'skipped':
            results.append({'check': label, 'url': url, 'ok': True,
                            'reason': 'skipped: its service is stopped and not started at boot, so nothing uses it'})
            continue
        try:
            if not site_url(raw):
                raise Stop(FAILED, 'its website address is not an https address')
            secret = credential()
            try:
                if kind == 'gateway':
                    client = gateway_client(url, str(identity), secret)
                else:
                    client = access_client(url, str(identity), secret, opener)
            except ValueError:
                raise Stop(FAILED, 'its id or secret is malformed (secret shorter than 32 characters?)') from None
            if kind == 'gateway':
                gateway_poll(client)
                detail = ''
            else:
                mode = client.status().get('mode')
                detail = ' (switched off in the website)' if mode == 'disabled' else ''
            results.append({'check': label, 'url': url, 'ok': True, 'reason': 'ok' + detail})
        except Stop as stop:
            results.append({'check': label, 'url': url, 'ok': False, 'reason': str(stop)})
        except Exception as error:  # noqa: BLE001 - every fault becomes a plain reason, never a traceback
            results.append({'check': label, 'url': url, 'ok': False, 'reason': failure_reason(kind, error)})
    return results


def print_check(results, as_json=False):
    if as_json:
        print(json.dumps({'checks': results, 'ok': all(r['ok'] for r in results)}, indent=2))
        return
    for r in results:
        print(f"{('skip  ' if r['reason'].startswith('skipped') else 'ok    ') if r['ok'] else 'FAILED'}  {r['check']} at {r['url']}: {r['reason']}")
    skipped = sum(r['ok'] and r['reason'].startswith('skipped') for r in results)
    checked = len(results) - skipped
    failed = sum(not r['ok'] for r in results)
    note = f' ({skipped} skipped)' if skipped else ''
    print(f'All {checked} checks passed{note}.' if not failed else f'{failed} of {checked} checks failed{note}.')


# ---------------------------------------------------------------- commands

def parse_reader_urls(values):
    result = {}
    for value in values or []:
        path, _, url = value.partition('=')
        address = site_url(url, ('http', 'https'))
        if not path or not address:
            raise Stop(FAILED, '--reader-url takes CONFIG_PATH=http://address (no path, query or login).')
        result[Path(path).expanduser().resolve()] = address
    return result


def target(value):
    url = site_url(value)
    if not url:
        raise Stop(FAILED, f'Refusing {value!r}: --to must be a bare https:// address, like https://arbor.example.org')
    return url


def from_urls(values):
    urls = [site_url(v) for v in values or []]
    if None in urls:
        raise Stop(FAILED, '--from must be a bare https:// address.')
    return urls


def cmd_plan(args, found):
    new = target(args.to)
    olds, entries = build_plan(found, new, from_urls(args.from_url), parse_reader_urls(args.reader_url))
    hosts = sorted({urlsplit(u).hostname for u in olds})
    strays = stray_files(found, hosts)
    restart = restart_set(found, entries)
    if args.json:
        print(json.dumps({
            'to': new, 'from': sorted(olds),
            'files': [{'path': str(i.path), 'kind': i.kind, 'units': sorted(i.units),
                       'changes': [{'field': f, 'old': o, 'new': n} for f, o, n in c], 'note': note}
                      for i, c, note in entries],
            'restart': restart,
            'problems': [{'path': str(p), 'reason': r} for p, r in found.problems],
            'checkByHand': [{'path': str(p), 'mentions': m} for p, m in strays]}, indent=2))
        return DONE
    print(f'Moving to {new}')
    print('From: ' + (', '.join(sorted(olds)) or 'nothing (every config already points at the new site)'))
    if not entries:
        print('\nNo gateway configs found. Pass --config with the host or controller config.')
    for item, changes, note in entries:
        print(f'\n{item.path}  ({describe(item)})')
        for name, old, value in changes:
            print(f'  {name}: {old} -> {value}')
        if note:
            print('  ' + note)
        current = item.data.get('reader_url')
        if item.kind == 'controller' and isinstance(current, str) and not any(c[0] == 'reader_url' for c in changes):
            print(f'  reader_url stays {current} (pass --reader-url {item.path}=http://... if the big reader '
                  'gets a new address on the new network)')
    if found.problems:
        print('\nCan\'t use these (apply refuses until they are fixed or removed from the unit):')
        for path, reason in found.problems:
            print(f'  {path}: {reason}')
    if strays:
        print('\nNot changed by this tool, check by hand:')
        for path, matched in strays:
            print(f'  {path}  (mentions {", ".join(matched)})')
    print('\nServices apply would restart: ' + (', '.join(restart) or 'none'))
    print('Nothing was changed. Run apply with the same options to make these changes.')
    return DONE


def cmd_apply(args, found):
    new = target(args.to)
    olds, entries = build_plan(found, new, from_urls(args.from_url), parse_reader_urls(args.reader_url))
    if found.problems:
        lines = '\n'.join(f'  {p}: {r}' for p, r in found.problems)
        raise Stop(PERSON, f'Nothing changed. Fix these first (or pass the right file with --config):\n{lines}')
    if not any(item.kind == 'host' or item.kind == 'controller' for item, _, _ in entries):
        raise Stop(PERSON, 'No gateway configs found. Pass --config with the host or controller config.')
    work = [(item, changes) for item, changes, _ in entries if changes]
    if not work:
        print(f'Nothing to change: every config already points at {new}.')
    else:
        if not args.skip_precheck:
            results = run_check(found, new)
            if not all(r['ok'] for r in results):
                print_check(results)
                raise Stop(PERSON, f'Nothing changed: {new} does not accept everything yet (see above). Fix that on '
                                   'the website, or pass --skip-precheck to move anyway.')
        # Profiles first, host config last: an interrupted run leaves the host on
        # the old site, so a rerun still knows which profiles to move.
        order = {'profile': 0, 'controller': 1, 'host': 2}
        work.sort(key=lambda w: order[w[0].kind])
        writes = []
        for item, changes in work:
            data = dict(item.data)
            for name, _old, value in changes:
                data[name] = value
            writes.append((item.path, render(data, item.text).encode(), owner_mode(item.path)))
        written, down = rewrite(found, restart_set(found, entries), writes)
        for (item, changes), (_path, saved) in zip(work, written):
            for name, old, value in changes:
                print(f'{item.path}: {name} {old} -> {value}')
            print(f'  backup: {saved}')
        if down:
            print_check(run_check(found_after(found, work, new), None))
            raise Stop(FAILED, 'Did not come back up: ' + ', '.join(down) + '. See journalctl --user -u ' + down[0])
    results = run_check(found_after(found, work, new), None)
    print_check(results)
    if not all(r['ok'] for r in results):
        raise Stop(PERSON, 'The files point at the new site, but the checks above failed. Fix them on the website '
                           f'(or the network), then run: {sys.executable} {Path(__file__).name} check')
    return DONE


def found_after(found, work, new):
    """The discovery as it now stands on disk, without reading the files again."""
    for item, changes in work:
        for name, _old, value in changes:
            item.data[name] = value
    return found


def cmd_check(args, found):
    to = target(args.to) if args.to else None
    results = run_check(found, to)
    print_check(results, args.json)
    return DONE if all(r['ok'] for r in results) else FAILED


def cmd_gateway_key(args, found):
    hosts = [f for f in found.files if f.kind == 'host']
    if len(hosts) != 1:
        raise Stop(PERSON, f'Found {len(hosts)} host configs; pass the one to use with --config and --no-discovery.')
    host = hosts[0]
    gateway_id, name = host.data.get('gateway_id'), (args.name or 'Orange Pi gateway').strip()
    if not isinstance(gateway_id, str) or not re.fullmatch('[a-zA-Z0-9_-]{1,64}', gateway_id):
        raise Stop(FAILED, f'{host.path} has no valid gateway_id.')
    if not name or len(name) > 100:
        raise Stop(FAILED, '--name must be 1 to 100 characters.')
    secret_file = Path(str(host.data.get('gateway_secret_file', '')))
    if not secret_file.is_absolute() or not secret_file.parent.is_dir():
        raise Stop(FAILED, f'{host.path} has no usable gateway_secret_file.')
    out = Path(args.out).expanduser().absolute()
    secret = secrets.token_hex(32)
    entry = json.dumps([{'id': gateway_id, 'name': name, 'secret': secret}], separators=(',', ':')) + '\n'
    try:
        descriptor = os.open(out, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    except FileExistsError:
        raise Stop(FAILED, f'{out} already exists; delete it or choose another --out.') from None
    except OSError as error:
        raise Stop(FAILED, f'Could not create {out} ({error.strerror}).') from None
    with os.fdopen(descriptor, 'w') as handle:
        os.fchmod(handle.fileno(), 0o600)
        handle.write(entry)
    try:
        ending = '\n'
        if secret_file.exists():
            ending = '\n' if secret_file.read_bytes().endswith(b'\n') else ''
            backup(secret_file, utc_stamp())
        write_private(secret_file, (secret + ending).encode(), 0o600)
    except OSError as error:
        out.unlink(missing_ok=True)
        raise Stop(FAILED, f'Could not write {secret_file} ({error.strerror}); nothing changed.') from None
    print(f'Wrote {out}')
    print('Next: copy it to the computer that runs the AWS tool and run there')
    print(f'  AWS_PROFILE=arbor-agent npm run aws -- secret ACCESS_SETUP_GATEWAYS_JSON < {out.name}')
    print(f'Keep {out.name} on both computers until "check --to" passes: if the upload or the restart fails,')
    print('run it again with the same file (running gateway-key again makes a new key). Then delete both copies.')
    # setup_agent reads the key only when it starts; setup_gateway never reads it.
    agents = sorted(u for u in host.units if 'setup_agent.py' in found.scripts.get(u, ()))
    running = [u for u in agents if found.active.get(u)]
    if args.restart and running:
        result = systemctl('restart', *running, timeout=900)
        down = [u for u in running if result.returncode != 0 or systemctl('is-active', u).stdout.strip() != 'active']
        if down:
            raise Stop(FAILED, 'The new key is written, but ' + ', '.join(down) + ' did not restart. '
                               'See journalctl --user -u ' + down[0])
        print('Restarted ' + ', '.join(running) + ' so it uses the new key.')
    elif running:
        print(f'{", ".join(running)} still uses the old key until it restarts. The host config points at '
              f'{host.data.get("backend_url")}: if that is still the old site, apply restarts it. If it is already '
              'the new site, restart it now: systemctl --user restart ' + ' '.join(running))
    elif not agents:
        print('The service that runs setup_agent.py reads the key only when it starts: restart it once the configs '
              'point at the new site (apply does that when it changes them).')
    return DONE


def read_reader_secret(value):
    path = Path(value).expanduser()
    try:
        secret = path.read_text().strip()
    except OSError as error:
        raise Stop(FAILED, f'Could not read {path} ({error.strerror or "error"}).') from None
    if not re.fullmatch('[a-f0-9]{64}', secret):
        raise Stop(FAILED, f'{path} must hold only the 64-character secret the website showed (lowercase 0-9 and a-f).')
    return secret


def reader_target(found, value):
    """The profile or controller config named by --config, with the services that use it."""
    path = Path(value).expanduser().absolute().resolve()
    item = next((f for f in found.files if f.path == path), None)
    if item is None:
        try:
            data, text = load_json(path)
        except (OSError, ValueError):
            raise Stop(FAILED, f'{path} is not a readable JSON config.') from None
        kind = 'controller' if 'backend_reader_id' in data else 'profile' if 'readerSecret' in data else None
        item = Found(path, kind, data, text, via='--config') if kind else None
    if item is None or item.kind not in ('profile', 'controller'):
        raise Stop(FAILED, f'{path} is neither a reader profile nor a big-reader controller config.')
    if item.kind == 'profile':
        # Keep the name: the gateway loads only usb-<24 hex>.json.
        if not re.fullmatch(r'usb-[a-f0-9]{24}\.json', path.name) or not isinstance(item.data.get('linkKey'), str):
            raise Stop(FAILED, f'{path} is not a reader profile (profiles/usb-<24 hex>.json).')
    elif not Path(str(item.data.get('backend_reader_secret_file', ''))).is_absolute():
        raise Stop(FAILED, f'{path} has no absolute backend_reader_secret_file.')
    return item


def cmd_reader(args, found):
    item = reader_target(found, args.target)
    reader_id = args.id
    if not re.fullmatch('[a-zA-Z0-9_-]{1,64}', reader_id or ''):
        raise Stop(FAILED, '--id must be the reader ID the website showed (letters, digits, - and _, up to 64).')
    secret = read_reader_secret(args.secret_file)
    to = target(args.to) if args.to else None
    id_field = 'readerId' if item.kind == 'profile' else 'backend_reader_id'
    probe = [('reader', f'reader {reader_id} ({item.path})', to, reader_id, lambda: secret)]
    if to and not args.skip_precheck:
        results = run_check(found, targets=probe)
        if not results[0]['ok']:
            print_check(results)
            raise Stop(PERSON, f'Nothing changed: {to} does not accept reader {reader_id} with that secret (see above). '
                               'Check the ID and secret file, or pass --skip-precheck to write them anyway.')
    data = dict(item.data)
    data[id_field] = reader_id
    writes = []
    if item.kind == 'profile':
        data['readerSecret'] = secret
    else:
        secret_file = Path(item.data['backend_reader_secret_file'])
        ending = '\n' if not secret_file.exists() or secret_file.read_bytes().endswith(b'\n') else ''
        writes.append((secret_file, (secret + ending).encode(), 0o600))
    writes.append((item.path, render(data, item.text).encode(), owner_mode(item.path)))
    written, down = rewrite(found, item.units, writes)
    for path, saved in written:
        if path == item.path:
            print(f'{path}: {id_field} {item.data.get(id_field)} -> {reader_id}' +
                  ('; readerSecret replaced' if item.kind == 'profile' else ''))
        else:
            print(f'{path}: reader secret replaced')
        print(f'  backup: {saved}' if saved else '  (new file)')
    if down:
        raise Stop(FAILED, 'Did not come back up: ' + ', '.join(down) + '. See journalctl --user -u ' + down[0])
    print(f'The secret is on the Pi now. Delete your copy: rm -- {Path(args.secret_file).expanduser()}')
    if to:
        results = run_check(found, targets=probe)
        print_check(results)
        if not results[0]['ok']:
            raise Stop(PERSON, 'Written, but the check above failed. Fix it on the website, then run check.')
    return DONE


class Parser(argparse.ArgumentParser):
    def error(self, message):
        self.print_usage(sys.stderr)
        print(f'{self.prog}: {message}', file=sys.stderr)
        raise SystemExit(FAILED)


def parser():
    common = Parser(add_help=False)
    common.add_argument('--config', action='append', default=[], metavar='PATH',
                        help='host or controller config to include (repeatable)')
    common.add_argument('--no-discovery', action='store_true', help='use only the --config files, not the arbor-* units')
    moving = Parser(add_help=False)
    moving.add_argument('--to', required=True, metavar='URL', help='the new website, https://...')
    moving.add_argument('--from', dest='from_url', action='append', default=[], metavar='URL',
                        help='also treat this address as an old site (repeatable)')
    moving.add_argument('--reader-url', action='append', default=[], metavar='CONFIG_PATH=URL',
                        help="also set a controller config's reader_url")
    root = Parser(description=__doc__.split('\n\n')[0])
    commands = root.add_subparsers(dest='command', required=True, parser_class=Parser)
    plan = commands.add_parser('plan', parents=[common, moving], help='show what apply would change')
    plan.add_argument('--json', action='store_true')
    apply = commands.add_parser('apply', parents=[common, moving], help='move the configs and restart their services')
    apply.add_argument('--skip-precheck', action='store_true', help='move even if the new site rejects a check')
    check = commands.add_parser('check', parents=[common], help='signed gateway poll and reader heartbeats')
    check.add_argument('--to', metavar='URL', help='check against this site instead of the one in each file')
    check.add_argument('--json', action='store_true')
    key = commands.add_parser('gateway-key', parents=[common], help='new gateway secret for the new site')
    key.add_argument('--out', required=True, metavar='FILE')
    key.add_argument('--name', help='gateway name shown in the website (default: Orange Pi gateway)')
    key.add_argument('--restart', action='store_true',
                     help='restart the setup service now (only once the configs point at the new site)')
    reader = commands.add_parser('reader', help='put a new reader ID and secret into one profile or controller config')
    reader.add_argument('--config', dest='target', required=True, metavar='PATH',
                        help='profiles/usb-<24 hex>.json or a big-reader controller config')
    reader.add_argument('--id', required=True, metavar='READER_ID', help='the reader ID the website issued')
    reader.add_argument('--secret-file', required=True, metavar='FILE', help='file holding the 64-character secret')
    reader.add_argument('--to', metavar='URL', help='check the reader against this site before and after writing')
    reader.add_argument('--skip-precheck', action='store_true', help='write even if that site rejects the reader')
    reader.add_argument('--no-discovery', action='store_true', help='do not look up which services use the file')
    return root


def main(argv=None):
    args = parser().parse_args(argv)
    if os.geteuid() == 0:
        print('Run this as the reader-service owner (orangepi), not root.', file=sys.stderr)
        return PERSON
    try:
        extra = [args.target] if args.command == 'reader' else args.config
        found = discover(extra, not args.no_discovery)
        return {'plan': cmd_plan, 'apply': cmd_apply, 'check': cmd_check, 'gateway-key': cmd_gateway_key,
                'reader': cmd_reader}[args.command](args, found)
    except Stop as stop:
        print(str(stop), file=sys.stderr)
        return stop.code


if __name__ == '__main__':
    sys.exit(main())
