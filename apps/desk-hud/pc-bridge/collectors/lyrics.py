# 按歌曲缓存网易云音乐的定时歌词，缓存有效期为 30 分钟，未取得歌词时可返回空列表。
"""Timed lyrics from NetEase Cloud Music."""

import json
import re
import threading
import unicodedata
from collections import OrderedDict
from concurrent.futures import Future
from time import monotonic
from urllib.parse import urlencode

from .ai_status import clip
from .remote import fetch_json


MAX_BYTES = 8192
MAX_QUERY_BYTES = 256
MAX_LINE_BYTES = 160
MAX_CACHE_ENTRIES = 128
CACHE_TTL = 30 * 60
BASE_URL = "https://music.163.com/api/"
STAMP = re.compile(r"\[([0-9]{1,6}):([0-5]?[0-9])(?:[.:]([0-9]{1,3}))?\]")
OFFSET = re.compile(r"^\s*\[offset:\s*([+-]?[0-9]{1,9})\]\s*$", re.MULTILINE | re.IGNORECASE)


# 将 LRC 时间标签转换为定时歌词，跳过没有歌词正文的空行。
def parse_lrc(lrc):
    lrc = lrc.lstrip("\ufeff")
    offset_tag = OFFSET.search(lrc)
    offset = int(offset_tag[1]) if offset_tag else 0
    lines = {}
    for row in lrc.splitlines():
        row = row.strip()
        stamps = []
        end = 0
        while match := STAMP.match(row, end):
            minutes, seconds, fraction = match.groups()
            ms = (int(minutes) * 60 + int(seconds)) * 1000 + int((fraction or "").ljust(3, "0"))
            adjusted = max(0, ms + offset)
            if adjusted <= 0xFFFFFFFF:
                stamps.append(adjusted)
            end = match.end()
        if stamps:
            text = clip(row[end:].strip(), MAX_LINE_BYTES)
            if not text:
                continue
            for stamp in stamps:
                lines[stamp] = text
    return [{"ms": stamp, "text": text} for stamp, text in sorted(lines.items())]


def normalized(value):
    return " ".join(unicodedata.normalize("NFKC", value).casefold().split())


def find_song(songs, title, artist):
    expected_title, expected_artist = normalized(title), normalized(artist)
    best_id = None
    best_rank = (-1, -1)
    for song in songs:
        if not isinstance(song, dict) or type(song.get("id")) is not int or song["id"] <= 0:
            continue
        name = song.get("name")
        title_matches = isinstance(name, str) and normalized(name) == expected_title
        singers = [normalized(singer["name"]) for singer in song.get("artists") or song.get("ar") or []
                   if isinstance(singer, dict) and isinstance(singer.get("name"), str)]
        artist_matches = bool(expected_artist) and (
            expected_artist in singers or expected_artist == " / ".join(singers))
        rank = (title_matches, artist_matches)
        if rank > best_rank:
            best_id, best_rank = song["id"], rank
    return best_id


def _search_lines(title, artist):
    form = urlencode({"s": " ".join(filter(None, (title, artist))), "type": 1, "limit": 3}).encode("ascii")
    headers = {"Content-Type": "application/x-www-form-urlencoded", "Referer": "https://music.163.com/"}
    for endpoint in ("cloudsearch/pc", "search/get"):
        try:
            searches = fetch_json(BASE_URL + endpoint, data=form, headers=headers)
            result = searches.get("result") if isinstance(searches, dict) else None
            songs = result.get("songs") if isinstance(result, dict) else None
            song_id = find_song(songs, title, artist) if isinstance(songs, list) else None
            if song_id is None:
                continue
            query = urlencode({"id": song_id, "lv": 1, "kv": 1, "tv": -1})
            song = fetch_json(BASE_URL + "song/lyric?" + query)
            timed = song.get("lrc") if isinstance(song, dict) else None
            lrc = timed.get("lyric") if isinstance(timed, dict) else None
            if isinstance(lrc, str) and (lines := parse_lrc(lrc)):
                return lines
        except (OSError, ValueError, TypeError, RecursionError):
            continue
    return []


def fetch_lines(title, artist):
    lines = _search_lines(title, artist)
    if lines:
        return lines

    artist_part, _, title_part = artist.partition("/")
    artist_part, title_part = artist_part.strip(), title_part.strip()
    if artist_part and title_part:
        # NetEase's Bluetooth lyrics can send the track as artist/title.
        return _search_lines(title_part, artist_part)
    return []


def encode_json(data):
    return json.dumps(data, ensure_ascii=False, separators=(",", ":")).encode("utf-8")


# 按 UTF-8 字节预算生成歌词响应，控制长文本和整包大小。
def encode_lyrics(title, artist, lines):
    body = bytearray(encode_json({"title": title, "artist": artist, "source": "netease"})[:-1])
    body.extend(b',"lines":[')
    separator = b""
    for line in lines:
        encoded = encode_json(line)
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
        if not refresh:
            return pending.result()

        body = encode_lyrics(title, artist, [])
        try:
            body = encode_lyrics(title, artist, fetch_lines(title, artist))
        except (OSError, ValueError, TypeError, AttributeError, RecursionError):
            pass
        finally:
            with self._lock:
                self._cache[key] = (monotonic() + CACHE_TTL, body)
                self._cache.move_to_end(key)
                if len(self._cache) > MAX_CACHE_ENTRIES:
                    self._cache.popitem(last=False)
                del self._pending[key]
                pending.set_result(body)
        return body
