#!/usr/bin/env python3
"""Enforce zero-conflict single-plugin PR scope (modeled on M6GA-Plugins).

Unless --infra is passed (or PR_LABELS contains 'infra'), every changed file
against <base_ref> must live inside ONE single plugins/<name>/ directory.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def changed_files_from_git(base_ref: str, *, root: Path = ROOT) -> list[str]:
    out = subprocess.check_output(
        ["git", "diff", "--name-only", f"{base_ref}...HEAD"],
        cwd=root,
        text=True,
    )
    return [line.strip().replace("\\", "/") for line in out.splitlines() if line.strip()]


def check_paths(paths: list[str], *, infra: bool = False) -> tuple[bool, str]:
    normalized = [p.strip().replace("\\", "/") for p in paths if p.strip()]
    if not normalized:
        return True, "PR scope check passed: no changed files"
    if infra:
        return True, f"PR scope check bypassed via infra label ({len(normalized)} file(s))"

    outside: list[str] = []
    plugins_touched: set[str] = set()
    for rel in normalized:
        parts = Path(rel).parts
        if len(parts) >= 3 and parts[0] == "plugins":
            plugins_touched.add(parts[1])
        else:
            outside.append(rel)

    if outside:
        sample = ", ".join(outside[:8])
        more = f" (+{len(outside) - 8} more)" if len(outside) > 8 else ""
        return False, (
            f"plugin PR may only touch files under one plugins/<name>/ directory; "
            f"found out-of-scope file(s): {sample}{more}. "
            f"Root/shared changes require a separate maintainer PR labeled 'infra'."
        )
    if len(plugins_touched) > 1:
        return False, (
            f"plugin PR must touch only one plugin directory, found multiple: "
            f"{sorted(plugins_touched)}"
        )
    plugin_name = next(iter(plugins_touched))
    return True, f"PR scope check passed: single plugin plugins/{plugin_name}/ ({len(normalized)} file(s))"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("base_ref", nargs="?", default="origin/main",
                        help="git base ref to diff against (default: origin/main)")
    parser.add_argument("--infra", action="store_true",
                        help="allow root/infrastructure changes (maintainer PRs)")
    parser.add_argument("--files", nargs="*", default=None,
                        help="explicit file list to check instead of running git diff")
    args = parser.parse_args(argv)

    labels = {tok.strip().lower() for tok in os.environ.get("PR_LABELS", "").split(",") if tok.strip()}
    is_infra = args.infra or ("infra" in labels)
    paths = args.files if args.files is not None else changed_files_from_git(args.base_ref)
    ok, msg = check_paths(paths, infra=is_infra)
    print(msg, file=sys.stdout if ok else sys.stderr)
    return 0 if ok else 1


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, subprocess.SubprocessError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1)
