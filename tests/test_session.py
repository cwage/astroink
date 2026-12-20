"""Offline end-to-end cases for the same poll and PNG code used on the X3."""

from collections.abc import Generator
import contextlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import unittest
import zlib

BINARY = (
    Path(sys.argv[1]).resolve()
    if len(sys.argv) > 1
    else Path(".build/native/session").resolve()
)
ROOT = "http://test.lan/frames"
STATS = ROOT + "/stats"


def chunk(kind: bytes, data: bytes) -> bytes:
    return (
        struct.pack(">I", len(data))
        + kind
        + data
        + struct.pack(">I", zlib.crc32(kind + data))
    )


def png(
    width: int = 55,
    height: int = 26,
    *,
    channels: int = 1,
    filter_id: int = 0,
    step: int = 1024,
    interlace: int = 0,
    extra: bytes = b"",
    partial: bool = False,
) -> bytes:
    header = struct.pack(
        ">IIBBBBB", width, height, 8, 2 if channels == 3 else 0, 0, 0, interlace
    )
    # A constant field exercises all five scanline filters, including
    # the previous-row and previous-pixel edges of each RGB component.
    payload = bytearray()
    for y in range(height):
        payload.append(filter_id)
        if filter_id == 0:
            payload.extend(bytes([120]) * (width * channels))
        elif filter_id == 2:
            payload.extend(bytes([0 if y else 120]) * (width * channels))
        else:
            for x in range(width):
                west = 120 if x else 0
                north = 120 if y else 0
                prediction = (
                    west
                    if filter_id == 1
                    else (west + north) // 2
                    if filter_id == 3
                    else max(west, north)
                )
                payload.extend(bytes([120 - prediction]) * channels)
    data = zlib.compress(payload + extra)
    if partial:
        data = data[:-2]
    pieces = b"".join(
        chunk(b"IDAT", data[i : i + step]) for i in range(0, len(data), step)
    )
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", header)
        + chunk(b"tEXt", b"label\x00sky")
        + pieces
        + chunk(b"IEND", b"")
    )


def meta(n: int, time: int = 100) -> bytes:
    return json.dumps(dict(n=n, mtime=time, name="ic5070_SII.fits", stars=33)).encode()


def photo(n: int) -> str:
    return f"{ROOT}/latest.png?{n}"


Reply = tuple[str, bytes]


class Session:
    def __init__(self, proc: subprocess.Popen[bytes]):
        self.proc = proc

    def poll(self, *replies: Reply) -> list[str]:
        stdin = self.proc.stdin
        stdout = self.proc.stdout
        assert stdin and stdout
        stdin.write(b"poll\n")
        stdin.flush()
        for url, body in replies:
            actual = stdout.readline().decode().strip()
            if actual != "GET " + url:
                raise AssertionError(f"Expected {url}, got {actual}")
            stdin.write(f"{len(body)}\n".encode() + body)
            stdin.flush()
        result = stdout.readline().decode().strip().split(" ", 5)
        if not result or result[0] != "RESULT":
            raise AssertionError(result)
        return result[1:]


@contextlib.contextmanager
def session(
    url: str = ROOT, view: str = "stats", rotate: bool = False
) -> Generator[Session, None, None]:
    cfg = json.dumps(dict(url=url, view=view, rotate=rotate))
    with subprocess.Popen(
        [str(BINARY), cfg], stdin=subprocess.PIPE, stdout=subprocess.PIPE
    ) as proc:
        try:
            yield Session(proc)
        finally:
            assert proc.stdin
            proc.stdin.close()
            if proc.wait(timeout=5) != 0:
                raise RuntimeError("session failed")


class PollTests(unittest.TestCase):
    def test_minimal_feed(self) -> None:
        with session() as s:
            self.assertEqual(s.poll((STATS, b'{"n":0}'))[0], "2")
            stats = (STATS, b'{"n":1}')
            self.assertEqual(s.poll(stats, (photo(1), png()), stats)[:2], ["0", "1"])
            self.assertEqual(s.poll(stats)[:2], ["1", "1"])

    def test_stable_then_repeat_and_restart(self) -> None:
        with session() as s:
            first = s.poll((STATS, meta(13)), (photo(13), png()), (STATS, meta(13)))
            self.assertEqual(first[:2], ["0", "13"])
            self.assertEqual(s.poll((STATS, meta(13)))[:3], ["1", "13", first[2]])
            restarted = s.poll(
                (STATS, meta(13, 102)), (photo(13), png()), (STATS, meta(13, 102))
            )
            self.assertEqual(restarted[:2], ["0", "13"])
            self.assertNotEqual(restarted[2], first[2])

    def test_changed_during_download(self) -> None:
        with session() as s:
            newest = s.poll(
                (STATS, meta(3)),
                (photo(3), png()),
                (STATS, meta(4)),
                (photo(4), png()),
                (STATS, meta(4)),
            )
            self.assertEqual(newest[:2], ["0", "4"])
            busy = s.poll(
                (STATS, meta(5)),
                (photo(5), png()),
                (STATS, meta(6)),
                (photo(6), png()),
                (STATS, meta(7)),
            )
            self.assertEqual(busy[0], "6")
            self.assertEqual(busy[2], newest[2])

    def test_retain_good_image(self) -> None:
        with session() as s:
            stored = s.poll((STATS, meta(1)), (photo(1), png()), (STATS, meta(1)))[2]
            for body, status in (
                (b"", "3"),
                (b"not json", "4"),
                (meta(0), "2"),
                (b"x" * 4097, "4"),
            ):
                r = s.poll((STATS, body))
                self.assertEqual((r[0], r[2]), (status, stored))
            damaged = bytearray(png())
            damaged[-1] ^= 1
            for broken in (
                b"abc",
                png()[:-7],
                bytes(damaged),
                png(filter_id=5),
                png(extra=b"x"),
                png(interlace=1),
                png(width=2049),
                png(width=0),
                png(partial=True),
                png() + b"x",
            ):
                reply = s.poll((STATS, meta(2)), (photo(2), broken))
                self.assertEqual((reply[0], reply[2]), ("5", stored))
            self.assertEqual(
                s.poll((STATS, meta(2)), (photo(2), png()), (STATS, meta(2)))[:2],
                ["0", "2"],
            )

    def test_filters_and_sizes(self) -> None:
        url = ROOT + "/test.png"
        with session(url) as s:
            hashes = set()
            for channels in (1, 3):
                for kind in range(5):
                    image = png(channels=channels, filter_id=kind, step=1)
                    reply = s.poll((url, image))
                    self.assertEqual(reply[0], "0")
                    hashes.add(reply[3])
                    self.assertEqual(s.poll((url, image))[0], "1")
            self.assertEqual(len(hashes), 1)
            for w, h in [(1, 1), (1, 2048), (2048, 1), (1164, 880), (2048, 2048)]:
                self.assertEqual(
                    s.poll((url, png(width=w, height=h, step=251)))[0], "0"
                )

    def test_views_differ(self) -> None:
        frames = set()
        for view, rotate in [
            ("stats", False),
            ("stats", True),
            ("photo", False),
            ("negative", False),
        ]:
            with session(view=view, rotate=rotate) as s:
                r = s.poll((STATS, meta(1)), (photo(1), png()), (STATS, meta(1)))
                self.assertEqual(r[0], "0")
                frames.add(r[3])
        self.assertEqual(len(frames), 4)


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])
