#!/usr/bin/env python3
"""M8-04: every string the Capstone A client translates has a Spanish entry.

Scans the client sources for tr("...") calls (adjacent string literals are
concatenated, as the compiler does) and the Spanish table in
engine/src/ui/shipping_settings.cpp, and fails listing any English string the
HUD would show untranslated. Strings passed to tr() through a variable (weapon
and item names) are checked by the table's own entries.
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
LITERAL = r'"(?:[^"\\]|\\.)*"'


def join_literals(text):
    """'"a" "b"' -> 'ab' (C++ adjacent-literal concatenation)."""
    return "".join(bytes(m[1:-1], "utf-8").decode("unicode_escape") if "\\" in m else m[1:-1]
                   for m in re.findall(LITERAL, text))


def translated_calls():
    keys = set()
    pattern = re.compile(r"\btr\(\s*((?:" + LITERAL + r"\s*)+)\)")
    for source in sorted((ROOT / "games/capstone_fps/client").glob("*.cpp")):
        for match in pattern.finditer(source.read_text(encoding="utf-8")):
            keys.add(join_literals(match.group(1)))
    return keys


def spanish_table():
    text = (ROOT / "engine/src/ui/shipping_settings.cpp").read_text(encoding="utf-8")
    table = text[text.index("kSpanish[]"):text.index("};", text.index("kSpanish[]"))]
    entries = {}
    for match in re.finditer(r"\{\s*((?:" + LITERAL + r"\s*)+),\s*((?:" + LITERAL + r"\s*)+)\}", table):
        entries[join_literals(match.group(1))] = join_literals(match.group(2))
    return entries


def main():
    calls = translated_calls()
    table = spanish_table()
    missing = sorted(k for k in calls if k not in table)
    if len(calls) < 40 or len(table) < 80:
        print(f"suspiciously few strings: {len(calls)} calls, {len(table)} entries (parser broken?)")
        return 1
    for key in missing:
        print(f"untranslated: {key!r}")
    print(f"{len(calls)} translated strings in the client, {len(table)} Spanish entries, "
          f"{len(missing)} missing")
    return 1 if missing else 0


if __name__ == "__main__":
    sys.exit(main())
