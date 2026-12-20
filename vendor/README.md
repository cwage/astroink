# Local source snapshots

These gzip tar archives contain selected unmodified source files and license notices. Their digests are pinned in [SHA256SUMS](SHA256SUMS). The build verifies them and unpacks them into `.build/vendor`. No camera frames, network profiles, device dumps or Wi-Fi passwords are included.

| Source | Included parts |
| --- | --- |
| [FreeInk SDK f588436](https://github.com/Free-Ink/freeink-sdk/tree/f588436f25c226d4d9e9de53ab042d1871a885ac) | BoardConfig, FreeInkDisplay, InputManager, PowerManager, SDCardManager and XteinkDetect sources, headers and manifests, MIT license and NOTICE. |
| [CrossPoint 2.1.0](https://github.com/crosspoint-reader/crosspoint-reader/tree/67cd59b8ee37008f0d766fd36ee4be4cebf0fb50) | Miniz sources and private symbol names, credential integrity helper, EpdFont data types and three Ubuntu bitmap faces. MIT license, embedded miniz notices, Ubuntu font license and font attribution. |
| [ArduinoJson 7.4.2](https://github.com/bblanchon/ArduinoJson/tree/v7.4.2) | PlatformIO distribution, source and MIT license. |
| [SdFat 2.3.1](https://github.com/greiman/SdFat/tree/2.3.1) | PlatformIO distribution, source and MIT license. |

Each snapshot retains its upstream license and notices. The selected files omit external examples, tests, unused libraries and unrelated fonts. No separate SDK checkout is required.

[tools/stage.py](../tools/stage.py) makes two explicit changes to the unpacked copies. It removes the redundant SdFat registry dependency from SDCardManager because the pinned local copy is already selected. It initializes the empty ArduinoJson collection iterator's next ID to the null slot, as required by the GCC 14 sanitizer build. It checks the expected input before applying either change.
