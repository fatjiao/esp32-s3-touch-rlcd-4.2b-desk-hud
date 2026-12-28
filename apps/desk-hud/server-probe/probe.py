"""Linux 主机资源和服务探针。"""
import argparse
import hmac
import json
import os
import subprocess
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.error import HTTPError
from urllib.request import urlopen

PROC = Path("/proc")
DEFAULT_SERVICES = "Hermes=hermes-gateway,Caddy=caddy,Avatar=fatjiao-avatar"


def parse_proc_stat(text):
    line = next(row for row in text.splitlines() if row.startswith("cpu "))
    # guest 已包含在 user/nice，只累加前八项。
    ticks = list(map(int, line.split()[1:9]))
    total = sum(ticks)
    return total - sum(ticks[3:5]), total


def parse_meminfo(text):
    fields = {row.split(":")[0]: int(row.split()[1]) for row in text.splitlines() if row.strip()}
    total = fields["MemTotal"]
    available = fields.get("MemAvailable")
    if available is None:
        available = sum(fields[key] for key in ("MemFree", "Buffers", "Cached"))
    used = total - available
    return dict(mem_pct=round(100 * used / total, 1), mem_used_gb=round(used / 2**20, 1),
                mem_total_gb=round(total / 2**20, 1))


def parse_uptime(text):
    return int(float(text.split()[0]) / 60)


def service_ok(target):
    try:
        if target.startswith("proc:"):
            needle = os.fsencode(target[5:])
            for path in PROC.glob("[0-9]*/cmdline"):
                try:
                    if needle and needle in path.read_bytes().replace(b"\0", b" "):
                        return True
                except OSError:
                    continue
            return False
        if target.startswith("url:"):
            with urlopen(target[4:], timeout=1.5) as response:
                return response.status < 500
        return subprocess.run(["systemctl", "is-active", "--quiet", "--", target],
                              timeout=1.5, capture_output=True).returncode == 0
    except HTTPError as exc:
        exc.close()
        return exc.code < 500
    except (OSError, ValueError, subprocess.TimeoutExpired):
        return False


def check_services(spec):
    rows = []
    for item in filter(str.strip, spec.split(",")):
        name, target = (part.strip() for part in item.split("=", 1))
        rows.append(dict(name=name, ok=service_ok(target)))
    return rows


def format_summary(services, load):
    failed = [row["name"] for row in services if not row["ok"]]
    if failed:
        return ("异常: " + ",".join(failed))[:45].rstrip(",")
    return f"服务 {len(services)}/{len(services)} 正常  L {load:.2f}"


class Probe:
    def __init__(self):
        self.previous = None
        self.lock = threading.Lock()

    def cpu(self):
        def sample():
            return parse_proc_stat((PROC / "stat").read_text())
        with self.lock:
            if self.previous is None:
                self.previous = sample()
                time.sleep(0.15)
            active, total = sample()
            old_active, old_total = self.previous
            self.previous = active, total
            return round(100 * (active - old_active) / (total - old_total), 1) if total > old_total else 0.0

    def metrics(self):
        disk = os.statvfs(os.getenv("HUD_PROBE_DISK_PATH", "/"))
        load = round(os.getloadavg()[0], 2)
        services = check_services(os.getenv("HUD_PROBE_SERVICES", DEFAULT_SERVICES))
        return dict(cpu_pct=self.cpu(), **parse_meminfo((PROC / "meminfo").read_text()),
                    disk_pct=round(100 * (disk.f_blocks - disk.f_bfree) / disk.f_blocks, 1),
                    disk_free_gb=round(disk.f_bavail * disk.f_frsize / 2**30, 1),
                    uptime_min=parse_uptime((PROC / "uptime").read_text()), load_1m=load,
                    services=services, all_ok=all(row["ok"] for row in services),
                    summary=format_summary(services, load), stale=False)


def make_server(host, port, token):
    probe = Probe()

    class Handler(BaseHTTPRequestHandler):
        def do_GET(self):
            code = 200
            if self.path == "/healthz":
                data = {"ok": True}
            elif self.path not in ("/", "/metrics"):
                code, data = 404, {"error": "not found"}
            elif token and not hmac.compare_digest(self.headers.get("Authorization", "").encode(),
                                                   ("Bearer " + token).encode()):
                code, data = 401, {"error": "unauthorized"}
            else:
                try:
                    data = probe.metrics()
                except (OSError, ValueError, KeyError, ArithmeticError, StopIteration):
                    code, data = 503, {"error": "metrics unavailable"}
            body = json.dumps(data, ensure_ascii=False, separators=(",", ":")).encode()
            self.send_response(code)
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    return ThreadingHTTPServer((host, port), Handler)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default=os.getenv("HUD_PROBE_HOST", "127.0.0.1"))
    parser.add_argument("--port", type=int, default=os.getenv("HUD_PROBE_PORT", "18768"))
    args = parser.parse_args()
    with make_server(args.host, args.port, os.getenv("HUD_PROBE_TOKEN", "")) as server:
        server.serve_forever()
