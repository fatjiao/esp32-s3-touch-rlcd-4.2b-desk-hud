"""通过 BLE 分帧推送电脑状态。"""
import asyncio
from contextlib import ExitStack
import json
import logging
import sys
import threading
from uuid import UUID

SERVICE_UUID = "e7a10001-7305-42b0-9c4f-6465736b6875"
CHAR_UUID = "e7a10002-7305-42b0-9c4f-6465736b6875"
TRACK_CHAR_UUID = "e7a10003-7305-42b0-9c4f-6465736b6875"


def fit_lyrics_payload(raw_json: bytes, title: str, artist: str, max_bytes: int = 7800) -> bytes:
    try:
        data = json.loads(raw_json)
    except (ValueError, TypeError):
        return b""
    if not isinstance(data, dict) or not isinstance(data.get("lines"), list):
        return b""
    data.update(title=title, artist=artist)
    while data["lines"]:
        encoded = json.dumps(data, ensure_ascii=False, separators=(",", ":")).encode()
        if len(encoded) <= max_bytes:
            return encoded
        data["lines"].pop()
    return b""


def chunk_payload(payload: bytes, max_chunk: int = 200, seq: int = 0, msg_type: int = 1) -> list[bytes]:
    """按有效载荷长度分帧，块序号占一个字节。"""
    if max_chunk < 1 or not payload or len(payload) > 256 * max_chunk:
        raise ValueError("invalid BLE payload or chunk size")
    frames = []
    for idx, start in enumerate(range(0, len(payload), max_chunk)):
        end = start + max_chunk
        flags = int(idx == 0) | (2 if end >= len(payload) else 0)
        frames.append(bytes((msg_type, flags, seq & 255, idx)) + payload[start:end])
    return frames


class BlePusher(threading.Thread):
    def __init__(self, device_name, payload, encode, lyrics_reader=None):
        super().__init__(daemon=True, name="DeskHUD BLE")
        self.device_name = device_name
        self.payload = payload
        self.encode = encode
        self.lyrics_reader = lyrics_reader

    def run(self):
        try:
            from bleak import BleakClient, BleakScanner
            from bleak.exc import BleakError
            asyncio.run(self.push(BleakClient, BleakScanner, BleakError))
        except Exception as exc:
            logging.warning("Desk HUD BLE stopped: %s", exc)

    async def push(self, client_type, scanner, ble_error):
        failures = 0
        while True:
            try:
                if sys.platform == "win32":
                    await self._push_paired()
                device = await scanner.find_device_by_filter(
                    lambda dev, adv: self.device_name in (dev.name, adv.local_name)
                    or SERVICE_UUID in adv.service_uuids)
                if device is None:
                    raise TimeoutError("Desk HUD not found")
                async with client_type(device, timeout=10.0) as client:
                    size = max(16, min((client.mtu_size or 23) - 7, 200))
                    track = client.services.get_characteristic(TRACK_CHAR_UUID)
                    failures = 0
                    await self._exchange(size, lambda: client.is_connected,
                                         lambda frame: client.write_gatt_char(CHAR_UUID, frame, response=True),
                                         (lambda: client.read_gatt_char(track, use_cached=False)) if track else None)
                raise OSError("Desk HUD disconnected")
            except (ble_error, OSError, TimeoutError) as exc:
                logging.warning("Desk HUD BLE: %s", exc)
                await asyncio.sleep((2, 5, 10)[min(failures, 2)])
                failures += 1

    async def _push_paired(self):
        try:
            from winrt.windows.devices.bluetooth import BluetoothCacheMode, BluetoothLEDevice
            from winrt.windows.devices.bluetooth.genericattributeprofile import GattSession, GattWriteOption
            from winrt.windows.devices.enumeration import DeviceInformation
            from winrt.windows.storage.streams import DataReader, DataWriter
        except ImportError:
            return

        selector = BluetoothLEDevice.get_device_selector_from_pairing_state(True)
        devices = await DeviceInformation.find_all_async_aqs_filter(selector)
        dev = next((item for item in devices if item.name == self.device_name), None)
        if dev is None:
            return
        with ExitStack() as resources:
            le = await BluetoothLEDevice.from_id_async(dev.id)
            if le is None:
                raise OSError("cannot open paired Desk HUD")
            resources.callback(le.close)
            services = await le.get_gatt_services_for_uuid_async(UUID(SERVICE_UUID))
            if not services.services:
                services = await le.get_gatt_services_for_uuid_async(UUID(SERVICE_UUID), BluetoothCacheMode.UNCACHED)
            if services.status or not services.services:
                raise OSError(f"Desk HUD service unavailable ({services.status})")
            service = services.services[0]
            resources.callback(service.close)
            result = await service.get_characteristics_async(BluetoothCacheMode.UNCACHED)
            chars = {str(ch.uuid): ch for ch in result.characteristics}
            if result.status or CHAR_UUID not in chars:
                raise OSError(f"Desk HUD RX unavailable ({result.status})")
            size = 180
            try:
                session = await GattSession.from_device_id_async(le.bluetooth_device_id)
                if session is not None:
                    resources.callback(session.close)
                    size = max(16, min(session.max_pdu_size - 7, 200))
            except OSError:
                pass

            async def write(frame):
                writer = DataWriter()
                try:
                    writer.write_bytes(frame)
                    buf = writer.detach_buffer()
                finally:
                    writer.close()
                res = await chars[CHAR_UUID].write_value_with_result_async(buf, GattWriteOption.WRITE_WITH_RESPONSE)
                if res.status != 0:
                    raise OSError(f"Desk HUD write failed ({res.status}, {res.protocol_error})")

            async def read():
                result = await chars[TRACK_CHAR_UUID].read_value_async(BluetoothCacheMode.UNCACHED)
                if result.status:
                    raise OSError(f"Desk HUD track read failed ({result.status})")
                reader = DataReader.from_buffer(result.value)
                try:
                    data = bytearray(reader.unconsumed_buffer_length)
                    reader.read_bytes(data)
                    return data
                finally:
                    reader.close()

            await self._exchange(size, lambda: True, write, read if TRACK_CHAR_UUID in chars else None)

    async def _exchange(self, size, connected, write, read_track):
        loop = asyncio.get_running_loop()
        seq = 0
        last_status = last_key = None
        deadline = next_poll = next_retry = 0
        last_ok = False
        while connected():
            data = self.payload()
            if data["ai_status"] != last_status or loop.time() >= deadline:
                for frame in chunk_payload(self.encode(data), size, seq):
                    await write(frame)
                seq += 1
                last_status = data["ai_status"]
                deadline = loop.time() + 3
            if self.lyrics_reader and read_track and loop.time() >= next_poll:
                track = json.loads(await read_track())
                key = (track.get("title"), track.get("artist", ""))
                if not track.get("connected") or not key[0]:
                    last_key = None
                elif key != last_key or (not last_ok and loop.time() >= next_retry):
                    raw = await asyncio.to_thread(self.lyrics_reader, *key)
                    lyrics = fit_lyrics_payload(raw, *key, max_bytes=min(7800, 256 * size))
                    for frame in chunk_payload(lyrics, size, seq, msg_type=2) if lyrics else ():
                        await write(frame)
                    seq += bool(lyrics)
                    last_key, last_ok = key, bool(lyrics)
                    next_retry = loop.time() + 15
                next_poll = loop.time() + 2
            await asyncio.sleep(min(0.9, max(0, deadline - loop.time())))
