#!/usr/bin/env python3
"""Safely stage built .wlm plugins (and optional assets) into a virtual FAT32 SD copy for QEMU.

Never modifies the base image and refuses physical block devices (/dev/*).
"""
from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def _sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def _refuse_device_path(path: Path) -> None:
    raw = str(path)
    if raw.startswith("/dev/") or raw.startswith("\\\\.\\"):
        raise ValueError(f"refusing physical/block device path: {path}")
    if path.exists() and (path.is_block_device() or path.is_char_device()):
        raise ValueError(f"refusing device node: {path}")


def _mtools_available() -> bool:
    return bool(shutil.which("mcopy") and shutil.which("mmd"))


def _mmd_ignore_exists(image: Path, fat_dir: str) -> None:
    proc = subprocess.run(["mmd", "-i", str(image), f"::{fat_dir}"],
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if proc.returncode != 0 and "exists" not in proc.stderr.lower():
        raise RuntimeError(f"mmd {fat_dir} failed: {proc.stderr.strip()}")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base-image", type=Path, required=True,
                        help="existing virtual FAT32 SD image (read-only source)")
    parser.add_argument("--out-image", type=Path, required=True,
                        help="destination path for the new virtual SD copy")
    parser.add_argument("--plugins", nargs="+", required=True,
                        help="built plugin directory names under build/ (e.g. grid highlight)")
    parser.add_argument("--assets-dir", type=Path, default=None,
                        help="optional local directory of test assets (e.g. LUT files)")
    parser.add_argument("--assets-subdir", default="LUTS",
                        help="destination folder under FENESTRA/ inside the virtual card (default: LUTS)")
    args = parser.parse_args(argv)

    _refuse_device_path(args.base_image)
    _refuse_device_path(args.out_image)
    base = args.base_image.resolve(strict=True)
    out = args.out_image.resolve()
    if base == out:
        raise ValueError("--out-image must differ from --base-image")

    wlms: list[Path] = []
    for name in args.plugins:
        spec_path = ROOT / "plugins" / name / "plugin.json"
        if not spec_path.is_file():
            raise FileNotFoundError(f"unknown plugin {name!r}: missing {spec_path}")
        import json
        spec = json.loads(spec_path.read_text(encoding="utf-8"))
        stem = spec.get("id", name)
        wlm = ROOT / "build" / name / f"{stem}.wlm"
        if not wlm.is_file():
            raise FileNotFoundError(f"missing built WLM {wlm}; run: python3 -B tools/build.py {name}")
        wlms.append(wlm)

    if not _mtools_available():
        raise RuntimeError("mtools (mmd/mcopy) is required to inject files into a virtual FAT32 image")

    out.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(base, out)
    _mmd_ignore_exists(out, "FENESTRA")
    _mmd_ignore_exists(out, "FENESTRA/PLUGINS")

    for wlm in wlms:
        subprocess.run(["mcopy", "-o", "-i", str(out), str(wlm), f"::FENESTRA/PLUGINS/{wlm.name.upper()}"],
                       check=True)
        print(f"staged FENESTRA/PLUGINS/{wlm.name.upper()}  ({wlm.stat().st_size} B, sha256={_sha256(wlm)})")

    if args.assets_dir is not None:
        assets = args.assets_dir.resolve(strict=True)
        subdir = args.assets_subdir.strip("/\\").upper()
        _mmd_ignore_exists(out, f"FENESTRA/{subdir}")
        for item in sorted(p for p in assets.iterdir() if p.is_file() and not p.name.startswith(".")):
            subprocess.run(["mcopy", "-o", "-i", str(out), str(item), f"::FENESTRA/{subdir}/{item.name}"],
                           check=True)
            print(f"staged FENESTRA/{subdir}/{item.name}  ({item.stat().st_size} B)")

    print(f"Virtual SD ready: {out}")
    print("Note: QEMU virtual SD verification is offline only and does not prove real-camera behavior.")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, ValueError, RuntimeError, subprocess.CalledProcessError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1)
