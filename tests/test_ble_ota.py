import hashlib
import struct
import unittest
from types import SimpleNamespace
from unittest.mock import AsyncMock, Mock

from tools import ble_ota


def image():
    data = bytearray(1024)
    data[0], data[12], data[23] = 0xE9, 9, 1
    data[32:36] = bytes.fromhex("3254cdab")
    data[48:51] = b"abc"
    data[80:112] = b"esp32_ble_light_console".ljust(32, b"\0")
    return bytes(data) + hashlib.sha256(data).digest()


class OtaTests(unittest.IsolatedAsyncioTestCase):
    def test_validation(self):
        data = image()
        self.assertEqual(ble_ota.validate(data), ("abc", data[-32:].hex()))
        for pos in (0, 12, 23, 32, 80, 400, -1):
            bad = bytearray(data)
            bad[pos] ^= 1
            with self.assertRaises(ValueError):
                ble_ota.validate(bad)

    async def test_stream(self):
        data = image()
        for limit in (20, 182, 514):
            client = Mock(write_gatt_char=AsyncMock())
            char = SimpleNamespace(max_write_without_response_size=limit, properties=["write"])
            client.services.get_characteristic.return_value = char
            await ble_ota.stream(client, data, Mock())
            calls = client.write_gatt_char.await_args_list
            self.assertTrue(all(c.kwargs["response"] for c in calls))
            frames = [c.args[1] for c in calls]
            self.assertEqual(frames[0], struct.pack("<BI", 1, len(data)))
            self.assertEqual(frames[-1], b"\x03")
            received = bytearray()
            for frame in frames[1:-1]:
                self.assertLessEqual(len(frame), min(512, limit))
                self.assertEqual(frame[:5], struct.pack("<BI", 2, len(received)))
                received.extend(frame[5:])
            self.assertEqual(received, data)

    async def test_failed_write_stops_transfer(self):
        client = Mock(write_gatt_char=AsyncMock(side_effect=[None, OSError("lost")]))
        client.services.get_characteristic.return_value = SimpleNamespace(
            max_write_without_response_size=20, properties=["write"])
        with self.assertRaises(OSError):
            await ble_ota.stream(client, image(), Mock())
        self.assertEqual(client.write_gatt_char.await_count, 2)
