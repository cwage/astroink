"""Exercise the firmware polling loop on a real feed, with the host handling HTTP."""

import argparse
import http.client
import json
from pathlib import Path
import subprocess
import time
from urllib.parse import urlsplit

from camera import camera_url


def download(url: str) -> bytes:
    parts = urlsplit(url)
    if parts.scheme != "http" or not parts.hostname or parts.username or parts.password:
        raise ValueError("Expected a plain HTTP camera URL")
    client = http.client.HTTPConnection(parts.hostname, parts.port, timeout=10)
    try:
        path = parts.path + ("?" + parts.query if parts.query else "")
        client.request("GET", path, headers={"Connection": "close"})
        reply = client.getresponse()
        if reply.status != 200:
            raise RuntimeError(f"HTTP {reply.status}")
        size = int(reply.getheader("Content-Length") or "0")
        if not 0 < size <= 4 * 1024 * 1024:
            raise RuntimeError("Missing or invalid content length")
        body = reply.read()
        if len(body) != size:
            raise RuntimeError("Short response")
        return body
    finally:
        client.close()


def run(exe: Path, cycles: int, seconds: int, url: str, samples: Path) -> None:
    config = {"interval_seconds": seconds, "url": url}
    samples.mkdir(parents=True, exist_ok=True)
    deadline = time.monotonic()
    with subprocess.Popen(
        [str(exe.resolve()), json.dumps(config)],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
    ) as proc:
        assert proc.stdin and proc.stdout
        try:
            for i in range(cycles):
                if i:
                    time.sleep(max(0, deadline - time.monotonic()))
                deadline += seconds
                proc.stdin.write(b"poll\n")
                proc.stdin.flush()
                stats = image = b""
                requests = 0
                while True:
                    line = proc.stdout.readline(1024).decode().rstrip()
                    if line.startswith("RESULT "):
                        _, status, number, key, pixels, text = line.split(" ", 5)
                        print(
                            f"{i + 1}: {text}, frame={number}, requests={requests}, PNG={len(image)} bytes, id={key}",
                            flush=True,
                        )
                        if status == "0" and image:
                            # Clear metadata from any previous service in direct PNG mode.
                            (samples / "live.json").write_bytes(stats)
                            (samples / "live.png").write_bytes(image)
                        if status not in {"0", "1"}:
                            raise RuntimeError(f"Camera check failed: {text}")
                        break
                    if not line.startswith("GET "):
                        raise RuntimeError("Unexpected host test reply")
                    endpoint = line[4:]
                    body = download(endpoint)
                    requests += 1
                    if endpoint.endswith("/stats"):
                        stats = body
                    else:
                        image = body
                    proc.stdin.write(f"{len(body)}\n".encode() + body)
                    proc.stdin.flush()
        finally:
            proc.stdin.close()
            if proc.wait(timeout=5):
                raise RuntimeError("Firmware test driver failed")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--session", type=Path, default=Path(".build/native/session"))
    parser.add_argument("--samples", type=Path, default=Path(".build/samples"))
    parser.add_argument("--cycles", type=int, default=1)
    parser.add_argument("--seconds", type=int, default=30)
    parser.add_argument("--url")
    args = parser.parse_args()
    if not 1 <= args.cycles <= 120 or not 10 <= args.seconds <= 86400:
        parser.error("Use 1 to 120 checks and 10 to 86400 seconds")
    try:
        url = camera_url(args.url)
    except ValueError as error:
        parser.error(str(error))
    if not url:
        parser.error("Set ASTRO_URL in .env or pass --url to select a camera")
    run(args.session, args.cycles, args.seconds, url, args.samples)


if __name__ == "__main__":
    main()
