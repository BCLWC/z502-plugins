"""Build one or more portable WLMs using only a standalone Fenestra SDK."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
CAPABILITIES = 0x210000  # FX_SDK_QUERY | FX_SDK_BINDING
REQUIRED = {"build_module.py", "include/fenestra_sdk.h", "include/port_menu.h",
            "include/port_grid.h", "include/port_orientation.h", "include/port_language.h",
            "include/port_highlight_metering.h", "include/port_module_memory.h", "include/port_power_status.h"}


def check_sdk(sdk):
    sdk = sdk.resolve()
    path = sdk / "SDK-INVENTORY.json"
    inventory = json.loads(path.read_bytes())
    if inventory["schema"] != "fenestra.sdk/v1":
        raise ValueError("expected a standalone fenestra.sdk/v1 export")
    seen = set()
    for row in inventory["files"]:
        name = row["path"]
        item = (sdk / name).resolve()
        if not item.is_relative_to(sdk) or name in seen:
            raise ValueError(f"bad SDK inventory path {name}")
        data = item.read_bytes()
        if len(data) != row["bytes"] or hashlib.sha256(data).hexdigest() != row["sha256"]:
            raise ValueError(f"SDK integrity check failed for {name}")
        seen.add(name)
    if missing := REQUIRED - seen:
        raise ValueError(f"export SDK with public service headers, missing {sorted(missing)}")
    print(f"SDK {inventory['version']} verified ({len(seen)} files)", flush=True)


def entry_source(spec):
    return ROOT / "common" / ("list.c" if spec.get("menu") == "list" else "plugin.c")


def build(sdk, plugin):
    spec = json.loads((plugin / "plugin.json").read_bytes())
    name = spec.get("id", plugin.name)  # Allow a FAT 8.3 stem for longer feature names.
    out = ROOT / "build" / plugin.name
    cmd = [sys.executable, "-B", str(sdk / "build_module.py"), str(plugin / "module.c"),
           "--source", str(entry_source(spec)), "--portable", "--id", name,
           "--required", hex(CAPABILITIES), "--period-ms", "125",
           "--version", spec["version"], "--feature-id", spec["feature"],
           "--requires", "service:z63.menu", "--requires", "service:" + spec["service"],
           "--output-dir", str(out), "--overwrite"]
    env = {k: v for k, v in os.environ.items()
           if k not in ("CPATH", "C_INCLUDE_PATH", "CPLUS_INCLUDE_PATH", "PYTHONPATH")}
    subprocess.run(cmd, check=True, env=env, stdout=subprocess.DEVNULL)
    info = json.loads((out / "module.json").read_bytes())
    pre = info["preflight_targets"]["z50ii-c103"]
    data = (out / (name + ".wlm")).read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    manifest = json.loads((out / info["manifest"]).read_bytes())
    if (manifest["file"] != name + ".wlm" or manifest["package_id"] != name
            or not info["portable"] or pre["entry_abi"] != 1 or pre["required"] != CAPABILITIES
            or pre["budget_ms"] != 100 or digest != manifest["sha256"]):
        raise ValueError(f"failed preflight for {name}")
    print(f"{name}.wlm  {len(data)} bytes  {digest}", flush=True)


def run(action, description):
    parser = argparse.ArgumentParser(description=description)
    parser.add_argument("--sdk", type=Path, default=os.getenv("FENESTRA_SDK", ROOT / "sdk"))
    parser.add_argument("--check-sdk", action="store_true")
    parser.add_argument("plugins", nargs="*")
    args = parser.parse_args()
    sdk = args.sdk.resolve()
    check_sdk(sdk)
    if args.check_sdk:
        return
    available = {p.parent.name: p.parent for p in sorted((ROOT / "plugins").glob("*/plugin.json"))}
    if unknown := set(args.plugins) - available.keys():
        parser.error(f"unknown plugins {sorted(unknown)}")
    if not available:
        parser.error("no plugin descriptors found")
    for name in args.plugins or available:
        action(sdk, available[name])


if __name__ == "__main__":
    try:
        run(build, __doc__)
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as exc:
        sys.exit(str(exc))
