# 为局域网 HUD 提供 HTTP 接口，汇总本机状态及远程采集器的缓存值，保留缺失字段和过期标记。
"""Desk HUD LAN bridge."""

import argparse
import json
import os
import threading
from datetime import datetime, timedelta, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlsplit

from ble_push import BlePusher
from collectors import ai_status, ai_usage, kline, lyrics, market, pc_stats, quota, server_monitor, weather
from collectors.remote import RemoteCache


HERE = Path(__file__).resolve().parent
PREVIEW = HERE.parent / "prototype" / "index.html"
MAX_SNAPSHOT_BYTES = 4096


def load_config(path):
    # 示例文件提供默认值，用户文件按顶层键覆盖，兼容带 BOM 的配置。
    config = json.loads((HERE / "config.example.json").read_text(encoding="utf-8"))
    if path.exists():
        config.update(json.loads(path.read_text(encoding="utf-8-sig")))
    return config


# 按配置持有采集器和状态覆盖项，供多个 HTTP 请求共享。
class Bridge:
    def __init__(self, config):
        # 每个服务实例共享这些缓存，避免每个 HTTP 线程各自启动采集进程。
        self.usage_path = Path(os.path.expandvars(config["ccusage_out_dir"])).expanduser()
        self.usage_live = ai_usage.usage_cache(config.get("ccusage_exe"))
        cache_root = Path(os.environ.get("LOCALAPPDATA", Path.home())) if os.name == "nt" else Path.home() / ".cache"
        self.quota_live = quota.quota_cache(cache_file=cache_root / "desk-hud" / "quota_cache.json")
        self.lyrics = lyrics.LyricsCache()
        self.pc = pc_stats.PCStats()
        self.server = server_monitor.server_cache(config.get("server_url", ""), config.get("server_token", ""))
        self.state_path = Path(os.path.expandvars(config["codex_state_db"])).expanduser()
        self.weather = weather.weather_cache(ai_status.clip(config["city"], 32),
                                             ai_status.clip(config["city_zh"], 32))
        # 按首次出现的顺序去重，再限制标的数量，快照沿用此顺序。
        watchlist = list(dict.fromkeys(
            ai_status.clip(market.normalize_symbol(s), 12) for s in config["watchlist"] if s.strip()))
        self.watchlist = watchlist[:market.MAX_QUOTES]
        sina = [s for s in self.watchlist if s in market.SINA_SYMBOLS]
        self.sina = market.sina_cache(sina) if sina else None
        self.klines = {(s, i): kline.KlineCache(s, self.latest_sina_quote, i)
                       for s in market.SINA_SYMBOLS for i in ("5m", "1d")}
        self.yahoo = {s: market.quote_cache(s) for s in self.watchlist if s not in market.SINA_SYMBOLS}
        self.process = RemoteCache({"running": False}, lambda: {"running": ai_status.codex_running()}, 5)
        self.overrides = {}
        self.lock = threading.Lock()

    def set_status(self, payload):
        # 先校验请求，再持锁新增或移除覆盖项；无效请求不会留下半更新状态。
        agent, status = ai_status.override(payload)
        with self.lock:
            if status is None:
                self.overrides.pop(agent, None)
            else:
                self.overrides[agent] = status
        return dict(agent=agent, status=status)

    def latest_sina_quote(self, symbol):
        # 批次和单行都新鲜时可直接补最后一根蜡烛，否则单独查询，失败返回空值。
        if self.sina and symbol in self.watchlist:
            rows = self.sina.read()
            quote = rows["rows"][symbol]
            if not rows["stale"] and not quote["stale"]:
                return quote
        try:
            return market.fetch_sina_quotes({symbol: market.placeholder(symbol)})[symbol]
        except (OSError, ValueError):
            return None

    # 按自选顺序汇总报价，以手动覆盖项更新本次快照的代理状态。
    def _status(self, now):
        status = {
            "codex": ai_status.collect_codex(self.state_path, self.process.read()["running"], int(now.timestamp())),
            "antigravity": ai_status.collect_antigravity(),
        }
        with self.lock:
            # 只在合并覆盖项时持锁，数据库和行情读取在临界区外执行。
            status.update(self.overrides)
        return status

    def _usage(self, now):
        return ai_usage.collect(self.usage_path, now.astimezone(
            timezone(timedelta(hours=8))).date(), self.usage_live, quota_live=self.quota_live)

    def ble_payload(self):
        # 单独采集电脑侧字段，避免触发行情和天气刷新。
        now = datetime.now().astimezone()
        status = {k: dict(v) for k, v in self._status(now).items()}
        payload = dict(unix=int(now.timestamp()), ai_status=status,
                       ai_usage=self._usage(now), pc=self.pc.read(), server=self.server.read())
        while len(encode_json(payload)) >= 1800:
            row = max(status.values(), key=lambda r: len(r.get("title", "")))
            if not row.get("title"):
                # 极大计数使正文仍超限时，从最早的趋势点开始裁剪。
                week = payload["ai_usage"].get("week", [])
                if week:
                    week.pop(0)
                    continue
                raise ValueError("BLE snapshot exceeds size limit")
            row["title"] = row["title"][:len(row["title"]) // 2]
        return payload

    def snapshot(self):
        now = datetime.now().astimezone()
        status = self._status(now)
        sina = self.sina.read() if self.sina else {"rows": {}, "stale": False}
        quotes = {s: cache.read() for s, cache in self.yahoo.items()}
        # 只要整批请求或该行解析失败，客户端看到的报价就带过期标记。
        quotes.update({s: {**row, "stale": row["stale"] or sina["stale"]}
                       for s, row in sina["rows"].items()})
        return dict(
            clock=dict(time=now.strftime("%H:%M:%S"), date=now.date().isoformat(),
                       weekday=now.weekday(), unix=int(now.timestamp())),
            weather=self.weather.read(),
            indoor=dict(temp_c=None, humidity_pct=None),
            device=dict(wifi_connected=None, battery_pct=None),
            bridge_online=True,
            ai_status=status,
            ai_usage=self._usage(now),
            server=self.server.read(),
            pc=self.pc.read(),
            market=[quotes[s] for s in self.watchlist],
        )

    def health(self):
        # 健康接口从同一份快照提取来源与新鲜度，便于定位降级的采集器。
        snap = self.snapshot()
        return dict(status="ok", server=snap["server"], collectors=dict(
            ai_usage=snap["ai_usage"]["source"],
            ai_status={k: v["source"] for k, v in snap["ai_status"].items()},
            weather={k: snap["weather"][k] for k in ("source", "stale")},
            market=[{k: row[k] for k in ("symbol", "source", "stale")} for row in snap["market"]],
        ))


def encode_json(data):
    # 保留中文并使用紧凑分隔符，返回可直接计量长度的 UTF-8 字节串。
    return json.dumps(data, ensure_ascii=False, separators=(",", ":"), allow_nan=False).encode("utf-8")


# 从最早的蜡烛开始裁剪，直到 UTF-8 响应小于字节上限。
def encode_kline(data):
    body = encode_json(data)
    while len(body) >= kline.MAX_BYTES:
        # 每次删除最旧一根并重新编码，等于预算也继续裁剪，保留最近的连续区间。
        data["candles"] = data["candles"][1:]
        body = encode_json(data)
    return body


def make_server(config):
    # 监听线程派生的各请求处理器引用同一个 Bridge。
    bridge = Bridge(config)

    class Handler(BaseHTTPRequestHandler):
        timeout = 5

        def respond(self, code, body, content_type="application/json; charset=utf-8"):
            self.send_response(code)
            self.send_header("Content-Type", content_type)
            # HTTP 长度取编码后的字节数，预览 HTML 与 JSON 共用此发送流程。
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            url = urlsplit(self.path)
            path = url.path
            if path == "/api/v1/snapshot":
                # 整包超限先缩短各行趋势，再次超限返回 500，避免发送残缺 JSON。
                snapshot = bridge.snapshot()
                # 未启用探针时保留 v1 HTTP 字段集合，内部快照及 BLE 始终携带占位值。
                if not config.get("server_url"):
                    snapshot.pop("server")
                body = encode_json(snapshot)
                if len(body) >= MAX_SNAPSHOT_BYTES:
                    # Keep all quote rows and their newest points under the firmware byte limit.
                    snapshot["market"] = [{**row, "points": row["points"][-4:]}
                                          for row in snapshot["market"]]
                    body = encode_json(snapshot)
                    if len(body) >= MAX_SNAPSHOT_BYTES:
                        for row in snapshot["market"]:
                            row["points"] = []
                        body = encode_json(snapshot)
                if len(body) >= MAX_SNAPSHOT_BYTES:
                    self.respond(500, b'{"error":"snapshot too large"}')
                else:
                    self.respond(200, body)
            elif path == "/api/v1/pc-snapshot":
                self.respond(200, encode_json(bridge.ble_payload()))
            elif path == "/api/v1/kline":
                try:
                    query = parse_qs(url.query, keep_blank_values=True, max_num_fields=12)
                    # 单元素解包同时拒绝缺失或重复的标的，再按已注册周期和根数范围校验。
                    symbol, = query.get("symbol", [])
                    interval, = query.get("interval", ["5m"])
                    raw_limit, = query.get("limit", [str(kline.MAX_CANDLES)])
                    limit = int(raw_limit)
                    if (symbol, interval) not in bridge.klines or not 1 <= limit <= kline.MAX_CANDLES:
                        raise ValueError("unsupported chart parameters")
                except ValueError:
                    self.respond(400, b'{"error":"expected a supported futures symbol, interval=5m and limit=1..28"}')
                    return
                self.respond(200, encode_kline(bridge.klines[symbol, interval].read(limit)))
            elif path == "/api/v1/lyrics":
                try:
                    query = parse_qs(url.query, keep_blank_values=True, max_num_fields=12)
                    # 歌名必填，歌手可省；按 UTF-8 字节数和控制字符校验两项元数据。
                    title, = query.get("title", [])
                    artist, = query.get("artist", [""])
                    title, artist = title.strip(), artist.strip()
                    if not title or any(
                        len(field.encode("utf-8")) > lyrics.MAX_QUERY_BYTES or
                        any(ord(ch) < 32 for ch in field) for field in (title, artist)
                    ):
                        raise ValueError("invalid track metadata")
                except ValueError:
                    self.respond(400, b'{"error":"expected title and optional artist, each up to 256 UTF-8 bytes"}')
                    return
                self.respond(200, bridge.lyrics.read(title, artist))
            elif path == "/api/v1/health":
                self.respond(200, encode_json(bridge.health()))
            elif path == "/":
                # 根路径直接读取固定预览文件，以 HTML 类型发送给浏览器。
                self.respond(200, PREVIEW.read_bytes(), "text/html; charset=utf-8")
            else:
                self.respond(404, b'{"error":"not found"}')

        def do_POST(self):
            if urlsplit(self.path).path != "/api/v1/ai-status":
                self.respond(404, b'{"error":"not found"}')
                return
            if self.headers.get_content_type() != "application/json":
                self.respond(415, b'{"error":"expected application/json"}')
                return
            try:
                # 状态覆盖接口限制正文长度与读取时间，解析或校验错误统一返回 400。
                length = int(self.headers.get("Content-Length", "0"))
                if not 0 < length <= 2048:
                    raise ValueError("invalid body length")
                self.connection.settimeout(4)
                result = bridge.set_status(json.loads(self.rfile.read(length)))
            except (ValueError, OSError, RecursionError) as exc:
                self.respond(400, encode_json({"error": str(exc)}))
                return
            self.respond(200, encode_json(result))

    class Server(ThreadingHTTPServer):
        daemon_threads = True
        allow_reuse_address = True

        def service_actions(self):
            # 服务循环顺带触发到期刷新，即使没有快照请求也可更新额度。
            bridge.quota_live["codex"].read()
            bridge.quota_live["antigravity"].read()

    server = Server((config["host"], config["port"]), Handler)
    server.bridge = bridge
    return server


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--config", type=Path, default=HERE / "config.json")
    parser.add_argument("--host")
    parser.add_argument("--port", type=int)
    parser.add_argument("--no-ble", action="store_true")
    args = parser.parse_args()
    config = load_config(args.config)
    # 仅用显式传入的监听地址或端口覆盖配置文件。
    config.update({key: getattr(args, key) for key in ("host", "port") if getattr(args, key) is not None})
    with make_server(config) as server:
        if config.get("ble_enabled", True) and not args.no_ble:
            BlePusher(config.get("ble_device_name", "fatjiao DeskHUD"),
                      server.bridge.ble_payload, encode_json, lyrics_reader=server.bridge.lyrics.read).start()
        host, port = server.server_address
        print(f"Desk HUD listening on http://{host}:{port}/", flush=True)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass


if __name__ == "__main__":
    main()
