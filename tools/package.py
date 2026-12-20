"""Check the compiler output and export an X3 application image. Never talk to a serial port."""

import hashlib
import os
from pathlib import Path
import re
import subprocess


ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / ".pio" / "build" / "x3"
BINARY = "astroink-x3.bin"


def check_header(app: bytes) -> None:
    if not 256 < len(app) <= 0x640000:
        raise ValueError("Wrong size for the X3 application partition")
    if (
        app[0] != 0xE9
        or not 1 <= app[1] <= 16
        or app[2] != 2
        or app[3] >> 4 != 4
        or int.from_bytes(app[12:14], "little") != 5
        or app[23] != 1
        or app[32:36] != bytes.fromhex("3254cdab")
    ):
        raise ValueError("Expected a hashed ESP32-C3 16 MB DIO application")
    if hashlib.sha256(app[:-32]).digest() != app[-32:]:
        raise ValueError("Bad application SHA-256")
    for mark in [
        b"ASTRO connected",
        b"ASTRO wake=",
        b"/latest.png?",
        b"/astro.json",
        b"AstroInk",
    ]:
        if mark not in app:
            raise ValueError("Expected AstroInk firmware")


def verify(core: Path, build: Path) -> bytes:
    elf = build / "firmware.elf"
    binary = build / "firmware.bin"
    data = binary.read_bytes()
    check_header(data)
    info = subprocess.check_output(
        [core / "penv/bin/esptool", "--chip", "esp32c3", "image-info", binary],
        text=True,
    )
    if (
        info.count("(valid)") != 2
        or hashlib.sha256(elf.read_bytes()).hexdigest() not in info
    ):
        raise ValueError("Firmware and ELF do not match")
    symbols = subprocess.check_output(
        [core / "packages/toolchain-riscv32-esp/bin/riscv32-esp-elf-nm", "-C", elf],
        text=True,
    )
    for name in (
        "astro::poll(",
        "astro::decode(",
        "astro::joinWifi(",
        "freeink::selectXteinkDevice()",
        "freeink::Uc8253X3Driver::begin(",
        "freeink::Uc8279Driver::begin(",
        "freeink::FreeInkDisplay::copyGrayscaleBuffers(",
        "esp_sleep_enable_timer_wakeup",
        "crosspoint_tinfl_decompress",
    ):
        if name not in symbols:
            raise ValueError(f"Firmware missing {name}")
    for name in ("retained", "timerWakes", "imageUpdates", "lastFrame"):
        if not re.search(
            r"^5000[0-9a-f]{4} [db] \(anonymous namespace\)::" + name + r"$",
            symbols,
            re.MULTILINE,
        ):
            raise ValueError(f"Missing RTC state or unexpected placement: {name}")
    return data


def main() -> None:
    data = verify(Path(os.environ["PLATFORMIO_CORE_DIR"]), BUILD)
    target = ROOT / "dist"
    target.mkdir(exist_ok=True)
    (target / BINARY).write_bytes(data)
    checksum = hashlib.sha256(data).hexdigest()
    (target / (BINARY + ".sha256")).write_text(f"{checksum}  {BINARY}\n")
    print(f"Verified {BINARY}, ESP32-C3, {len(data):,} bytes, SHA-256 {checksum}")


if __name__ == "__main__":
    main()
