#!/usr/bin/env python3
"""
Closed-loop real hardware screen capture & remote UI debugging tool
for ESP32-S3-Touch-LCD-4.3 Multi-Brand Lighting Console.

Zero third-party dependencies (pure Python stdlib):
  - Captures exact 800x480 RGB565 hardware LCD framebuffer over USB-Serial/JTAG
  - Verifies CRC32 and writes pixel-accurate PNG
  - Injects real touch events (TAP / DRAG / LONGPRESS / TAB / SELECT) and queries STATE
  - Supports live serial log monitoring
"""

import argparse
import json
import os
import select
import struct
import sys
import termios
import time
import zlib

MAGIC = b"LIGHTFB1"
HDR_FMT = "<8sHHBBBBII"
HDR_SIZE = struct.calcsize(HDR_FMT)


def open_serial(port: str) -> int:
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    attrs = termios.tcgetattr(fd)
    attrs[4] = attrs[5] = termios.B115200
    attrs[0] = 0
    attrs[1] = 0
    attrs[2] = (attrs[2] & ~termios.CSIZE) | termios.CS8 | termios.CLOCAL | termios.CREAD
    attrs[3] = 0
    termios.tcsetattr(fd, termios.TCSANOW, attrs)
    termios.tcflush(fd, termios.TCIOFLUSH)
    return fd


def write_all(fd: int, data: bytes) -> None:
    view = memoryview(data)
    while view:
        _, w, _ = select.select([], [fd], [], 2.0)
        if not w:
            raise TimeoutError("Serial write timeout")
        n = os.write(fd, view)
        if n == 0:
            raise ConnectionError("Serial port closed while writing")
        view = view[n:]


def read_chunk(fd: int, size: int) -> bytes:
    chunk = os.read(fd, size)
    if not chunk:
        raise ConnectionError("Serial port disconnected")
    return chunk


def read_exact(fd: int, total: int, timeout: float = 12.0) -> bytes:
    out = bytearray()
    deadline = time.monotonic() + timeout
    while len(out) < total:
        rem = deadline - time.monotonic()
        if rem <= 0:
            raise TimeoutError(f"Read timeout: got {len(out)}/{total} bytes")
        r, _, _ = select.select([fd], [], [], min(0.25, rem))
        if r:
            try:
                out.extend(read_chunk(fd, min(16384, total - len(out))))
            except BlockingIOError:
                pass
    return bytes(out)


def read_until_magic(fd: int, timeout: float = 5.0) -> bytes:
    buf = bytearray()
    deadline = time.monotonic() + timeout
    while True:
        rem = deadline - time.monotonic()
        if rem <= 0:
            raise TimeoutError(f"Timeout waiting for {MAGIC!r}; tail={bytes(buf[-160:])!r}")
        r, _, _ = select.select([fd], [], [], min(0.2, rem))
        if r:
            try:
                buf.extend(read_chunk(fd, 4096))
                idx = buf.find(MAGIC)
                if idx >= 0:
                    return bytes(buf[idx:])
                if len(buf) > 8192:
                    del buf[:-32]
            except BlockingIOError:
                pass


def send_cmd(fd: int, cmd: str, wait_s: float = 0.25) -> str:
    termios.tcflush(fd, termios.TCIFLUSH)
    write_all(fd, (cmd.strip() + "\n").encode("utf-8"))
    out = bytearray()
    deadline = time.monotonic() + wait_s
    while time.monotonic() < deadline:
        r, _, _ = select.select([fd], [], [], 0.05)
        if r:
            try:
                out.extend(read_chunk(fd, 4096))
            except BlockingIOError:
                pass
    text = out.decode("utf-8", errors="replace").strip()
    if text:
        print(text)
    return text


def encode_png_rgb(width: int, height: int, rgb_bytes: bytes) -> bytes:
    def chunk(tag: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    stride = width * 3
    raw = bytearray()
    for y in range(height):
        raw.append(0)
        raw.extend(rgb_bytes[y * stride : (y + 1) * stride])

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    idat = zlib.compress(bytes(raw), level=6)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", idat) + chunk(b"IEND", b"")


def rgb565_to_rgb888(payload: bytes, w: int, h: int) -> bytes:
    r5 = [(i * 255 + 15) // 31 for i in range(32)]
    g6 = [(i * 255 + 31) // 63 for i in range(64)]
    rgb = bytearray(w * h * 3)
    j = 0
    for i in range(0, len(payload), 2):
        v = payload[i] | (payload[i + 1] << 8)
        rgb[j] = r5[(v >> 11) & 31]
        rgb[j + 1] = g6[(v >> 5) & 63]
        rgb[j + 2] = r5[v & 31]
        j += 3
    return bytes(rgb)


def capture_png(fd: int, out_path: str) -> None:
    termios.tcflush(fd, termios.TCIFLUSH)
    t0 = time.monotonic()
    write_all(fd, b"SNAP\n")
    first = read_until_magic(fd, timeout=5.0)
    if len(first) < HDR_SIZE:
        first += read_exact(fd, HDR_SIZE - len(first), timeout=3.0)
    hdr_bytes = first[:HDR_SIZE]
    extra = first[HDR_SIZE:]
    magic, w, h, tab, sel, bo, master, payload_len, expected_crc = struct.unpack(HDR_FMT, hdr_bytes)
    if magic != MAGIC or (w, h) != (800, 480) or payload_len != w * h * 2:
        raise ValueError(f"Invalid LIGHTFB1 header: {w}x{h}, {payload_len} bytes")

    if len(extra) < payload_len:
        payload = extra + read_exact(fd, payload_len - len(extra), timeout=15.0)
    else:
        payload = extra[:payload_len]

    actual_crc = zlib.crc32(payload) & 0xFFFFFFFF
    dt = time.monotonic() - t0
    if actual_crc != expected_crc:
        raise ValueError(f"CRC mismatch: got=0x{actual_crc:08X} expected=0x{expected_crc:08X}")

    rgb = rgb565_to_rgb888(payload, w, h)
    png = encode_png_rgb(w, h, rgb)
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    with open(out_path, "wb") as f:
        f.write(png)
    print(f"[SNAP] OK {w}x{h} tab={tab} sel={sel} bo={bo} master={master}% CRC=0x{actual_crc:08X} ({dt:.2f}s) -> {out_path}")


def measure_refresh(fd: int, seconds: float) -> None:
    """Report panel scan rate separately from new UI frames, using board time."""
    def sample():
        reply = send_cmd(fd, "STATE", wait_s=0.35)
        for line in reply.splitlines():
            if line.startswith("STATE "):
                return json.loads(line[6:])
        raise RuntimeError("No STATE response from board")

    start = sample()
    time.sleep(seconds)
    end = sample()
    elapsed = (end["t_ms"] - start["t_ms"]) / 1000
    if elapsed <= 0:
        raise RuntimeError("Board reset or clock wrapped during measurement")

    def delta(key):
        return (end[key] - start[key]) & 0xFFFFFFFF

    print(f"[DISPLAY] {elapsed:.2f}s  panel={delta('vsync') / elapsed:.2f} Hz  "
          f"UI={delta('flips') / elapsed:.2f} fps  touch={delta('reads') / elapsed:.2f} Hz  "
          f"scans={delta('vsync')}  completed={delta('frames')}  timeouts={delta('timeouts')}")


def main() -> None:
    ap = argparse.ArgumentParser(description="Closed-loop screen capture & remote touch debug tool")
    ap.add_argument("-p", "--port", default="/dev/cu.usbmodem31101")
    ap.add_argument("-o", "--output", default="", help="Output PNG path (triggers SNAP)")
    ap.add_argument("--cmd", action="append", default=[], help="Command to execute before capture (repeatable)")
    ap.add_argument("--delay", type=float, default=0.25, help="Delay after each --cmd (seconds)")
    ap.add_argument("--state", action="store_true", help="Print board STATE JSON")
    ap.add_argument("--refresh", type=float, default=0.0, metavar="SECONDS",
                    help="Measure scan, UI submission and touch polling rates")
    ap.add_argument("--monitor", type=float, default=0.0, help="Monitor serial logs for N seconds")
    args = ap.parse_args()

    fd = open_serial(args.port)
    try:
        for cmd in args.cmd:
            wait = 1.6 if cmd.upper().startswith("LONGPRESS") else (0.5 if cmd.upper().startswith("DRAG") else args.delay)
            send_cmd(fd, cmd, wait_s=wait)

        if args.state:
            send_cmd(fd, "STATE", wait_s=0.35)

        if args.refresh > 0:
            measure_refresh(fd, args.refresh)

        if args.output:
            capture_png(fd, args.output)

        if args.monitor > 0:
            deadline = time.monotonic() + args.monitor
            while time.monotonic() < deadline:
                r, _, _ = select.select([fd], [], [], 0.2)
                if r:
                    try:
                        chunk = read_chunk(fd, 4096)
                        sys.stdout.write(chunk.decode("utf-8", errors="replace"))
                        sys.stdout.flush()
                    except BlockingIOError:
                        pass
    finally:
        os.close(fd)


if __name__ == "__main__":
    main()
