"""Inspect X3 partition metadata offline. This program never opens a serial port."""

import argparse
import binascii
from dataclasses import dataclass
import hashlib
from pathlib import Path
import struct

SECTOR = 4096
BLANK = b"\xff" * SECTOR
UNSET = 0xFFFFFFFF
APP_DESC = bytes.fromhex("3254cdab")


@dataclass(frozen=True)
class Slot:
    start: int
    size: int


@dataclass(frozen=True)
class Layout:
    otadata: int
    app: tuple[Slot, Slot]


def layout(table: bytes) -> Layout:
    if len(table) not in (0xC00, SECTOR):
        raise ValueError("Expected one ESP-IDF partition table")
    spans: list[tuple[int, int]] = []
    parts: dict[tuple[int, int], Slot] = {}
    for pos in range(0, 0xC00, 32):
        magic, kind, subtype, start, length, _, flags = struct.unpack_from(
            "<HBBII16sI", table, pos
        )
        if magic == 0xEBEB:
            if (
                table[pos + 16 : pos + 32]
                != hashlib.md5(table[:pos], usedforsecurity=False).digest()
            ):
                raise ValueError("Partition checksum mismatch")
            if table[pos + 32 : 0xC00].strip(b"\xff"):
                raise ValueError("Unexpected data after partition checksum")
            break
        if (
            magic != 0x50AA
            or start < 0x9000
            or start % SECTOR
            or not length
            or length % SECTOR
            or start + length > 0x1000000
        ):
            raise ValueError("Unrecognized partition metadata")
        if any(lo < start + length and hi > start for lo, hi in spans):
            raise ValueError("Overlapping partitions")
        spans.append((start, start + length))
        if kind == 0 and subtype not in (16, 17):
            raise ValueError("Expected two app partitions and no factory app")
        if (kind, subtype) in ((0, 16), (0, 17), (1, 0)):
            if (kind, subtype) in parts or flags or (kind == 0 and start % 65536):
                raise ValueError("Unsupported application or OTA layout")
            parts[kind, subtype] = Slot(start, length)
    else:
        raise ValueError("Missing partition checksum")
    if set(parts) != {(0, 16), (0, 17), (1, 0)} or parts[1, 0].size != 2 * SECTOR:
        raise ValueError("Expected ota_0, ota_1 and two boot sectors")
    return Layout(parts[1, 0].start, (parts[0, 16], parts[0, 17]))


@dataclass(frozen=True)
class Selection:
    index: int
    sequence: int
    sector: int


def sequence_crc(seq: int) -> int:
    return binascii.crc32(struct.pack("<I", seq), UNSET) & UNSET


def select(data: bytes) -> Selection:
    if len(data) != 2 * SECTOR:
        raise ValueError("Wrong OTA data size")
    usable: list[Selection] = []
    for i in (0, 1):
        block = data[i * SECTOR : (i + 1) * SECTOR]
        # Arduino's boot_app0.bin seeds the unused copy with sequence 0.
        if block == BLANK or block == bytes(4) + BLANK[4:]:
            continue
        seq, state, checksum = struct.unpack_from("<I20xII", block)
        if (
            not 1 <= seq < UNSET
            or checksum != sequence_crc(seq)
            or block[32:] != BLANK[32:]
        ):
            raise ValueError("Unknown boot record or damaged sequence")
        if state in (3, 4):
            continue
        if state not in (2, UNSET):
            raise ValueError("OTA confirmation is still pending")
        usable.append(Selection((seq - 1) % 2, seq, i))
    if not usable:
        if data != BLANK * 2:
            raise ValueError("No valid boot selection")
        return Selection(0, 0, -1)
    if len(usable) == 2 and usable[0].sequence == usable[1].sequence:
        raise ValueError("Duplicate boot sequence")
    return max(usable, key=lambda s: s.sequence)


def next_record(data: bytes) -> tuple[int, bytes]:
    # Match ESP-IDF otatool's sequence convention. Only replace the older
    # 4 KiB copy. Keep the selected app and its boot record intact.
    old = select(data)
    seq = old.sequence + 1 if old.sequence else 2
    if seq >= UNSET:
        raise ValueError("Sequence exhausted")
    record = bytearray(BLANK)
    struct.pack_into("<I", record, 0, seq)
    struct.pack_into("<I", record, 28, sequence_crc(seq))
    offset = SECTOR if old.sector == 0 else 0
    after = data[:offset] + bytes(record) + data[offset + SECTOR :]
    if select(after).index != 1 - old.index:
        raise ValueError("Boot record self-check failed")
    return offset, bytes(record)


def image_length(app: bytes) -> int:
    if (
        len(app) < 256
        or app[0] != 0xE9
        or app[12:14] != b"\x05\x00"
        or not 1 <= app[1] <= 16
        or app[32:36] != APP_DESC
    ):
        raise ValueError("Expected a C3 application")
    pos = 24
    checksum = 0xEF
    for _ in range(app[1]):
        if pos + 8 > len(app):
            raise ValueError("Short segment header")
        length = struct.unpack_from("<I", app, pos + 4)[0]
        pos += 8
        if length % 4 or length > len(app) - pos:
            raise ValueError("Invalid application segment")
        for b in memoryview(app)[pos : pos + length]:
            checksum ^= b
        pos += length
    end = (pos // 16 + 1) * 16
    if end > len(app) or app[end - 1] != checksum:
        raise ValueError("Application checksum mismatch")
    if app[23] != 1 or hashlib.sha256(app[:end]).digest() != app[end : end + 32]:
        raise ValueError("Missing or invalid application hash")
    return end + 32


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "directory",
        type=Path,
        help="Backup folder containing partitions.bin and otadata.bin",
    )
    parser.add_argument(
        "--prepare",
        action="store_true",
        help="Save an offline next-boot sector after checking both apps",
    )
    options = parser.parse_args()
    folder = options.directory
    board = layout((folder / "partitions.bin").read_bytes())
    data = (folder / "otadata.bin").read_bytes()
    current = select(data)
    for i, part in enumerate(board.app):
        print(
            f"ota_{i} start={part.start:#x} size={part.size:#x} {'selected' if i == current.index else 'inactive'}"
        )
    shift, record = next_record(data)
    print(
        f"Current sequence {current.sequence}, next record at {board.otadata + shift:#x}"
    )
    if options.prepare:
        app = (
            Path(__file__).resolve().parents[1] / "dist" / "astroink-x3.bin"
        ).read_bytes()
        old = (folder / "selected.bin").read_bytes()
        length = image_length(old)
        if (
            length > board.app[current.index].size
            or image_length(app) != len(app)
            or len(app) > board.app[1 - current.index].size
        ):
            raise ValueError("Application length does not match layout")
        if b"ASTRO connected" not in app or b"ASTRO connected" in old[:length]:
            raise ValueError("Unexpected old or new application")
        print(
            f"Selected app {length} bytes, SHA-256 {hashlib.sha256(old[:length]).hexdigest()}"
        )
        with (folder / "next-boot.bin").open("xb") as out:
            out.write(record)


if __name__ == "__main__":
    main()
