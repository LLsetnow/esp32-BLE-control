#!/usr/bin/env python3
"""Stage an ESP32-S3 lighting console image. Only the device can approve installation."""

import argparse
import asyncio
import hashlib
from pathlib import Path
import struct
import sys

SERVICE = "78c90a01-f69a-4783-b612-f7c0350180e7"
WRITE = "78c90a02-f69a-4783-b612-f7c0350180e7"
MAX_IMAGE = 0x300000


def validate(data: bytes) -> tuple[str, str]:
    if not 288 <= len(data) <= MAX_IMAGE or data[0] != 0xE9 or data[12:14] != b"\x09\0":
        raise ValueError("Expected an ESP32-S3 application image up to 3 MiB")
    if data[32:36] != b"\x32\x54\xcd\xab" or data[80:112].rstrip(b"\0") != b"esp32_ble_light_console":
        raise ValueError("Wrong application, use esp32_ble_light_console.bin")
    digest = hashlib.sha256(data[:-32]).digest()
    if data[23] != 1 or digest != data[-32:]:
        raise ValueError("Missing or invalid appended SHA-256")
    version = data[48:80].split(b"\0", 1)[0].decode("ascii")
    if not version.isprintable():
        raise ValueError("Invalid version")
    return version, digest.hex()


async def stream(client, data: bytes, report=print):
    char = client.services.get_characteristic(WRITE)
    if not char or "write" not in char.properties:
        raise ValueError("Missing console OTA write characteristic")
    # Use the negotiated single-packet size to avoid ATT prepared writes.
    size = min(512, max(20, char.max_write_without_response_size)) - 5

    async def send(frame):
        await asyncio.wait_for(client.write_gatt_char(char, frame, response=True), 15)

    await send(struct.pack("<BI", 1, len(data)))
    progress = 0
    for offset in range(0, len(data), size):
        block = data[offset:offset + size]
        await send(struct.pack("<BI", 2, offset) + block)
        pct = (offset + len(block)) * 100 // len(data)
        if pct >= progress + 5:
            report(f"{pct}%")
            progress = pct
    await send(b"\x03")


async def run(args, data):
    from bleak import BleakClient, BleakScanner

    found = await BleakScanner.discover(timeout=6, service_uuids=[SERVICE], return_adv=True)
    matches = [(dev, adv.local_name or dev.name) for dev, adv in found.values()
               if SERVICE in adv.service_uuids]
    if args.scan:
        for _, name in matches:
            print(name)
        if not matches:
            raise RuntimeError("No console in OTA mode")
        return
    choices = [dev for dev, name in matches if name == args.device]
    if len(choices) != 1:
        raise RuntimeError("Expected exactly one console with the name shown on the device")
    async with BleakClient(choices[0], timeout=15) as client:
        await stream(client, data)
    print("Transfer complete. Check both lines on the display before holding Install.")
    print(data[-32:-16].hex())
    print(data[-16:].hex())
    print("Installation and successful boot are not confirmed by this tool.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", nargs="?", type=Path)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--check", action="store_true", help="Validate the local image without Bluetooth")
    mode.add_argument("--scan", action="store_true", help="List consoles advertising the OTA service")
    mode.add_argument("--device", metavar="LC-XXXX", help="Exact name on the OTA screen")
    args = parser.parse_args()
    if args.scan == bool(args.image):
        parser.error("Supply an application image for --device or --check only")
    data = b""
    if args.image:
        if args.image.stat().st_size > MAX_IMAGE:
            parser.error("Image exceeds 3 MiB")
        data = args.image.read_bytes()
        version, digest = validate(data)
        print(f"Console {version} · {len(data)} bytes · ESP image SHA-256 {digest}")
    if not args.check:
        asyncio.run(run(args, data))


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        sys.exit(f"OTA stopped ({type(exc).__name__}) {exc}")
