# AstroInk

Watch the latest exposure from your telescope on the **Xteink X3** e-reader. Every 30 seconds, the X3 wakes up, checks the feed over Wi-Fi, and goes back to sleep with the image on its 792 × 528 e-paper display. You can unplug it and leave it on the nightstand.

AstroInk is standalone ESP32-C3 firmware. It uses the Wi-Fi profile that [CrossPoint](https://github.com/crosspoint-reader/crosspoint-reader) saved on the microSD card. It talks directly to the image server over 2.4 GHz Wi-Fi.

On the **Xteink X4 Pro** the same code runs as [one screen inside CrossPoint](#x4-pro-a-screen-inside-crosspoint), so the reader stays a reader. That version shows new exposures only while the screen is open.

## Pick a source

| What you have | Example URL | What you see |
| --- | --- | --- |
| A PNG that updates in place | `http://camera.example/latest.png` | The latest image, with optional negative view |
| [cwastro](https://github.com/cwage/cwastro) or a compatible HTTP server | `http://camera.example:8083` | The image plus exposure, stars, FWHM, elongation, sensor temperature and sky median |

**cwastro is optional.** For a simple picture frame, serve a PNG at a fixed URL ending in `.png`. AstroInk downloads it on each check and skips the screen refresh if the image is unchanged.

For capture details, [cwastro's live viewer](https://github.com/cwage/cwastro/blob/main/tools/live_view.py) watches a directory of FITS files and serves a stretched PNG and JSON metadata. It reads exposure, filter and temperature from the FITS header, measures stars and sky brightness from the frame, and publishes those results at `/stats`. The X3 displays the results. Any server implementing the [same two endpoints](#feed-format) will work.

## Configure the X3

Save a Wi-Fi network in CrossPoint before installing AstroInk. Leave the microSD card in the reader during use. AstroInk keeps network settings in RAM and leaves the card files alone.

1. Copy [astro.example.json](astro.example.json) to the root of the card as `astro.json`.
2. Replace `url` with your feed's base URL or a direct PNG URL. Use the address the reader can reach on your LAN.
3. Wake the X3. It rereads the file on every wake, so you can change the source without reflashing.

The card's `url` overrides the [optional build default](#local-builds). When neither is set, the reader asks for a URL before joining Wi-Fi. An invalid configuration file stops camera access until corrected.

| Setting | Meaning |
| --- | --- |
| `url` | HTTP base address of the camera service, including an optional path. A URL ending in `.png` selects a standalone image instead. |
| `interval_seconds` | Whole seconds between checks, from 10 through 86400. The default is 30. |
| `view` | `stats` for the image with capture details, `photo` for the largest uncropped image, or `negative` for dark stars on a light background. A standalone PNG uses the photo layout when `stats` is selected. |
| `rotate` | Set to `true` to turn the entire landscape display 180 degrees. |

Use a trusted LAN. The image service uses plain HTTP. Use a URL of at most 159 ASCII characters, without credentials, query strings or fragments. The X3 follows no redirects and starts no server. Keep passwords out of both configuration files. To change the Wi-Fi profile, use CrossPoint's normal network setup on the original reader firmware.

## Buttons

- **Power** wakes the settings screen. A press during a network transfer is handled after the operation completes.
- **Up / Down** lengthen or shorten the interval. **Left / Right** change the view.
- **OK** or **Power** applies the changes and fetches a new image. After 30 seconds with no input the previous settings resume. Button settings survive scheduled deep sleep in RTC memory. A cold boot or a change in card settings resets them.
- **Back** in settings pauses checks. **Power** resumes.
- For USB maintenance, hold **Back** while waking with **Power** or while resetting. Release Back when the maintenance screen appears. The reader stays awake with Wi-Fi off for ten minutes. **OK** resumes earlier. This keeps the serial interface available for recovery. It does not mount the card as a USB disk.

## X4 Pro: a screen inside CrossPoint

The X4 Pro build is CrossPoint 2.1.0 with one more entry, **File Transfer → AstroInk**. Books, settings and sleep work as before. Nothing changes until you open the entry.

1. Save a Wi-Fi network in CrossPoint.
2. Optional: put `astro.json` in the root of the card, the same file as for the X3. **File Transfer** and **USB Drive** can copy it without removing the card. Without the file, the build's default address is used.
3. Open **File Transfer → AstroInk** and turn the reader on its side. It joins the last Wi-Fi network, or opens CrossPoint's network list if that fails, and shows each new exposure in four gray tones at 800 × 480.

| Touch or key | What it does |
| --- | --- |
| Tap the picture | Opens settings |
| **-** / **+** | Shorter or longer check interval |
| **<** / **>** | Details, Photo only or Negative |
| **Flip display** | Turns the picture 180 degrees for the other landscape hold |
| **Show picture** | Applies the changes and fetches a frame |
| **Exit**, or Home from the picture | Turns Wi-Fi off and returns to CrossPoint |
| Home in settings, or 30 seconds without a tap | Drops the changes and returns to the picture |

Changes made on the screen last until you leave. Set `rotate`, `view` and `interval_seconds` in `astro.json` to keep them.

The reader's own battery level is on every screen: a **Battery** row under the capture details, a small figure in the bottom right corner of the Photo and Negative views, and the settings header. It is read when a new exposure is drawn. With no new exposure it is redrawn only after the level has moved five points, because each redraw flashes the whole panel.

It has run on one X4 Pro with the UC8179 panel. Battery use and the other panel types are unmeasured.

**What differs from the X3**

- **It only runs while it is open.** CrossPoint has no timed wake, so there is no check while the reader sleeps. The screen holds off auto-sleep and keeps Wi-Fi on, which uses far more battery than the X3's 30-second naps. Leave it on a charger for a whole session.
- Pressing Power sleeps the reader as usual and ends the session. Open the entry again after waking.
- A check that fails leaves the last picture in place, as on the X3. Look at the time in the strip.

Build the image from the repository root. The first run downloads the pinned CrossPoint, FreeInk SDK, JPEGDEC and AnimatedGIF sources, checks their digests, and then lets PlatformIO fetch CrossPoint's own toolchain and libraries. Allow several GiB under `.build/`.

```sh
make reader
```

The result is `dist/crosspoint-2.1.0-astroink-x4pro.bin` with its SHA-256 beside it. `ASTRO_URL` and `.env` set the default address [as for the X3](#local-builds), and the same warning applies to sharing a build that has one. The image is an application only, sized for CrossPoint's stock 0x640000-byte slot. **Back up the reader's flash and identify the selected slot before writing anything.** The X3 and X4 Pro can report the same USB IDs.

[reader/AstroActivity.cpp](reader/AstroActivity.cpp) is the screen. [tools/reader.py](tools/reader.py) adds its menu row, so a build that already adds other screens to CrossPoint 2.1.0 can call the same edits after its own.

## Reading the screen

The bottom strip shows the target, the exposure number parsed from the FITS filename and the time reported by the feed.

An unchanged camera counter, modification time and filename skip the PNG transfer and the panel refresh. When the camera changes frames during a download the X3 retries once with the new metadata. A failed or corrupt transfer leaves the last good exposure on screen during normal polling. Check **the displayed time** before assuming the image is recent. Until the first successful exposure, the reader shows a short diagnostic. Opening settings or pausing deliberately replaces the picture.

## Feed format

A compatible server needs two GET endpoints under the base URL.

- `/stats` returns a JSON object of at most 4096 bytes. Only `n` is required. Use `{"n":0}` until an image is ready, then increase the unsigned counter for each new frame. The smallest useful response is `{"n":1}`.
- `/latest.png?1` returns the current PNG. Accept any numeric query string. AstroInk uses the current `n` to avoid stale caches and checks the metadata again after downloading.

Here is an example `/stats` response with all the optional display fields.

```json
{
  "n": 42,
  "name": "ngc7000_SII_60s_040.fits",
  "mtime": 1767323045.0,
  "taken": "03:04:05",
  "exposure": 60,
  "filter": "SII",
  "stars": 83,
  "fwhm": 2.41,
  "elongation": 1.12,
  "temperature": -10,
  "median": 472
}
```

`exposure` is in seconds, `fwhm` in pixels and `temperature` in °C. `mtime` is the file modification time in Unix seconds. The filename above gives the label **NGC 7000, Frame 040**. The server's update counter can differ from the exposure number.

Both modes require HTTP 200 and a positive `Content-Length`. Use a non-interlaced, 8-bit grayscale or RGB PNG up to 2048 pixels per side and 4 MiB compressed. The decoder checks chunk CRCs, the zlib checksum, scanline count and IEND before refreshing.

## Local builds

Run the commands from the repository root on Linux with Git, GNU Make, Python 3.10 or newer, [uv](https://docs.astral.sh/uv/), and a C++17 compiler. The first build downloads PlatformIO and the ESP32 toolchain. The [library snapshots](vendor/README.md) are pinned and included here.

To set a private default for the firmware and desktop client, copy [.env.example](.env.example) to `.env` and edit `ASTRO_URL`. Both `.env` and `astro.json` are ignored by Git. An exported `ASTRO_URL` overrides the file. Omit the file entirely to configure the reader only through its card.

Build and validate the application without contacting the reader.

```sh
make firmware
```

**A local default is readable in the firmware binary.** To build an image for sharing, explicitly clear the default even when a local `.env` exists.

```sh
ASTRO_URL='' make firmware
```

Run formatting, type checks, offline tests, AddressSanitizer, UndefinedBehaviorSanitizer and ESP32-C3 firmware verification. This target also requires Docker.

```sh
make check
```

### Try a feed on your computer

Use the same polling logic and PNG decoder as the firmware. Python handles HTTP and saves the latest samples under the ignored `.build/samples/` directory. This requires a URL in `.env` or the environment.

```sh
make live
```

After building the native client you can override the URL for one run.

```sh
python3 tools/live.py --url http://camera.example:8083 --cycles 5 --seconds 30
```

Render the saved sample at actual panel resolution with ImageMagick. The previews go into `dist/previews/`.

```sh
make previews
```

## Installation and return to CrossPoint

**The standalone application targets the X3 only.** The installation artifact is `dist/astroink-x3.bin`. Its SHA-256 is beside it. Do not flash the generated bootloader, partition table or factory image onto the reader.

Before installing, verify the device and its actual partition layout, identify the selected OTA slot and make a restorable backup of the reader firmware and boot records. Hardcoded offsets can overwrite the wrong application. The X3 and X4 Pro can report the same USB IDs.

Some CrossPoint builds offer **Settings → System → SD Card Firmware Update**. Check that your build supports the application format and that you have a wired recovery path first. Once AstroInk boots, CrossPoint's menus and its firmware picker are unavailable. To return over USB, use the maintenance window described under [Buttons](#buttons) and restore the verified reader application and boot selection using your recorded layout. A complete round trip back to CrossPoint has not been tested.

### Hardware notes

An earlier version ran on an X3 on USB and on battery. The X3's USB log shows the wake cause, timer wake count (`timers`), completed panel updates (`images`) and last camera counter (`last`). These counters are logged before fetching the current frame, survive deep sleep and reset on cold boot. A Wi-Fi connection alone cannot confirm that the panel changed.

For a scheduled check or retry, [the X3 sleep code](src/main.cpp) holds GPIO13 high through deep sleep. It sets the output high before releasing the hold on wake. The SDK identifies this pin as SD power. Driving it low also appears to cut the battery supply to the wake timer on this unit. The [X3 TRMNL firmware](https://github.com/bostrt/x3-trmnl/blob/e6798640ff911ed55033229287fdb6efcb3466e6/src/activities/trmnl/TrmnlActivity.cpp#L30-L53) uses the same hold for scheduled wake. Keeping the rail powered may increase standby consumption. **Back** in the settings menu still uses the full shutdown path, with no timer.

The timer subtracts the active work from the polling period. It skips missed slots instead of downloading a burst after a slow response. Actual timing includes boot overhead and clock drift. The [ESP32-C3 sleep API](https://docs.espressif.com/projects/esp-idf/en/stable/esp32c3/api-reference/system/sleep_modes.html) supplies timer and button wake. No external RTC alarm wiring is required.

- [Decode.cpp](src/Decode.cpp) uses a fixed inflate window and two scanlines. Integer area filtering, a highlight adjustment for small stars and serpentine error diffusion convert the image to four tones. The 52,272-byte display framebuffer doubles as the upper bit plane. The lower plane is the same size. No full-resolution image or intermediate file is written to the card.
- [FreeInk](vendor/README.md) checks the X3 hardware fingerprint and selects its UC8253 or UC8279 panel. The application checks for the absolute grayscale upload path and can fall back to one bit per pixel. On a desktop the software preview uses evenly spaced gray levels. Physical contrast and refresh flashes can differ.

In hardware tests, two image fetches left about 1 KiB of free heap. Measure again before adding memory-intensive features.

[tools/watch.py](tools/watch.py) listens at 115200 on Linux. Supply the exact X3 serial from udev. The listener reconnects after deep sleep, filters the console to monitor status and boot events, and sends no commands. Stop it before using esptool.

```sh
python3 tools/watch.py AA:BB:CC:DD:EE:FF --seconds 110
```

### Checking the two boot slots

[tools/slots.py](tools/slots.py) checks metadata offline. Give it a directory with the device's own `partitions.bin` from the 0x8000 partition-table sector and `otadata.bin` from the data/OTA partition specified by that table. The helper checks the partition checksum, bounds, overlap, OTA record CRCs and selected sequence. It accepts the unused second copy in Arduino's initial boot record. It refuses ambiguous, pending and malformed selections. For example, after making a backup in `rollback/current`, inspect it with

```sh
python3 tools/slots.py rollback/current
```

The optional `--prepare` mode also checks the backed-up `selected.bin` and the monitor's application hash. It generates `next-boot.bin` for the older boot-record sector and leaves the original files intact. It never opens the serial port. Check the actual device ID, app type, flash size and recorded offsets independently. Preserve the affected bytes from the inactive slot, write and verify that application first, and only then change boot selection. The active reader application and its current boot record can stay in place. Restoring the original boot-record sector selects the original reader again. Keep the backups private and outside Git.

Espressif documents the [OTA selection rules](https://docs.espressif.com/projects/esp-idf/en/stable/esp32c3/api-reference/system/ota.html) and supplies the [reference OTA tool](https://github.com/espressif/esp-idf/blob/v5.5.4/components/app_update/otatool.py).

## License

AstroInk is available under the [MIT License](LICENSE). The [bundled libraries and fonts](vendor/README.md) retain their respective licenses and notices.
