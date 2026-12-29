#!/usr/bin/env python3
"""Validate plugin descriptors, per-plugin README sections, and generate/check release.json."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import build  # noqa: E402

SEMVER_RE = re.compile(r"^\d+\.\d+\.\d+(?:-[0-9A-Za-z.-]+)?$")
HANDLE_RE = re.compile(r"^@[A-Za-z0-9](?:[A-Za-z0-9-]{0,38})$")
REQUIRED_README_SECTIONS = (
    "## 维护者",
    "## 支持环境与依赖",
    "## 功能与使用",
    "## 测试记录",
    "## 更新日志",
)


def validate_plugin_dir(plugin_dir: Path, *, require_readme: bool = False) -> dict:
    spec_path = plugin_dir / "plugin.json"
    if not spec_path.is_file():
        raise ValueError(f"{plugin_dir.name}: missing plugin.json")
    spec = json.loads(spec_path.read_text(encoding="utf-8"))

    pkg_id = build.validate_package_id(str(spec.get("id", plugin_dir.name)))
    version = str(spec.get("version", ""))
    if not SEMVER_RE.fullmatch(version):
        raise ValueError(f"{plugin_dir.name}: invalid semver version {version!r}")
    feature = str(spec.get("feature", "")).strip()
    if not feature:
        raise ValueError(f"{plugin_dir.name}: missing feature id")
    service = str(spec.get("service", "")).strip()
    if not service:
        raise ValueError(f"{plugin_dir.name}: missing service binding")

    # Validates menu type and extra relative source paths stay inside plugin_dir.
    if not (plugin_dir / "module.c").is_file():
        raise ValueError(f"{plugin_dir.name}: missing module.c")
    build.plugin_sources(plugin_dir, spec)
    required_svcs = build.required_services(spec)
    build.stack_bytes(spec)

    maintainers = spec.get("maintainers")
    if maintainers is not None:
        if not isinstance(maintainers, list) or not maintainers:
            raise ValueError(f"{plugin_dir.name}: maintainers must be a non-empty list of @handles")
        for handle in maintainers:
            if not isinstance(handle, str) or not HANDLE_RE.fullmatch(handle):
                raise ValueError(f"{plugin_dir.name}: invalid maintainer handle {handle!r}")

    readme_path = plugin_dir / "README.md"
    if readme_path.is_file():
        text = readme_path.read_text(encoding="utf-8")
        headings = {line.strip() for line in text.splitlines() if line.strip().startswith("## ")}
        missing_sections = [h for h in REQUIRED_README_SECTIONS if h not in headings]
        if missing_sections:
            raise ValueError(
                f"{plugin_dir.name}/README.md: missing required section(s): {', '.join(missing_sections)}"
            )
        if maintainers:
            for handle in maintainers:
                if handle not in text:
                    raise ValueError(
                        f"{plugin_dir.name}/README.md: maintainer {handle} from plugin.json not listed"
                    )
    elif require_readme:
        raise ValueError(f"{plugin_dir.name}: missing README.md")

    entry = {
        "name": plugin_dir.name,
        "id": pkg_id,
        "feature": feature,
        "version": version,
        "menu": spec.get("menu", "toggle"),
        "required_services": required_svcs,
        "default_state": "disabled",
        "source_dir": f"plugins/{plugin_dir.name}",
    }
    if maintainers:
        entry["maintainers"] = list(maintainers)
    return entry


def build_release_manifest(root: Path = ROOT) -> dict:
    plugin_dirs = sorted(p.parent for p in (root / "plugins").glob("*/plugin.json"))
    if not plugin_dirs:
        raise ValueError("no plugins found under plugins/")
    seen_ids: dict[str, str] = {}
    seen_features: dict[str, str] = {}
    entries: list[dict] = []
    for pdir in plugin_dirs:
        entry = validate_plugin_dir(pdir)
        pid = entry["id"]
        feat = entry["feature"]
        if pid in seen_ids:
            raise ValueError(f"duplicate FAT 8.3 plugin id {pid!r}: {seen_ids[pid]} vs {pdir.name}")
        if feat in seen_features:
            raise ValueError(f"duplicate feature id {feat!r}: {seen_features[feat]} vs {pdir.name}")
        seen_ids[pid] = pdir.name
        seen_features[feat] = pdir.name
        entries.append(entry)
    return {
        "schema": "z502.release/v1",
        "generated_by": "tools/validate_plugins.py --gen-release",
        "plugins": entries,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--gen-release", action="store_true",
                        help="regenerate release.json from plugins/*/plugin.json")
    parser.add_argument("--check-release", action="store_true",
                        help="fail if release.json is missing or out of sync")
    args = parser.parse_args(argv)

    manifest = build_release_manifest(ROOT)
    release_path = ROOT / "release.json"
    rendered = json.dumps(manifest, indent=2, ensure_ascii=False) + "\n"

    if args.gen_release:
        release_path.write_text(rendered, encoding="utf-8", newline="\n")
        print(f"generated {release_path.name} ({len(manifest['plugins'])} plugins)")
        return 0

    if args.check_release:
        if not release_path.is_file():
            raise ValueError("release.json missing; run: python3 -B tools/validate_plugins.py --gen-release")
        actual = json.loads(release_path.read_text(encoding="utf-8"))
        if actual != manifest:
            raise ValueError(
                "release.json is out of sync with plugins/*/plugin.json; "
                "maintainers should run: make release-json"
            )

    print(f"validated {len(manifest['plugins'])} plugin(s) OK")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, ValueError, KeyError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1)
