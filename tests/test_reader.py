"""Offline checks for the edits that add AstroInk to CrossPoint's File Transfer menu."""

from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import reader  # noqa: E402

# The lines the edits anchor on, as they read in CrossPoint 2.1.0.
STOCK = {
    reader.MENU_H: (
        "enum class NetworkMode { JOIN_NETWORK, CONNECT_CALIBRE, CREATE_HOTSPOT, USB_DRIVE, OPDS_BROWSER };\n"
        "#if FREEINK_CAP_USB_MSC\n"
        "  static constexpr int MAX_ITEM_COUNT = 5;\n"
        "#else\n"
        "  static constexpr int MAX_ITEM_COUNT = 4;\n"
        "#endif\n"
    ),
    reader.MENU_CPP: (
        "constexpr ModeRow MODE_ROWS[] = {\n"
        "    {NetworkMode::JOIN_NETWORK, StrId::STR_JOIN_NETWORK, StrId::STR_JOIN_DESC, UIIcon::Wifi},\n"
        "    {NetworkMode::OPDS_BROWSER, StrId::STR_OPDS_BROWSER, StrId::STR_OPDS_DESC, UIIcon::Book},\n"
        "};\n"
    ),
    reader.SERVER_CPP: (
        '#include "NetworkModeSelectionActivity.h"\n'
        "void CrossPointWebServerActivity::onNetworkModeSelected(const NetworkMode mode) {\n"
        '  const char* modeName = "Join Network";\n'
        "}\n"
    ),
    reader.ENGLISH: (
        'STR_JOIN_NETWORK: "Join a Network"\nSTR_CREATE_HOTSPOT: "Create Hotspot"\n'
    ),
}
INI = (
    "[env:x4pro]\nbuild_flags =\n  -DFREEINK_DEVICE_X4PRO=1\n\n"
    "[env:x4pro-gh_release]\nextends = base\nbuild_flags =\n"
    "  -DFREEINK_DEVICE_X4PRO=1\n  -DBOARD_HAS_PSRAM\n\n"
    "[env:x4pro-gh_release_rc]\nbuild_flags =\n  -DFREEINK_DEVICE_X4PRO=1\n"
)


class MenuTest(unittest.TestCase):
    def test_stock_sources(self) -> None:
        out = reader.patch(STOCK)
        self.assertEqual(set(out), set(reader.FILES))
        self.assertIn("OPDS_BROWSER, ASTRO };", out[reader.MENU_H])
        self.assertIn("MAX_ITEM_COUNT = 6;", out[reader.MENU_H])
        self.assertIn("MAX_ITEM_COUNT = 5;", out[reader.MENU_H])
        self.assertNotIn("MAX_ITEM_COUNT = 4;", out[reader.MENU_H])
        rows = out[reader.MENU_CPP].splitlines()
        self.assertIn("NetworkMode::ASTRO", rows[2])
        self.assertIn("NetworkMode::JOIN_NETWORK", rows[1])
        server = out[reader.SERVER_CPP]
        self.assertIn('#include "astro/AstroActivity.h"\n', server)
        self.assertLess(
            server.index("std::make_unique<AstroActivity>"),
            server.index("const char* modeName"),
        )
        self.assertIn('STR_ASTRO: "AstroInk"\n', out[reader.ENGLISH])
        # The inputs are left alone so a caller can stage from them again.
        self.assertNotIn("ASTRO", STOCK[reader.MENU_H])

    def test_tree_with_another_added_screen(self) -> None:
        other = dict(STOCK)
        other[reader.MENU_H] = (
            STOCK[reader.MENU_H]
            .replace("OPDS_BROWSER };", "OPDS_BROWSER, MOSH };")
            .replace("= 5;", "= 6;")
            .replace("= 4;", "= 5;")
        )
        out = reader.patch(other)
        self.assertIn("OPDS_BROWSER, MOSH, ASTRO };", out[reader.MENU_H])
        self.assertIn("MAX_ITEM_COUNT = 7;", out[reader.MENU_H])
        self.assertIn("MAX_ITEM_COUNT = 6;", out[reader.MENU_H])

    def test_unexpected_sources_stop_the_build(self) -> None:
        for name in reader.FILES:
            broken = dict(STOCK)
            broken[name] = "// rewritten upstream\n"
            with self.subTest(name=name), self.assertRaises(ValueError):
                reader.patch(broken)
        with self.assertRaises(ValueError):
            reader.patch(reader.patch(STOCK))
        with self.assertRaises(ValueError):
            reader.patch({reader.MENU_H: STOCK[reader.MENU_H]})

    def test_flags_reach_only_the_release_environment(self) -> None:
        out = reader.flags(INI)
        self.assertEqual(out.count("-DASTRO_X4PRO=1"), 1)
        self.assertEqual(out.count("-DASTRO_HEAP_WORKSPACE=1"), 1)
        section = out[out.index("[env:x4pro-gh_release]") :].split("\n[")[0]
        self.assertIn("-DASTRO_X4PRO=1", section)
        with self.assertRaises(ValueError):
            reader.flags(INI, "x9")

    def test_install_links_shared_code_and_default(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            tree = Path(folder)
            (tree / "lib").mkdir()
            (tree / reader.NETWORK).mkdir(parents=True)
            for _ in range(2):
                reader.install(tree, "http://camera.example:8083")
            names = sorted(p.name for p in (tree / "lib/AstroInk").iterdir())
            self.assertEqual(names, sorted(reader.CORE))
            self.assertNotIn("main.cpp", names)
            for name in reader.CORE:
                self.assertTrue(
                    (tree / "lib/AstroInk" / name).samefile(reader.ROOT / "src" / name)
                )
            self.assertTrue(
                (tree / reader.NETWORK / "astro/AstroActivity.cpp").is_file()
            )
            header = (tree / "include/AstroDefault.h").read_text()
            self.assertIn('DefaultUrl[] = "http://camera.example:8083"', header)
            reader.install(tree, "")
            self.assertIn(
                'DefaultUrl[] = ""', (tree / "include/AstroDefault.h").read_text()
            )


if __name__ == "__main__":
    unittest.main()
