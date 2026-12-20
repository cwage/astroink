"""Resolve the optional camera default for the X3 and the desktop client."""

import json
import os
from pathlib import Path
import re
from tempfile import NamedTemporaryFile

ROOT = Path(__file__).resolve().parents[1]


def _read_default(path: Path) -> str:
    if not path.exists():
        return ""
    value = ""
    for line in path.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        name, sep, raw = line.partition("=")
        if not sep or name.strip() != "ASTRO_URL":
            raise ValueError("Expected ASTRO_URL=... in .env")
        value = raw.strip()
        if len(value) >= 2 and value[0] in "\"'" and value[0] == value[-1]:
            value = value[1:-1]
    return value


def camera_url(override: str | None = None, path: Path = ROOT / ".env") -> str:
    """An explicit empty environment variable disables the local default."""
    value = override if override is not None else os.environ.get("ASTRO_URL")
    if value is None:
        value = _read_default(path)
    if not value:
        return ""
    # Match setUrl in src/Feed.cpp. Never evaluate .env as a shell script.
    match = re.fullmatch(r"http://[a-zA-Z0-9.-]+(?::([0-9]+))?(?:/[!-~]*)?", value)
    if (
        len(value) >= 160
        or not match
        or (match[1] is not None and not 1 <= int(match[1]) <= 65535)
        or any(c in value for c in '@?#\\"')
    ):
        raise ValueError("Expected a plain HTTP camera URL of at most 159 characters")
    return value.rstrip("/")


def write_header(target: Path, url: str) -> None:
    # Keep the address out of compiler flags and build logs. Always replace a
    # previous default, including when a local build is followed by a public one.
    target.parent.mkdir(parents=True, exist_ok=True)
    with NamedTemporaryFile(mode="w", dir=target.parent, delete=False) as out:
        out.write("#pragma once\n")
        out.write(
            f"namespace astro {{ constexpr char DefaultUrl[] = {json.dumps(url)}; }}\n"
        )
    Path(out.name).replace(target)
