import os
import struct
import tempfile
import unittest
import zlib
from pathlib import Path
from unittest.mock import patch

from tools import debug_console as console


class CaptureTests(unittest.TestCase):
    def test_disconnect(self):
        read_fd, write_fd = os.pipe()
        os.close(write_fd)
        self.addCleanup(os.close, read_fd)
        for read in (console.read_until_magic, lambda fd: console.read_exact(fd, 8)):
            with self.assertRaises(ConnectionError):
                read(read_fd)

    @patch.object(console.termios, "tcflush")
    @patch.object(console, "write_all")
    @patch.object(console, "read_until_magic")
    @patch.object(console, "read_exact")
    def test_capture(self, read, first, write, flush):
        payload = bytes(800 * 480 * 2)
        header = struct.pack(console.HDR_FMT, console.MAGIC, 800, 480, 0, 0, 0, 100,
                             len(payload), zlib.crc32(payload))
        with tempfile.TemporaryDirectory() as tmp:
            output = Path(tmp) / "screen.png"
            first.return_value = header[:16] + bytes(8)
            with self.assertRaisesRegex(ValueError, "header"):
                console.capture_png(1, output)
            read.assert_not_called()
            first.return_value = header + b'\xff' + payload[1:]
            with self.assertRaisesRegex(ValueError, "CRC"):
                console.capture_png(1, output)
            self.assertFalse(output.exists())
            first.return_value = header[:10]
            read.side_effect = [header[10:], payload]
            console.capture_png(1, output)
            self.assertEqual(output.read_bytes()[16:24], struct.pack(">II", 800, 480))
            write.assert_called_with(1, b"SNAP\n")
