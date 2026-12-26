"""Watch an X3 or X4 Pro across USB reconnects on Linux, without sending serial commands."""

import argparse
import os
from pathlib import Path
import re
from select import select
import subprocess
import termios
import time
import tty


def device(serial: str) -> Path | None:
    for port in Path("/dev").glob("ttyACM[0-9]*"):
        result = subprocess.run(
            ["udevadm", "info", "--query=property", "--name", str(port)],
            capture_output=True,
            text=True,
        )
        if result.returncode:
            continue
        if {
            "ID_VENDOR_ID=303a",
            "ID_MODEL_ID=1001",
            f"ID_SERIAL_SHORT={serial.upper()}",
        }.issubset(result.stdout.splitlines()):
            return port
    return None


def status(line: bytes) -> str | None:
    # Never print a general console transcript. The firmware's status messages
    # contain only counters, fixed descriptions and no network profile values.
    if re.fullmatch(rb"ASTRO [A-Za-z0-9 =./_-]{1,95}", line):
        return line.decode("ascii")
    # The X4 Pro screen logs through CrossPoint as "[ms] [INF] [AST] text".
    hosted = re.fullmatch(
        rb"\[\d+\] \[(?:INF|ERR)\] \[AST\] ([A-Za-z0-9 =./_-]{1,95})", line
    )
    if hosted:
        return "ASTRO " + hosted[1].decode("ascii")
    for prefix in (
        b"ESP-ROM:",
        b"Guru Meditation",
        b"Brownout",
        b"assert failed",
        b"abort()",
        b"Stack canary",
        b"Invalid header",
    ):
        if line.startswith(prefix):
            return prefix.decode("ascii").rstrip(":")
    boot = re.match(rb"rst:(0x[0-9a-fA-F]+)\s*\(([A-Z0-9_]+)\)", line)
    if boot:
        return "Reset " + boot[2].decode("ascii")
    return None


def report(message: str) -> None:
    print(time.strftime("%H:%M:%S"), message, flush=True)


def listen(port: Path, deadline: float) -> None:
    fd = os.open(port, os.O_RDONLY | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        tty.setraw(fd, termios.TCSANOW)
        attrs = termios.tcgetattr(fd)
        attrs[4] = attrs[5] = termios.B115200
        attrs[2] &= ~termios.CRTSCTS
        termios.tcsetattr(fd, termios.TCSANOW, attrs)
        report(f"Listening on {port}")
        tail = b""
        alive = False
        while time.monotonic() < deadline:
            if not select([fd], [], [], 0.2)[0]:
                continue
            try:
                chunk = os.read(fd, 2048)
            except BlockingIOError:
                continue
            if not chunk:
                break
            lines = (tail + chunk).split(b"\n")
            tail = lines.pop()[-256:]
            for line in lines:
                line = line.strip(b"\0\r ")
                msg = status(line)
                if msg is not None:
                    report(msg)
                elif not alive and re.match(rb"\[\d+\] \[[A-Z]{3}\] \[[A-Z]+\] ", line):
                    # Proof of life from CrossPoint, without repeating what it said.
                    alive = True
                    report("Reader log is running")
    finally:
        os.close(fd)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "serial", help="The reader's USB serial number, including colons"
    )
    parser.add_argument("--seconds", type=int, default=110)
    args = parser.parse_args()
    if not re.fullmatch(r"(?:[0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}", args.serial):
        parser.error("Use the six-byte USB serial number")
    if not 1 <= args.seconds <= 3600:
        parser.error("Choose a duration from 1 to 3600 seconds")
    deadline = time.monotonic() + args.seconds
    while time.monotonic() < deadline:
        port = device(args.serial)
        if port:
            try:
                listen(port, deadline)
            except (OSError, termios.error) as exc:
                report(f"USB connection closed ({exc})")
            if time.monotonic() < deadline:
                report("Waiting for the next wake")
        time.sleep(0.15)


if __name__ == "__main__":
    main()
