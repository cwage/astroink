"""Build CrossPoint 2.1.0 for the X4 Pro with the AstroInk screen. Never uploads.

The pinned sources are fetched once, checked against their digests and staged
under .build/reader. The result is an application image for the reader's
selected slot. It contains no bootloader and no partition table.
"""

import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile

from camera import camera_url
import reader

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / ".build"
STAGE = BUILD / "reader"
IMAGE = "crosspoint-2.1.0-astroink-x4pro.bin"
# Stock CrossPoint gives each application slot 0x640000 bytes.
SLOT = 0x640000
SOURCES = {
    "crosspoint": (
        "crosspoint-reader/crosspoint-reader",
        "67cd59b8ee37008f0d766fd36ee4be4cebf0fb50",  # 2.1.0
        "d49c0fadafbef5ee7a85804b988c476b6b4ae3aa5814e0a440c2bd84ff45212a",
    ),
    "freeink": (
        "Free-Ink/freeink-sdk",
        "f588436f25c226d4d9e9de53ab042d1871a885ac",
        "e1d4f42cb74e87945a339c353c74a3180416a3f9705d9e971a242228316f55cd",
    ),
    "JPEGDEC": (
        "bitbank2/JPEGDEC",
        "86282979224c8a32fd51e091ed5a35b0c699a52b",
        "ce1cb7641c64a338f1f8599ddde2335e9c00b80fafe580eaf3841fb7269a434b",
    ),
    "AnimatedGIF": (
        "bitbank2/AnimatedGIF",
        "67cfacafe12ef4926c7713342c57d2a4af040e5e",
        "273fc39969c2c1144644c8d1d2f6c70b5506f5267c537692ecad57f4e6997e72",
    ),
}


def source(name: str) -> Path:
    repo, commit, expected = SOURCES[name]
    cache = BUILD / "downloads"
    cache.mkdir(parents=True, exist_ok=True)
    archive = cache / (name + ".tar.gz")
    if not archive.exists():
        url = f"https://codeload.github.com/{repo}/tar.gz/{commit}"
        with tempfile.NamedTemporaryFile(dir=cache) as tmp:
            subprocess.run(
                ["curl", "-q", "-fsSL", "--retry", "3", url], stdout=tmp, check=True
            )
            tmp.flush()
            if hashlib.sha256(Path(tmp.name).read_bytes()).hexdigest() != expected:
                raise ValueError(f"Unexpected archive digest for {name}")
            shutil.copyfile(tmp.name, archive)
    if hashlib.sha256(archive.read_bytes()).hexdigest() != expected:
        raise ValueError(f"Unexpected archive digest for {archive}")
    dest = cache / (name + "-" + commit)
    if not dest.exists():
        with (
            tempfile.TemporaryDirectory(dir=cache) as stage,
            tarfile.open(archive) as tar,
        ):
            tar.extractall(stage, filter="data")
            (folder,) = Path(stage).iterdir()
            folder.rename(dest)
    return dest


def write_changed(path: Path, data: str) -> None:
    if not path.exists() or path.read_text() != data:
        path.write_text(data)


def replace_once(text: str, old: str, new: str) -> str:
    if text.count(old) != 1:
        raise ValueError(f"Unexpected CrossPoint source at {old!r}")
    return text.replace(old, new)


def stage(url: str) -> None:
    stock = source("crosspoint")
    if not STAGE.exists():
        shutil.copytree(stock, STAGE, symlinks=True)
    if not (STAGE / "freeink-sdk/libs").is_dir():
        shutil.copytree(
            source("freeink"),
            STAGE / "freeink-sdk",
            dirs_exist_ok=True,
            symlinks=True,
        )
    ini = (stock / "platformio.ini").read_text()
    for lib in ("JPEGDEC", "AnimatedGIF"):
        repo, commit, _ = SOURCES[lib]
        ini = replace_once(
            ini, f"https://github.com/{repo}.git#{commit}", source(lib).as_uri()
        )
    ini = replace_once(ini, "version = 2.1.0\n", "version = 2.1.0-astroink\n")
    write_changed(STAGE / "platformio.ini", reader.flags(ini))
    # Always start from the stock text so a second run does not patch twice.
    edited = reader.patch({name: (stock / name).read_text() for name in reader.FILES})
    for name, text in edited.items():
        write_changed(STAGE / name, text)
    reader.install(STAGE, url)


def verify(folder: Path, core: Path) -> bytes:
    image = (folder / "firmware.bin").read_bytes()
    if len(image) > SLOT:
        raise ValueError("Application exceeds the stock X4 Pro slot")
    elf = folder / "firmware.elf"
    info = subprocess.check_output(
        [
            core / "penv/bin/esptool",
            "--chip",
            "esp32s3",
            "image-info",
            elf.with_suffix(".bin"),
        ],
        text=True,
    )
    if (
        "Chip ID: 9 (ESP32-S3)" not in info
        or "Flash size: 16MB" not in info
        or info.count("(valid)") != 2
        or hashlib.sha256(elf.read_bytes()).hexdigest() not in info
    ):
        raise ValueError("Application header, checksum or ELF digest mismatch")
    nm = core / "packages/toolchain-xtensa-esp-elf/bin/xtensa-esp-elf-nm"
    symbols = subprocess.check_output([nm, "-C", "--defined-only", elf], text=True)
    for name in reader.SYMBOLS:
        if f" {name}" not in symbols:
            raise ValueError(f"Missing AstroInk code in ELF: {name}")
    return image


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--prepare", action="store_true", help="only stage the build tree"
    )
    args = parser.parse_args()
    url = camera_url()
    if url:
        print("Private build: the firmware will contain your camera URL.")
    stage(url)
    if args.prepare:
        return
    core = Path(os.environ.setdefault("PLATFORMIO_CORE_DIR", str(BUILD / "pio")))
    os.environ["PLATFORMIO_SETTING_ENABLE_TELEMETRY"] = "no"
    # CrossPoint's pre-build hook edits a wolfSSL settings file that must be on
    # disk before SCons starts. Install the packages first on a fresh tree.
    settings = (
        STAGE / ".pio/libdeps" / reader.ENV / "Arduino-wolfSSL/src/user_settings.h"
    )
    if not settings.is_file():
        subprocess.run(
            ["pio", "pkg", "install", "-e", reader.ENV], cwd=STAGE, check=True
        )
    subprocess.run(["pio", "run", "-e", reader.ENV], cwd=STAGE, check=True)
    image = verify(STAGE / ".pio/build" / reader.ENV, core)
    dest = ROOT / "dist" / IMAGE
    dest.parent.mkdir(exist_ok=True)
    dest.write_bytes(image)
    digest = hashlib.sha256(image).hexdigest()
    dest.with_name(IMAGE + ".sha256").write_text(f"{digest}  {IMAGE}\n")
    print(f"Application only: {dest} ({len(image)} bytes, {SLOT - len(image)} spare)")
    print(f"SHA-256 {digest}")


if __name__ == "__main__":
    main()
