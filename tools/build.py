"""Build one or more portable WLMs using only a standalone Fenestra SDK."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
CAPABILITIES = 0x210000  # FX_SDK_QUERY | FX_SDK_BINDING
FX_SDK_MENU = 0x100000
FX_SDK_FILES = 0x040000
FX_SDK_SIMD = 0x400000
# The camera's pool of 11 MB holds two stacks for every plugin on the card, 64 KiB each if a WLM does not say.
# In use were at most 7 KB (task) and 2 KB (module), in color_lut 13 KB and 3 KB.
NATIVE_STACK = 32768
USER_STACK = 16384
FAT83_ID = re.compile(r"^[a-z0-9_]{1,8}$")
REQUIRED = {"build_module.py", "include/fenestra_sdk.h", "include/port_menu.h",
            "include/port_grid.h", "include/port_gyro.h", "include/port_orientation.h", "include/port_language.h",
            "include/port_highlight_metering.h", "include/port_module_memory.h", "include/port_power_status.h",
            "include/port_shutter_count.h",
            "include/port_wav_shutter.h", "include/port_rec_beep.h",
            "include/port_scene_view.h", "include/fenestra_scene_sdk.h",
            "include/port_color_lut.h", "include/port_raw_precapture.h",
            "include/port_af_models.h", "include/port_imenu_row.h",
            "include/port_photo_finish.h", "include/port_iso_double.h",
            "include/port_face_dpad.h", "include/port_spaf.h"}


def resolve_host_cc():
    """Return a native host C compiler without letting cross-LLVM shadow Apple CLT."""
    for var in ("FENESTRA_HOST_CC", "CC"):
        val = os.environ.get(var, "").strip()
        if val:
            p = Path(val)
            if p.is_file():
                return str(p.resolve())
            hit = shutil.which(val)
            if hit:
                return hit
    if sys.platform == "darwin" and Path("/usr/bin/clang").is_file():
        return "/usr/bin/clang"
    return shutil.which("clang") or shutil.which("cc") or shutil.which("gcc") or "clang"


def validate_package_id(name):
    """Enforce FAT 8.3 short stem (<= 8 ASCII chars) to prevent SFN ~1 aliases."""
    if not FAT83_ID.fullmatch(name):
        raise ValueError(
            f"invalid plugin id {name!r}: must be 1..8 lowercase [a-z0-9_] chars (FAT 8.3 safe)"
        )
    return name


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
    menu = spec.get("menu", "toggle")
    if menu == "custom":
        return None
    if menu == "precapture":
        return ROOT / "common" / "precapture.c"
    if menu == "wav":
        return ROOT / "common" / "wav.c"
    if menu == "list":
        return ROOT / "common" / "list.c"
    if menu in ("toggle", None, ""):
        return ROOT / "common" / "plugin.c"
    raise ValueError(f"unsupported menu kind {menu!r} (expected toggle, list, wav, or custom)")


def owned_sources(plugin, names):
    out = []
    for rel in names:
        cand = (plugin / rel).resolve()
        if not cand.is_relative_to(plugin.resolve()) or not cand.is_file():
            raise ValueError(f"invalid extra source {rel!r} in {plugin.name}/plugin.json")
        out.append(cand)
    return out


def plugin_sources(plugin, spec):
    """Return additional owned C/asm source files declared by plugin.json."""
    entry = entry_source(spec)
    return ([entry] if entry is not None else []) + owned_sources(plugin, spec.get("sources", []))


def simd_sources(plugin, spec):
    """Return the source files that use floating point, see --simd-source of the SDK."""
    return owned_sources(plugin, spec.get("simd_sources", []))


def required_services(spec):
    services = ["z63.menu", spec["service"]]
    if spec.get("menu") == "wav" and "z63.file" not in services:
        services.append("z63.file")
    for extra in spec.get("extra_services", []):
        if extra and extra not in services:
            services.append(extra)
    return services


def required_capabilities(spec):
    required = CAPABILITIES
    services = required_services(spec)
    if "camera.display.scene" in services:
        required |= FX_SDK_MENU
    if "z63.file" in services or "card.files" in services:
        required |= FX_SDK_FILES
    return required


def stack_bytes(spec):
    """Return the bytes of the task's stack and of the module's own, both whole pages."""
    out = []
    for key, usual, least in (("native_stack_bytes", NATIVE_STACK, 32768), ("user_stack_bytes", USER_STACK, 4096)):
        n = spec.get(key, usual)
        if type(n) is not int or not least <= n <= 262144 or n % 4096:
            raise ValueError(f"invalid {key} {n!r}: whole pages of 4096, {least}..262144")
        out.append(n)
    return tuple(out)


def build(sdk, plugin):
    spec = json.loads((plugin / "plugin.json").read_bytes())
    name = validate_package_id(spec.get("id", plugin.name))
    out = ROOT / "build" / plugin.name
    capabilities = required_capabilities(spec)
    native_stack, user_stack = stack_bytes(spec)
    cmd = [sys.executable, "-B", str(sdk / "build_module.py"), str(plugin / "module.c")]
    for src in plugin_sources(plugin, spec):
        cmd.extend(["--source", str(src)])
    simd = simd_sources(plugin, spec)
    for src in simd:
        cmd.extend(["--simd-source", str(src)])
    if simd:        # the module asks for it at run time, and works without
        cmd.extend(["--optional", hex(FX_SDK_SIMD)])
    cmd.extend(["--portable", "--id", name,
                "--required", hex(capabilities), "--period-ms", "125",
                "--native-stack-bytes", str(native_stack), "--user-stack-bytes", str(user_stack),
                "--version", spec["version"], "--feature-id", spec["feature"]])
    for svc in required_services(spec):
        cmd.extend(["--requires", "service:" + svc])
    cmd.extend(["--output-dir", str(out), "--overwrite"])
    env = {k: v for k, v in os.environ.items()
           if k not in ("CPATH", "C_INCLUDE_PATH", "CPLUS_INCLUDE_PATH", "PYTHONPATH")}
    subprocess.run(cmd, check=True, env=env, stdout=subprocess.DEVNULL)
    info = json.loads((out / "module.json").read_bytes())
    pre = info["preflight_targets"]["z50ii-c103"]
    data = (out / (name + ".wlm")).read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    manifest = json.loads((out / info["manifest"]).read_bytes())
    if (manifest["file"] != name + ".wlm" or manifest["package_id"] != name
            or not info["portable"] or pre["entry_abi"] != 1 or pre["required"] != capabilities
            or manifest["required_capabilities"] != capabilities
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
