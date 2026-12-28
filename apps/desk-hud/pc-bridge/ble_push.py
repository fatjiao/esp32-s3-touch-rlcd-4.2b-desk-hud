"""通过 BLE 分帧推送电脑状态。"""
import asyncio
import logging
import threading

SERVICE_UUID = "e7a10001-7305-42b0-9c4f-6465736b6875"
CHAR_UUID = "e7a10002-7305-42b0-9c4f-6465736b6875"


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
    def __init__(self, device_name, payload, encode):
        super().__init__(daemon=True, name="DeskHUD BLE")
        self.device_name = device_name
        self.payload = payload
        self.encode = encode

    def run(self):
        try:
            from bleak import BleakClient, BleakScanner
            from bleak.exc import BleakError
            asyncio.run(self.push(BleakClient, BleakScanner, BleakError))
        except Exception as exc:
            logging.warning("Desk HUD BLE stopped: %s", exc)

    async def push(self, client_type, scanner, ble_error):
        failures = seq = 0
        loop = asyncio.get_running_loop()
        while True:
            try:
                device = await scanner.find_device_by_filter(
                    lambda dev, adv: self.device_name in (dev.name, adv.local_name)
                    or SERVICE_UUID in adv.service_uuids)
                if device is None:
                    raise TimeoutError("Desk HUD not found")
                data = self.payload()
                async with client_type(device, timeout=10.0) as client:
                    size = max(16, min((client.mtu_size or 23) - 7, 200))
                    last_status, deadline = None, 0
                    while client.is_connected:
                        if data["ai_status"] != last_status or loop.time() >= deadline:
                            for frame in chunk_payload(self.encode(data), size, seq):
                                await client.write_gatt_char(CHAR_UUID, frame, response=False)
                            last_status = data["ai_status"]
                            deadline = loop.time() + 3
                            seq += 1
                            failures = 0
                        await asyncio.sleep(min(0.9, max(0, deadline - loop.time())))
                        data = self.payload()
                raise OSError("Desk HUD disconnected")
            except (ble_error, OSError, TimeoutError) as exc:
                logging.warning("Desk HUD BLE: %s", exc)
                await asyncio.sleep((2, 5, 10)[min(failures, 2)])
                failures += 1
