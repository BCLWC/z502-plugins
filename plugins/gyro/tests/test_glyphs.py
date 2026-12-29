#!/usr/bin/env python3
"""Audit every UTF-16 menu literal in plugins/gyro against Z50II C1.03 font[2]."""
from pathlib import Path
import re
import sys

# Verified subset against the 1,374 Z50II C1.03 font[2] glyphs.
# Pass z502_font2_zh_chars.txt as argv[1] to verify this subset against the full table.
VERIFIED = frozenset(
    " ()+./024:EGHMOPVbcdefgilmnorstvwyz"
    "丢中件份传供入关内动双向器嵌已录待态感据数文方无机段状独立视记试重闭防震频"
)


def main():
    root = Path(__file__).resolve().parents[1]
    if len(sys.argv) > 1:
        supplied = set(Path(sys.argv[1]).read_text(encoding="utf-8").splitlines()[2])
        if len(supplied) != 1374 or not VERIFIED.issubset(supplied):
            extra = sorted(VERIFIED - supplied)
            raise SystemExit(f"Font reference mismatch: missing={extra}")
    used = set()
    count = 0
    for path in (*root.glob("*.c"), *root.glob("*.h")):
        text = path.read_text(encoding="utf-8")
        for match in re.finditer(r'\bu"((?:\\.|[^"\\])*)"', text):
            label = match.group(1)
            if "\\" in label:
                raise SystemExit(f"{path.name}: use literal UTF-8 text for audited labels")
            if len(sys.argv) > 1:
                missing = set(label) - supplied
            else:
                missing = set(label) - VERIFIED
            if missing:
                raise SystemExit(f"{path.name}: {label!r} unverified: {sorted(missing)}")
            count += 1
            used.update(label)
    if count == 0 or not any(ord(c) > 127 for c in used):
        raise SystemExit("No Chinese menu labels found")
    print(f"Gyro font[2]: {count} UTF-16 literals, {len(used)} unique glyphs, 0 missing")


if __name__ == "__main__":
    main()
