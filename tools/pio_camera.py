"""Regenerate the ignored camera header on every PlatformIO build."""

from pathlib import Path
import sys

from SCons.Script import Dir  # type: ignore[import-not-found]

root = Path(Dir("#").abspath)
sys.path.insert(0, str(root / "tools"))
from camera import camera_url, write_header  # noqa: E402

try:
    url = camera_url()
except ValueError as error:
    sys.exit(str(error))

if url:
    print("Private build: the firmware will contain your camera URL.")
write_header(root / ".build/generated/CameraDefault.h", url)
