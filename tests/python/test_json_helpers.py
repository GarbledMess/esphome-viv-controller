"""No C++ function in the components takes a JsonVariant parameter.

ArduinoJson turns o["key"] into a JsonVariant only if the key already exists; otherwise it is a null
variant, and setting it does nothing. A helper like set_number(JsonVariant dst, ...) called as
set_number(o["temp"], ...) silently drops the value: that once left every zone's temperature,
target, min and max out of /api/state. Helpers take the object and key, or the array, instead.
"""

from __future__ import annotations

from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[2]
VARIANT_PARAMETER = re.compile(r"[(,]\s*JsonVariant\s+\w+\s*[,)]")


def test_no_function_takes_a_json_variant() -> None:
    found = [
        f"{path.relative_to(ROOT)}:{n}: {line.strip()}"
        for path in sorted((ROOT / "components").rglob("*"))
        if path.suffix in {".h", ".cpp"}
        for n, line in enumerate(path.read_text().splitlines(), 1)
        if VARIANT_PARAMETER.search(line) and not line.lstrip().startswith("//")
    ]
    assert found == [], "take the JsonObject and key (or the JsonArray) instead:\n" + "\n".join(found)
