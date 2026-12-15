# 缓存定时歌词；空结果短暂复用，方便网络恢复后重新查询。
"""Timed lyrics from NetEase Cloud Music and LRCLIB."""

import ctypes
import json
import sys
import re
import threading
import unicodedata
from collections import OrderedDict
from concurrent.futures import Future
from time import monotonic
from urllib.parse import urlencode

from .ai_status import clip
from .remote import fetch_json


MAX_LINES = 160
MAX_BYTES = 8192
MAX_QUERY_BYTES = 256
MAX_LINE_BYTES = 160
MAX_CACHE_ENTRIES = 128
CACHE_TTL = 30 * 60
EMPTY_CACHE_TTL = 30
BASE_URL = "https://music.163.com/api/"
STAMP = re.compile(r"\[([0-9]{1,6}):([0-5]?[0-9])(?:[.:]([0-9]{1,3}))?\]")
OFFSET = re.compile(r"^\s*\[offset:\s*([+-]?[0-9]{1,9})\]\s*$", re.MULTILINE | re.IGNORECASE)


# 将 LRC 时间标签转换为定时歌词，跳过没有歌词正文的空行。
def parse_lrc(lrc):
    lrc = lrc.lstrip("\ufeff")
    # 整行 offset 标签提供有符号毫秒偏移，缺省为零。
    offset_tag = OFFSET.search(lrc)
    offset = int(offset_tag[1]) if offset_tag else 0
    lines = {}
    for row in lrc.splitlines():
        row = row.strip()
        stamps = []
        end = 0
        # 从行首连续消费时间标签，同一段正文可对应多个播放时刻。
        while match := STAMP.match(row, end):
            minutes, seconds, fraction = match.groups()
            ms = (int(minutes) * 60 + int(seconds)) * 1000 + int((fraction or "").ljust(3, "0"))
            # 小数秒先右补为三位毫秒，再加偏移；负值归零，超出无符号 32 位则跳过。
            adjusted = max(0, ms + offset)
            if adjusted <= 0xFFFFFFFF:
                stamps.append(adjusted)
            end = match.end()
        if stamps:
            text = clip(row[end:].strip(), MAX_LINE_BYTES)
            # 丢弃纯时间标签或空白正文；同一毫秒后读到的有效正文覆盖前者。
            if not text:
                continue
            for stamp in stamps:
                lines[stamp] = text
    return [{"ms": stamp, "text": text} for stamp, text in sorted(lines.items())]


def simplified(value):
    if sys.platform != "win32" or value.isascii():
        return value
    try:
        mapper = ctypes.windll.kernel32.LCMapStringEx
        flags = 0x02000000  # LCMAP_SIMPLIFIED_CHINESE
        size = mapper("zh-CN", flags, value, -1, None, 0, None, None, 0)
        if size:
            buffer = ctypes.create_unicode_buffer(size)
            if mapper("zh-CN", flags, value, -1, buffer, size, None, None, 0):
                return buffer.value
    except (AttributeError, OSError, ValueError, ctypes.ArgumentError):
        pass
    return value


def normalized(value):
    # 统一兼容字符、大小写及连续空白，让搜索候选可直接比较。
    return " ".join(simplified(unicodedata.normalize("NFKC", value)).casefold().split())


def artist_names(value):
    return {part.strip() for part in re.split(r"[/,、&]", normalized(value)) if part.strip()}


def rank_songs(songs, title, artist):
    expected_title, expected_artist = normalized(title), normalized(artist)
    expected = artist_names(expected_artist)
    ranks = {}
    fallback = {}
    for song in songs:
        if not isinstance(song, dict) or type(song.get("id")) is not int or song["id"] <= 0:
            continue
        name = song.get("name")
        title_matches = isinstance(name, str) and normalized(name) == expected_title
        singers = [normalized(singer["name"]) for singer in song.get("artists") or song.get("ar") or []
                   if isinstance(singer, dict) and isinstance(singer.get("name"), str)]
        matched = expected.intersection(part for singer in singers for part in artist_names(singer))
        if title_matches or not name:
            rank = (title_matches, len(matched))
            ranks[song["id"]] = max(rank, ranks.get(song["id"], rank))
        elif matched and "/" not in artist:
            fallback[song["id"]] = max(len(matched), fallback.get(song["id"], 0))
    ranks = ranks or fallback
    return sorted(ranks, key=ranks.get, reverse=True)[:3]


def _search_lines(title, artist):
    form = urlencode({"s": " ".join(filter(None, (title, artist))), "type": 1, "limit": 5}).encode("ascii")
    headers = {"Content-Type": "application/x-www-form-urlencoded", "Referer": "https://music.163.com/"}
    # 先查新版搜索再试备用接口，取匹配歌曲的原文 LRC，均无有效行则返回空列表。
    for endpoint in ("cloudsearch/pc", "search/get"):
        try:
            searches = fetch_json(BASE_URL + endpoint, data=form, headers=headers)
            result = searches.get("result") if isinstance(searches, dict) else None
            songs = result.get("songs") if isinstance(result, dict) else None
        except (OSError, ValueError, TypeError, RecursionError):
            continue
        if not isinstance(songs, list) or not songs:
            continue
        for song_id in rank_songs(songs, title, artist):
            query = urlencode({"id": song_id, "lv": 1, "kv": 1, "tv": -1})
            try:
                song = fetch_json(BASE_URL + "song/lyric?" + query)
            except (OSError, ValueError, TypeError, RecursionError):
                continue
            timed = song.get("lrc") if isinstance(song, dict) else None
            lrc = timed.get("lyric") if isinstance(timed, dict) else None
            if isinstance(lrc, str) and (lines := parse_lrc(lrc)):
                return lines
        break
    return []


def fetch_lines(title, artist):
    lines = _search_lines(title, artist)
    if lines:
        return lines

    # 常规搜索为空时，尝试从蓝牙元数据的歌手字段拆出歌手和歌名。
    artist_part, _, title_part = artist.rpartition("/")
    artist_part, title_part = artist_part.strip(), title_part.strip()
    if artist_part and title_part:
        lines = _search_lines(title_part, artist_part)
        if lines:
            return lines

    # 优先按原元数据查询，兼容普通多歌手字段与蓝牙拼接字段。
    tracks = [(title, artist)]
    if artist_part and title_part:
        tracks.append((title_part, artist_part))
    for name, singer in tracks:
        query = urlencode({"track_name": name, "artist_name": singer})
        try:
            entries = fetch_json("https://lrclib.net/api/search?" + query)
        except (OSError, ValueError, TypeError, RecursionError):
            continue
        for entry in entries if isinstance(entries, list) else []:
            if not isinstance(entry, dict) or normalized(entry.get("trackName") or "") != normalized(name):
                continue
            if singer and not artist_names(singer).intersection(artist_names(entry.get("artistName") or "")):
                continue
            synced = entry.get("syncedLyrics")
            if isinstance(synced, str) and (lines := parse_lrc(synced)):
                return lines
    return []


def encode_json(data):
    # 紧凑编码保留中文，后续预算直接使用实际字节长度。
    return json.dumps(data, ensure_ascii=False, separators=(",", ":")).encode("utf-8")


# 按 UTF-8 字节预算生成歌词响应，控制长文本和整包大小。
def encode_lyrics(title, artist, lines):
    body = bytearray(encode_json({"title": title, "artist": artist, "source": "netease"})[:-1])
    body.extend(b',"lines":[')
    separator = b""
    for index, line in enumerate(lines):
        if index >= MAX_LINES:
            break
        encoded = encode_json(line)
        # 把逗号与结尾两个字节也计入预算，整行放不下即停止，保持 JSON 完整。
        if len(body) + len(separator) + len(encoded) + 2 >= MAX_BYTES:
            break
        body.extend(separator)
        body.extend(encoded)
        separator = b","
    body.extend(b"]}")
    return bytes(body)


# 复用同一首歌的紧凑响应，并合并并发查询。
class LyricsCache:
    """Cache compact responses and share concurrent lookups for the same track."""

    def __init__(self):
        # 有序表保存已编码响应，另用 Future 表登记正在查询的曲目。
        self._cache = OrderedDict()
        self._pending = {}
        self._lock = threading.Lock()

    def read(self, title, artist):
        key = (title, artist)
        with self._lock:
            cached = self._cache.get(key)
            if cached is not None and monotonic() < cached[0]:
                self._cache.move_to_end(key)
                return cached[1]
            pending = self._pending.get(key)
            refresh = pending is None
            if refresh:
                pending = self._pending[key] = Future()
        # 只有创建 Future 的线程访问网络，其余线程在锁外等待同一响应。
        if not refresh:
            return pending.result()

        # 预置合法空歌词包，采集失败仍可唤醒等待者并按短 TTL 缓存。
        body = encode_lyrics(title, artist, [])
        ttl = EMPTY_CACHE_TTL
        try:
            lines = fetch_lines(title, artist)
            body = encode_lyrics(title, artist, lines)
            if lines:
                ttl = CACHE_TTL
        except (OSError, ValueError, TypeError, AttributeError, RecursionError):
            pass
        finally:
            with self._lock:
                self._cache[key] = (monotonic() + ttl, body)
                self._cache.move_to_end(key)
                if len(self._cache) > MAX_CACHE_ENTRIES:
                    self._cache.popitem(last=False)
                del self._pending[key]
                pending.set_result(body)
        return body
