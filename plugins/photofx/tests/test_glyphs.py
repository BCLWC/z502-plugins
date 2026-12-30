#!/usr/bin/env python3
"""Audit every UTF-16 menu literal, including punctuation and English."""
from pathlib import Path
import re
import sys

# Verified subset against the 1,374 Z50II C1.03 font[2] glyphs.
# Pass z502_font2_zh_chars.txt as argv[1] to verify this subset against the full table.
VERIFIED = frozenset(
    " ()*./1234569:DFHKMOPXYacdefghiklmnoprstvy×"
    "不中保全关内印动即可启大存完寸尺小已并开式强度待态成拍按效断日时明期未柔格水焦照片特状理生用立纹级自试跳轻过连部重闭黑"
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
            missing = set(label) - VERIFIED
            if missing:
                raise SystemExit(f"{path.name}: {label!r} unverified: {sorted(missing)}")
            count += 1
            used.update(label)
    if count == 0 or not any(ord(c) > 127 for c in used):
        raise SystemExit("No Chinese menu labels found")
    print(f"PhotoFX font[2]: {count} UTF-16 literals, {len(used)} unique glyphs, 0 missing")


if __name__ == "__main__":
    main()
