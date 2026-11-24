#!/usr/bin/env python3
"""Local status service for the Collaboratory Access Gateway.

The service intentionally uses only Python's standard library so the base image
does not need PyPI access. Hardware-specific producers can atomically update
/run/arbor-gateway/status.json to supply reader, ESP32, and cloud state.
"""

from __future__ import annotations

import argparse
import glob
import json
import os
import socket
import subprocess
import time
from dataclasses import dataclass
from http import HTTPStatus
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Any


APP_VERSION = "0.1.0"
DEFAULT_DASHBOARD = Path(__file__).resolve().parent.parent / "dashboard"
DEFAULT_STATE_FILE = Path("/run/arbor-gateway/status.json")
SERIAL_PATTERNS = (
    "/dev/serial/by-id/*",
    "/dev/ttyACM*",
    "/dev/ttyUSB*",
)


def _read_text(path: Path) -> str | None:
    try:
        return path.read_text(encoding="utf-8").strip()
    except (OSError, UnicodeError):
        return None


def _load_json(path: Path) -> dict[str, Any]:
    try:
        value = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError):
        return {}
    return value if isinstance(value, dict) else {}


def _temperature_c() -> float | None:
    for candidate in sorted(Path("/sys/class/thermal").glob("thermal_zone*/temp")):
        raw = _read_text(candidate)
        if not raw:
            continue
        try:
            value = float(raw)
        except ValueError:
            continue
        return round(value / 1000 if value > 300 else value, 1)
    return None


def _wired_interfaces() -> list[str]:
    interfaces: list[str] = []
    net_root = Path("/sys/class/net")
    try:
        candidates = sorted(net_root.iterdir())
    except OSError:
        return interfaces
    for candidate in candidates:
        name = candidate.name
        if name == "lo" or name.startswith(("wl", "docker", "veth", "br-")):
            continue
        if _read_text(candidate / "type") == "1":
            interfaces.append(name)
    return interfaces


def _ipv4_for(interfaces: list[str]) -> str | None:
    if not interfaces:
        return None
    try:
        output = subprocess.run(
            ["ip", "-j", "-4", "address", "show"],
            check=False,
            capture_output=True,
            text=True,
            timeout=2,
        )
        rows = json.loads(output.stdout or "[]")
    except (OSError, subprocess.SubprocessError, json.JSONDecodeError):
        return None
    for row in rows:
        if row.get("ifname") not in interfaces:
            continue
        for address in row.get("addr_info", []):
            if address.get("scope") == "global" and address.get("local"):
                return str(address["local"])
    return None


def _serial_devices() -> list[str]:
    found: set[str] = set()
    for pattern in SERIAL_PATTERNS:
        found.update(glob.glob(pattern))
    return sorted(found)


def _uptime_seconds() -> int | None:
    raw = _read_text(Path("/proc/uptime"))
    if not raw:
        return None
    try:
        return int(float(raw.split()[0]))
    except (ValueError, IndexError):
        return None


def _status(label: str, detail: str, state: str) -> dict[str, str]:
    return {"label": label, "detail": detail, "state": state}


@dataclass(frozen=True)
class StatusCollector:
    state_file: Path = DEFAULT_STATE_FILE

    def collect(self) -> dict[str, Any]:
        external = _load_json(self.state_file)
        interfaces = _wired_interfaces()
        ipv4 = _ipv4_for(interfaces)
        carrier = any(_read_text(Path("/sys/class/net") / name / "carrier") == "1" for name in interfaces)
        serial = _serial_devices()

        esp32 = external.get("esp32")
        if not isinstance(esp32, dict):
            esp32 = _status(
                "Connected" if serial else "Waiting for USB",
                serial[0] if serial else "Connect the ESP32 with a data-capable USB cable",
                "ready" if serial else "waiting",
            )

        reader = external.get("reader")
        if not isinstance(reader, dict):
            reader = _status(
                "Awaiting ESP32 report" if serial else "Not detected",
                "PN532 state is reported by the ESP32 firmware",
                "waiting",
            )

        cloud = external.get("cloud")
        if not isinstance(cloud, dict):
            cloud = _status(
                "Not configured",
                "AWS endpoint and device identity have not been provisioned",
                "waiting",
            )

        gateway_state = "ready" if carrier and ipv4 else "waiting"
        gateway = _status(
            "Online" if gateway_state == "ready" else "Starting",
            f"{socket.gethostname()} · {ipv4}" if ipv4 else "Waiting for wired Ethernet",
            gateway_state,
        )

        activity = external.get("activity")
        if not isinstance(activity, list):
            activity = []

        return {
            "version": APP_VERSION,
            "generated_at": int(time.time()),
            "gateway": gateway,
            "esp32": esp32,
            "reader": reader,
            "cloud": cloud,
            "system": {
                "hostname": socket.gethostname(),
                "temperature_c": _temperature_c(),
                "uptime_seconds": _uptime_seconds(),
                "wired_interfaces": interfaces,
                "ipv4": ipv4,
                "serial_devices": serial,
            },
            "activity": activity[-8:],
            "access_mode": {
                "label": "Fail closed",
                "detail": "No unlock command is issued unless authorization is confirmed.",
            },
        }


class DashboardHandler(SimpleHTTPRequestHandler):
    collector = StatusCollector()

    def do_GET(self) -> None:  # noqa: N802 - stdlib callback name
        if self.path.rstrip("/") == "/api/status":
            body = json.dumps(self.collector.collect(), separators=(",", ":")).encode("utf-8")
            self.send_response(HTTPStatus.OK)
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(body)))
            self.send_header("X-Content-Type-Options", "nosniff")
            self.end_headers()
            self.wfile.write(body)
            return
        super().do_GET()

    def end_headers(self) -> None:
        self.send_header("Content-Security-Policy", "default-src 'self'; style-src 'self'; script-src 'self'; img-src 'self' data:; connect-src 'self'")
        self.send_header("Referrer-Policy", "no-referrer")
        super().end_headers()

    def log_message(self, format_string: str, *args: object) -> None:
        print(f"gateway-ui: {self.address_string()} {format_string % args}")


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Serve the Collaboratory gateway dashboard")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=8787)
    parser.add_argument("--dashboard", type=Path, default=DEFAULT_DASHBOARD)
    parser.add_argument("--state-file", type=Path, default=DEFAULT_STATE_FILE)
    return parser.parse_args()


def main() -> None:
    args = parse_args()
    dashboard = args.dashboard.resolve()
    if not (dashboard / "index.html").is_file():
        raise SystemExit(f"Dashboard not found: {dashboard}")

    DashboardHandler.collector = StatusCollector(args.state_file)
    handler = lambda *handler_args, **kwargs: DashboardHandler(  # noqa: E731
        *handler_args, directory=str(dashboard), **kwargs
    )
    server = ThreadingHTTPServer((args.host, args.port), handler)
    print(f"Collaboratory dashboard listening on http://{args.host}:{args.port}")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()


if __name__ == "__main__":
    main()
