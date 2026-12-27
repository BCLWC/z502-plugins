#!/usr/bin/env python3
"""Scaffold a new FAT 8.3-safe EL0 plugin skeleton under plugins/<name>/."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import build  # noqa: E402

CATEGORIES = {
    "photo": "FX_Z63_MENU_PLACE_CAT_PHOTO",
    "video": "FX_Z63_MENU_PLACE_CAT_VIDEO",
    "assist": "FX_Z63_MENU_PLACE_CAT_ASSIST",
    "system": "FX_Z63_MENU_PLACE_CAT_SYSTEM",
}

TOGGLE_TEMPLATE = """#include "../../common/plugin.h"
/* TODO: #include "port_<service>.h" after exporting the service wire header from z502-fenestra. */

const Plugin plugin = {{
    "z502_{name}", "{service}", u"{title}", u"{help_text}",
    1u, {category}, 0u, 20
}};

FxResult request(FxSdkClient *client, const FxServiceModule *api, uint64_t handle, uint32_t enable) {{
    /* TODO: replace opcode 0u and payload with the real port_<service>.h request struct. */
    uint32_t body[2] = {{ enable ? 1u : 0u, 0u }};
    return fx_sdk_platform(client, api, FX_BIND_CALL, handle, 0u, 0, body, sizeof(body));
}}

int decode(const FxServiceReply *reply, uint32_t enable, Label label) {{
    if (!reply) return 0;
    text(label, enable ? "On" : "Off");
    return 1;
}}
"""

LIST_TEMPLATE = """#include "../../common/plugin.h"
/* TODO: #include "port_<service>.h" after exporting the service wire header from z502-fenestra. */
{file_note}
const Plugin plugin = {{
    "z502_{name}", "{service}", u"{title}", u"{help_text}",
    1u, {category}, 0u, 20
}};

const Label choices[] = {{
    u"Off", u"Preset 1", u"Preset 2"
}};
enum {{ COUNT = sizeof(choices) / sizeof(choices[0]) }};
const uint32_t choice_count = COUNT;
_Static_assert(COUNT <= FX_Z63_MENU2_LIST_CHUNK, "Choices must fit in one list update");

FxResult request(FxSdkClient *client, const FxServiceModule *api, uint64_t handle, uint32_t choice) {{
    if (choice >= COUNT) return FX_ARGUMENT;
    /* TODO: replace opcode 0u and payload with the real port_<service>.h request struct. */
    uint32_t body[2] = {{ choice, 0u }};
    return fx_sdk_platform(client, api, FX_BIND_CALL, handle, 0u, 0, body, sizeof(body));
}}

int decode(const FxServiceReply *reply, uint32_t choice, Label label) {{
    if (!reply || choice >= COUNT) return 0;
    copy_bytes(label, choices[choice], sizeof(Label));
    return 1;
}}
"""

CUSTOM_TEMPLATE = """#include "fenestra_sdk.h"
#include "port_menu.h"
/* Custom entry skeleton for multi-step services (e.g. SD card .cube/.np3 LUT loader).
 * Rules:
 *  - Default off at boot; do NOT scan the SD card before explicit user selection.
 *  - Only open card files under A:\\FENESTRA\\<subdir>\\ via z63.file (read-only).
 *  - Release bindings and restore stock state on FX_MODULE_STOP or any error. */

FxResult fenestra_module_entry(FxSdkClient *client, const FxServiceModule *api, uint32_t event) {{
    (void)client;
    (void)api;
    if (event == FX_MODULE_STOP) return FX_OK;
    return FX_OK;
}}
"""


def scaffold(plugins_root: Path, *, name: str, pkg_id: str, service: str,
             menu: str = "list", category: str = "photo",
             title: str | None = None, help_text: str | None = None,
             with_file_io: bool = False) -> Path:
    if not re.fullmatch(r"[a-z][a-z0-9_]{0,31}", name):
        raise ValueError(f"invalid plugin directory name {name!r}")
    build.validate_package_id(pkg_id)
    if category not in CATEGORIES:
        raise ValueError(f"unknown category {category!r}; choose from {sorted(CATEGORIES)}")
    if menu not in ("toggle", "list", "custom"):
        raise ValueError(f"unknown menu kind {menu!r}; choose toggle, list, or custom")

    dest = plugins_root / name
    if dest.exists():
        raise FileExistsError(f"plugin directory already exists: {dest}")
    dest.mkdir(parents=True, exist_ok=False)

    descriptor: dict[str, object] = {
        "id": pkg_id,
        "feature": f"z502.{name}",
        "version": "0.1.0",
        "service": service,
    }
    if menu != "toggle":
        descriptor["menu"] = menu
    if with_file_io:
        descriptor["extra_services"] = ["z63.file"]
    (dest / "plugin.json").write_text(json.dumps(descriptor, indent=2) + "\n", encoding="utf-8", newline="\n")

    pretty_title = title or name.replace("_", " ").title()
    pretty_help = help_text or "Session-only opt-in plugin. Off restores stock behavior."
    file_note = (
        "/* Note: z63.file declared in extra_services. Only read under FENESTRA/<subdir>/ after user opt-in. */\n"
        if with_file_io else ""
    )
    tpl = {"toggle": TOGGLE_TEMPLATE, "list": LIST_TEMPLATE, "custom": CUSTOM_TEMPLATE}[menu]
    (dest / "module.c").write_text(
        tpl.format(name=name, service=service, title=pretty_title,
                   help_text=pretty_help, category=CATEGORIES[category], file_note=file_note),
        encoding="utf-8",
        newline="\n",
    )
    return dest


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("name", help="plugin directory name under plugins/ (e.g. color_lut)")
    parser.add_argument("--id", dest="pkg_id", required=True, help="FAT 8.3 stem <= 8 chars (e.g. colorlut)")
    parser.add_argument("--service", required=True, help="target Port service binding (e.g. camera.color.lut)")
    parser.add_argument("--menu", choices=("toggle", "list", "custom"), default="list")
    parser.add_argument("--category", choices=tuple(CATEGORIES), default="photo")
    parser.add_argument("--title", default=None, help="ASCII menu title")
    parser.add_argument("--help-text", default=None, help="ASCII menu help string")
    parser.add_argument("--with-file-io", action="store_true", help="declare z63.file in extra_services")
    args = parser.parse_args(argv)
    created = scaffold(
        ROOT / "plugins",
        name=args.name,
        pkg_id=args.pkg_id,
        service=args.service,
        menu=args.menu,
        category=args.category,
        title=args.title,
        help_text=args.help_text,
        with_file_io=args.with_file_io,
    )
    print(f"Created plugin skeleton: {created.relative_to(ROOT)}")
    print("Next steps:")
    print(f"  1. Edit {created.relative_to(ROOT)}/module.c to bind your port_<service>.h wire ABI")
    print(f"  2. Run: python3 -B tools/build.py {args.name}")
    print("  3. Run: python3 -B tests/run.py -v && python3 -B tools/check_public_export.py")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, ValueError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1)
