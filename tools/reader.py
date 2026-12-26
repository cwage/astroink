"""Add the AstroInk screen to a staged CrossPoint 2.1.0 tree for the X4 Pro.

Text edits and links only. Nothing here builds, uploads or opens a serial port.
The edits anchor on lines that stock CrossPoint and a tree with other added
screens both have, so another project's builder can call them after its own.
"""

from pathlib import Path
import re

from camera import write_header

ROOT = Path(__file__).resolve().parents[1]
ENV = "x4pro-gh_release"
# The shared code that draws and polls. main.cpp and Radio.cpp are X3 only.
CORE = ("Astro.h", "Monitor.h", "Feed.cpp", "Display.cpp", "Decode.cpp", "Monitor.cpp")
NETWORK = "src/activities/network/"
MENU_H = NETWORK + "NetworkModeSelectionActivity.h"
MENU_CPP = NETWORK + "NetworkModeSelectionActivity.cpp"
SERVER_CPP = NETWORK + "CrossPointWebServerActivity.cpp"
ENGLISH = "lib/I18n/translations/english.yaml"
FILES = (MENU_H, MENU_CPP, SERVER_CPP, ENGLISH)
SYMBOLS = ("AstroActivity::render(", "AstroActivity::work(", "astro::poll(")

ROW = (
    "    {NetworkMode::ASTRO, StrId::STR_ASTRO, StrId::STR_ASTRO_DESC, UIIcon::Wifi},\n"
)
STRINGS = (
    'STR_ASTRO: "AstroInk"\nSTR_ASTRO_DESC: "Watch the telescope\'s latest exposure"\n'
)
OPEN = """  // AstroInk joins Wi-Fi itself. Wi-Fi is still on if the user backed out of
  // Join Network; turn it off so onExit does not restart to Home.
  if (mode == NetworkMode::ASTRO) {
    if (WiFi.getMode() != WIFI_MODE_NULL) {
      WiFi.disconnect(false);
      WiFi.mode(WIFI_OFF);
    }
    activityManager.replaceActivity(std::make_unique<AstroActivity>(renderer, mappedInput));
    return;
  }

"""


def _after(text: str, anchor: str, addition: str) -> str:
    if text.count(anchor) != 1:
        raise ValueError(f"Unexpected CrossPoint source at {anchor!r}")
    return text.replace(anchor, anchor + addition)


def _before(text: str, anchor: str, addition: str) -> str:
    if text.count(anchor) != 1:
        raise ValueError(f"Unexpected CrossPoint source at {anchor!r}")
    return text.replace(anchor, addition + anchor)


def _one_more(count: re.Match[str]) -> str:
    return f"{count.group(1)}{int(count.group(2)) + 1};"


def patch(sources: dict[str, str]) -> dict[str, str]:
    """Return FILES with an AstroInk row in File Transfer. Never edits in place."""
    if set(sources) != set(FILES):
        raise ValueError("Expected exactly the four menu sources")
    header = sources[MENU_H]
    if "ASTRO" in header:
        raise ValueError("These sources already have an AstroInk row")
    header, modes = re.subn(
        r"^(enum class NetworkMode \{[A-Z_, ]+) \};$",
        r"\1, ASTRO };",
        header,
        flags=re.MULTILINE,
    )
    # One list is compiled with the USB drive row and one without it.
    header, counts = re.subn(
        r"(static constexpr int MAX_ITEM_COUNT = )(\d+);", _one_more, header
    )
    if modes != 1 or counts != 2:
        raise ValueError("Unexpected CrossPoint network mode list")
    return {
        MENU_H: header,
        MENU_CPP: _after(
            sources[MENU_CPP],
            "    {NetworkMode::JOIN_NETWORK, StrId::STR_JOIN_NETWORK, StrId::STR_JOIN_DESC, UIIcon::Wifi},\n",
            ROW,
        ),
        SERVER_CPP: _before(
            _after(
                sources[SERVER_CPP],
                '#include "NetworkModeSelectionActivity.h"\n',
                '#include "astro/AstroActivity.h"\n',
            ),
            '  const char* modeName = "Join Network";\n',
            OPEN,
        ),
        ENGLISH: _after(
            sources[ENGLISH], 'STR_CREATE_HOTSPOT: "Create Hotspot"\n', STRINGS
        ),
    }


def flags(ini: str, env: str = ENV) -> str:
    """Select the 800 x 480 layout and lent decode memory for one environment."""
    start = ini.find(f"[env:{env}]\n")
    end = ini.find("\n[", start + 1)
    if start < 0 or end < 0:
        raise ValueError(f"Missing PlatformIO environment {env}")
    section = _after(
        ini[start:end],
        "  -DFREEINK_DEVICE_X4PRO=1\n",
        "  -DASTRO_X4PRO=1\n  -DASTRO_HEAP_WORKSPACE=1\n",
    )
    return ini[:start] + section + ini[end:]


def install(reader: Path, url: str) -> None:
    """Link the screen and the shared code into the tree and set the default feed."""
    library = reader / "lib/AstroInk"
    library.mkdir(exist_ok=True)
    for name in CORE:
        link = library / name
        if not link.is_symlink():
            link.symlink_to(ROOT / "src" / name)
    screen = reader / NETWORK / "astro"
    if not screen.is_symlink():
        screen.symlink_to(ROOT / "reader", target_is_directory=True)
    # A header keeps the address out of compiler flags and build logs.
    write_header(reader / "include/AstroDefault.h", url)
