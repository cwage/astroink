"""Offline OTA selection tests. No serial device is accessed."""

import hashlib
from pathlib import Path
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import slots  # noqa: E402


def record(seq: int, state: int = slots.UNSET) -> bytes:
    return (
        struct.pack("<I20sII", seq, b"\xff" * 20, state, slots.sequence_crc(seq))
        + slots.BLANK[32:]
    )


def table(second: int = 0x780000) -> bytes:
    entries = b"".join(
        struct.pack("<HBBII16sI", 0x50AA, kind, subtype, offset, length, b"", 0)
        for kind, subtype, offset, length in [
            (1, 2, 0x9000, 0x5000),
            (1, 0, 0xE000, 0x2000),
            (0, 16, 0x10000, 0x640000),
            (0, 17, second, 0x640000),
        ]
    )
    end = (
        b"\xeb\xeb"
        + b"\xff" * 14
        + hashlib.md5(entries, usedforsecurity=False).digest()
    )
    return (entries + end).ljust(slots.SECTOR, b"\xff")


class SlotTests(unittest.TestCase):
    def test_layout(self) -> None:
        board = slots.layout(table())
        self.assertEqual(board.otadata, 0xE000)
        self.assertEqual(board.app[1].start, 0x780000)
        self.assertEqual(slots.layout(table(0x650000)).app[1].start, 0x650000)
        for malformed in [
            table(0x10000),
            table(0x780001),
            table()[:50],
            table(0xF00000),
            table()[:15] + b"X" + table()[16:],
        ]:
            with self.assertRaises(ValueError):
                slots.layout(malformed)

    def test_reference(self) -> None:
        self.assertEqual(slots.sequence_crc(1), 0x4743989A)
        data = record(1) + bytes(4) + slots.BLANK[4:]
        self.assertEqual(slots.select(data), slots.Selection(0, 1, 0))
        self.assertEqual(slots.next_record(data), (4096, record(2)))

    def test_flip(self) -> None:
        data = slots.BLANK * 2
        for index in range(18):
            before = slots.select(data)
            self.assertEqual(before.index, index % 2)
            offset, sector = slots.next_record(data)
            self.assertNotEqual(offset, before.sector * slots.SECTOR)
            result = data[:offset] + sector + data[offset + slots.SECTOR :]
            after = slots.select(result)
            self.assertEqual(after.index, 1 - before.index)
            self.assertGreater(after.sequence, before.sequence)
            self.assertEqual(result[:offset], data[:offset])
            self.assertEqual(
                result[offset + slots.SECTOR :], data[offset + slots.SECTOR :]
            )
            data = result

    def test_refuse(self) -> None:
        for malformed in [
            slots.BLANK,
            record(9) + record(9),
            record(1) + record(2, 1),
            record(3, 0) + slots.BLANK,
            record(4) + bytes(4096),
            record(0xFFFFFFFE) + slots.BLANK,
            record(5)[:28] + b"bad!" + slots.BLANK[32:] + slots.BLANK,
        ]:
            with self.assertRaises(ValueError):
                slots.next_record(malformed)
        self.assertEqual(slots.select(record(2, 2) + record(3, 4)).index, 1)

    def test_app(self) -> None:
        header = bytearray(24)
        header[:2] = bytes([0xE9, 1])
        header[12] = 5
        header[23] = 1
        payload = slots.APP_DESC + bytes(252)
        check = 0xEF
        for b in payload:
            check ^= b
        body = (
            bytes(header)
            + struct.pack("<II", 0x3C000020, len(payload))
            + payload
            + bytes(15)
            + bytes([check])
        )
        app = body + hashlib.sha256(body).digest()
        self.assertEqual(slots.image_length(app + slots.BLANK), len(app))
        for invalid in [
            app[:-1],
            app[:12] + b"\x09" + app[13:],
            app[:150] + b"X" + app[151:],
        ]:
            with self.assertRaises(ValueError):
                slots.image_length(invalid)


if __name__ == "__main__":
    unittest.main()
