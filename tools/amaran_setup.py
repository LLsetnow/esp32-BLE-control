#!/usr/bin/env python3
"""
Amaran Sidus Mesh zero-recompile provisioning tool for ESP32-S3-Touch-LCD-4.3.

Extracts NetKey, AppKey, and fixture unicast addresses from Amaran Desktop's
`amaran.db` SQLite database (or takes manual CLI keys) and pushes them directly
to the ESP32-S3 NVS over USB-Serial/JTAG.
"""
from __future__ import annotations

import argparse
import glob
import os
import select
import sqlite3
import sys
import termios
import time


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


def send_cmd(fd: int, cmd: str, wait_s: float = 0.4) -> str:
    termios.tcflush(fd, termios.TCIFLUSH)
    data = (cmd.strip() + "\n").encode("utf-8")
    os.write(fd, data)
    out = bytearray()
    deadline = time.time() + wait_s
    while time.time() < deadline:
        r, _, _ = select.select([fd], [], [], 0.05)
        if r:
            try:
                chunk = os.read(fd, 4096)
                if chunk:
                    out.extend(chunk)
            except BlockingIOError:
                pass
    return out.decode("utf-8", errors="replace").strip()


def find_amaran_db() -> str | None:
    patterns = [
        os.path.expanduser("~/Library/Application Support/amaran Desktop/*/amaran.db"),
        os.path.expanduser("~/Library/Application Support/amaran Desktop/amaran.db"),
        os.path.expanduser("~/Library/Application Support/Amaran*/*/amaran.db"),
    ]
    for pat in patterns:
        hits = glob.glob(pat)
        if hits:
            return hits[0]
    return None


def extract_from_db(db_path: str):
    conn = sqlite3.connect(f"file:{db_path}?mode=ro", uri=True)
    cur = conn.cursor()
    row = cur.execute("SELECT net_key, app_key FROM mesh LIMIT 1").fetchone()
    if not row or not row[0] or not row[1]:
        raise RuntimeError("Could not read net_key / app_key from `mesh` table")
    net_key = row[0].strip().upper()
    app_key = row[1].strip().upper()

    lights = []
    for mac, addr, name in cur.execute(
        "SELECT mac_address, node_address, name FROM fixtures WHERE node_address > 1 ORDER BY node_address"
    ):
        if addr is None or int(addr) < 2:
            continue
        lights.append({
            "addr": int(addr),
            "mac": (mac or "").strip(),
            "name": (name or f"Amaran {addr}").strip(),
        })
    conn.close()
    return net_key, app_key, lights


def main() -> None:
    ap = argparse.ArgumentParser(description="Provision Amaran Sidus Mesh keys & light addresses to ESP32-S3 NVS")
    ap.add_argument("-p", "--port", default="/dev/cu.usbmodem31101")
    ap.add_argument("--db", default="", help="Path to amaran.db (auto-detected on macOS if omitted)")
    ap.add_argument("--net-key", default="", help="32-char hex NetKey (manual mode)")
    ap.add_argument("--app-key", default="", help="32-char hex AppKey (manual mode)")
    ap.add_argument("--iv", default="0", help="Initial IV index in hex (default 0)")
    ap.add_argument("--node-addr", default="0010", help="ESP32 own unicast address in hex (default 0010)")
    ap.add_argument("--light", action="append", default=[], help="Map slot: '0=2:300c 主灯' or '0=0x0002' (repeatable)")
    ap.add_argument("--poll", action="store_true", help="Poll fixtures immediately after provisioning")
    args = ap.parse_args()

    net_key = args.net_key.strip().upper()
    app_key = args.app_key.strip().upper()
    lights = []

    if not net_key or not app_key:
        db_path = args.db or find_amaran_db()
        if not db_path or not os.path.exists(db_path):
            print("未找到 amaran.db。请使用以下任一方式导入密钥：")
            print("  1) 指定数据库路径: python3 tools/amaran_setup.py --db /path/to/amaran.db")
            print("  2) 手动传入密钥:   python3 tools/amaran_setup.py --net-key <32位HEX> --app-key <32位HEX> --light '0=2:300c 主灯' --light '1=4:Pano 120c' --light '2=6:25c 轮廓灯'")
            sys.exit(1)
        print(f"[DB] 读取 {db_path}")
        net_key, app_key, lights = extract_from_db(db_path)
        print(f"[DB] 提取成功: NetKey={net_key[:6]}...{net_key[-4:]}, AppKey={app_key[:6]}...{app_key[-4:]}, 灯具数={len(lights)}")
        for idx, l in enumerate(lights[:3]):
            print(f"     Slot {idx}: addr=0x{l['addr']:04X} ({l['addr']}) name={l['name']} mac={l['mac']}")

    if len(net_key) != 32 or len(app_key) != 32:
        raise SystemExit("NetKey 和 AppKey 必须均为 32 位十六进制字符串")

    fd = open_serial(args.port)
    try:
        print("[USB] 发送 MESH CFG (密钥写入 NVS 并立即启用 Sidus Mesh)...")
        resp = send_cmd(fd, f"MESH CFG {net_key} {app_key} {args.iv} {args.node_addr}", wait_s=0.8)
        print(resp)

        # Apply DB lights (first 3 slots) unless overridden by --light
        for idx, l in enumerate(lights[:3]):
            r = send_cmd(fd, f"MESH LIGHT {idx} 0x{l['addr']:04X} {l['name']}", wait_s=0.3)
            print(r)

        for auto_idx, spec in enumerate(args.light):
            # format: slot=addr[:name] or addr[:name]
            if "=" in spec:
                slot_s, rest = spec.split("=", 1)
                slot = int(slot_s)
            else:
                slot = auto_idx
                rest = spec
            if ":" in rest:
                addr_s, name = rest.split(":", 1)
                cmd = f"MESH LIGHT {slot} {addr_s.strip()} {name.strip()}"
            else:
                cmd = f"MESH LIGHT {slot} {rest.strip()}"
            print(send_cmd(fd, cmd, wait_s=0.3))

        if args.poll:
            print("[USB] 发送状态轮询 MESH POLL...")
            print(send_cmd(fd, "MESH POLL", wait_s=0.6))

        print("[USB] 当前 Mesh 状态:")
        print(send_cmd(fd, "MESH STATUS", wait_s=0.4))
    finally:
        os.close(fd)


if __name__ == "__main__":
    main()
