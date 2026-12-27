#!/usr/bin/env python3
"""Scaffold a self-contained, zero-conflict EL0 plugin skeleton under plugins/<name>/."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import build  # noqa: E402
import validate_plugins  # noqa: E402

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

README_TEMPLATE = """# {title} (`{pkg_id}.wlm`)

## 维护者

- {maintainer}

## 支持环境与依赖

- 目标机型：Nikon Z50II（固件 C 1.03）
- 依赖服务：`z63.menu`、`{service}`{extra_svc_text}
- 已知限制：默认关闭、仅本次会话生效，不写机身 Flash/NVM。

## 功能与使用

- 菜单位置：Fenestra → {category_label} → {title}
- 开启方式：在菜单中选中目标选项并按 OK 确认。
- 关闭与回滚：选回 `Off`、插件退出、发生故障或关机重启后恢复原厂行为。

## 测试记录

- 宿主单测：待补充（运行 `FENESTRA_SDK=<sdk> make test`）
- QEMU 离线验证：未测
- 物理 Z50II 真机验收：未测

## 更新日志

- `0.1.0`：初始骨架。
"""

SMOKE_TEST_TEMPLATE = """/* Self-contained host smoke test for plugins/{name}/ (auto-discovered by tests/run.py). */
#include <assert.h>
#include <stdint.h>

int main(void) {{
    uint32_t ok = 1u;
    assert(ok == 1u);
    return 0;
}}
"""


def scaffold(plugins_root: Path, *, name: str, pkg_id: str, service: str,
             menu: str = "list", category: str = "photo",
             maintainer: str = "@BCLWC",
             title: str | None = None, help_text: str | None = None,
             with_file_io: bool = False) -> Path:
    if not re.fullmatch(r"[a-z][a-z0-9_]{0,31}", name):
        raise ValueError(f"invalid plugin directory name {name!r}")
    build.validate_package_id(pkg_id)
    if not validate_plugins.HANDLE_RE.fullmatch(maintainer):
        raise ValueError(f"invalid GitHub maintainer handle {maintainer!r} (expected @handle)")
    if category not in CATEGORIES:
        raise ValueError(f"unknown category {category!r}; choose from {sorted(CATEGORIES)}")
    if menu not in ("toggle", "list", "custom"):
        raise ValueError(f"unknown menu kind {menu!r}; choose toggle, list, or custom")

    dest = plugins_root / name
    if dest.exists():
        raise FileExistsError(f"plugin directory already exists: {dest}")
    dest.mkdir(parents=True, exist_ok=False)
    (dest / "tests").mkdir(exist_ok=True)

    descriptor: dict[str, object] = {
        "id": pkg_id,
        "feature": f"z502.{name}",
        "version": "0.1.0",
        "service": service,
        "maintainers": [maintainer],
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

    cat_labels = {"photo": "Photo", "video": "Video", "assist": "Shooting Assist", "system": "System"}
    extra_svc_text = "、`z63.file`" if with_file_io else ""
    (dest / "README.md").write_text(
        README_TEMPLATE.format(
            title=pretty_title, pkg_id=pkg_id, maintainer=maintainer,
            service=service, extra_svc_text=extra_svc_text, category_label=cat_labels[category],
        ),
        encoding="utf-8",
        newline="\n",
    )
    (dest / "tests" / "test_smoke.c").write_text(
        SMOKE_TEST_TEMPLATE.format(name=name),
        encoding="utf-8",
        newline="\n",
    )
    return dest


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("name", help="plugin directory name under plugins/ (e.g. color_lut)")
    parser.add_argument("--id", dest="pkg_id", required=True, help="FAT 8.3 stem <= 8 chars (e.g. colorlut)")
    parser.add_argument("--service", required=True, help="target Port service binding (e.g. camera.color.lut)")
    parser.add_argument("--maintainer", default="@BCLWC", help="GitHub @handle of plugin maintainer")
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
        maintainer=args.maintainer,
        title=args.title,
        help_text=args.help_text,
        with_file_io=args.with_file_io,
    )
    print(f"Created self-contained plugin skeleton: {created.relative_to(ROOT)}")
    print("Next steps (only edit files inside this plugin directory for zero-conflict PRs):")
    print(f"  1. Edit {created.relative_to(ROOT)}/module.c and add unit tests under {created.relative_to(ROOT)}/tests/")
    print(f"  2. Run: make validate && FENESTRA_SDK=<sdk> make test")
    print("  3. Run: make check && python3 -B tools/check_pr.py main")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, ValueError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1)
