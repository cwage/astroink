"""Configuration tests use disposable data and never consult the local camera."""

import os
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from camera import camera_url, write_header  # noqa: E402


class CameraTests(unittest.TestCase):
    def setUp(self) -> None:
        tmp = TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name) / "settings"
        environment = patch.dict(os.environ)
        environment.start()
        self.addCleanup(environment.stop)
        os.environ.pop("ASTRO_URL", None)

    def test_fresh_checkout(self) -> None:
        self.assertEqual(camera_url(path=self.path), "")
        self.path.write_text("# No compiled default\nASTRO_URL=\n")
        self.assertEqual(camera_url(path=self.path), "")

    def test_precedence(self) -> None:
        self.path.write_text(
            '# Optional feed\nASTRO_URL = "http://cam.example:8083/sky///"\n'
        )
        self.assertEqual(camera_url(path=self.path), "http://cam.example:8083/sky")
        os.environ["ASTRO_URL"] = "http://other.example/frame.png"
        self.assertEqual(camera_url(path=self.path), "http://other.example/frame.png")
        self.assertEqual(
            camera_url("http://cli.example/", self.path), "http://cli.example"
        )
        os.environ["ASTRO_URL"] = ""
        self.assertEqual(camera_url(path=self.path), "")

    def test_invalid_config(self) -> None:
        for value in [
            "https://example.org",
            "http://",
            "http://user:pass@camera.example",
            "http://camera.example:65536",
            "http://camera.example:0",
            "http://camera.example/?secret",
            "http://camera.example/a b",
            'http://camera.example/"',
            "http://camera.example/" + "x" * 160,
            "$(something)",
        ]:
            with self.subTest(value=value), self.assertRaises(ValueError):
                camera_url(value, self.path)
        self.path.write_text("ASTRO_URl=http://example.org")
        with self.assertRaises(ValueError):
            camera_url(path=self.path)

    def test_public_build_replaces_local_default(self) -> None:
        header = self.path.parent / "generated" / "CameraDefault.h"
        write_header(header, "http://camera.example")
        self.assertIn("http://camera.example", header.read_text())
        write_header(header, "")
        self.assertNotIn("camera.example", header.read_text())
        self.assertIn('DefaultUrl[] = ""', header.read_text())


if __name__ == "__main__":
    unittest.main()
