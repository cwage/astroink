"""Use the local SdFat snapshot instead of resolving a second registry copy."""

import json
from pathlib import Path

manifest = Path(".build/vendor/freeink/libs/hardware/SDCardManager/library.json")
meta = json.loads(manifest.read_text())
if meta.pop("dependencies") != {"greiman/SdFat": "^2.3.1"}:
    raise RuntimeError("Unexpected FreeInk dependency list")
manifest.write_text(json.dumps(meta, indent=2) + "\n")

# The 7.4.2 end iterator leaves nextId_ indeterminate. GCC 14 diagnoses
# the copy on the empty-object path under ASan and UBSan.
iterator = Path(
    ".build/vendor/ArduinoJson/src/ArduinoJson/Collection/CollectionData.hpp"
)
source = iterator.read_text()
old = "CollectionIterator() : slot_(nullptr), currentId_(NULL_SLOT) {}"
new = "CollectionIterator() : slot_(nullptr), currentId_(NULL_SLOT), nextId_(NULL_SLOT) {}"
if source.count(old) != 1:
    raise RuntimeError("Unexpected ArduinoJson collection iterator")
iterator.write_text(source.replace(old, new))
