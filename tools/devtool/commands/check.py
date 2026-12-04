"""Unified single-process static gate (`python dev.py check`)."""

from __future__ import annotations

import re
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from typing import Dict, List, Optional, Sequence

from devtool.checks import CheckResult, RepoIndex
from devtool.checks.format_cpp import run_format_check
from devtool.checks.qml import run_qml_check
from devtool.checks.repo import run_repo_check
from devtool.checks.translations import run_translations_check
from devtool.checks.version import run_version_check
from devtool.context import DevContext, git

_CPP_RE = re.compile(r"\.(h|hpp|cpp|cc)$", re.IGNORECASE)
ALL_CHECKS = ("repo", "qml", "translations", "format")


def _run_whitespace_check(ctx: DevContext, *, staged: bool) -> CheckResult:
    args = ["diff", "--cached", "--check"] if staged else ["diff", "HEAD", "--check"]
    proc = git(ctx.root, *args, check=False)
    if proc.returncode == 0:
        return CheckResult("whitespace", True, "Whitespace check passed.")
    lines = [line for line in (proc.stdout + "\n" + proc.stderr).splitlines() if line.strip()]
    return CheckResult("whitespace", False, f"Whitespace check FAILED ({len(lines)} issue(s)).", lines)


def run_check_command(
    ctx: DevContext,
    *,
    changed: bool = False,
    staged: bool = False,
    base: str = "",
    fix: bool = False,
    require_format: bool = False,
    version_only: bool = False,
    notes_out: Optional[Path] = None,
    only: Sequence[str] = (),
    include_format: bool = False,
) -> int:
    index = RepoIndex(ctx.root)

    if version_only:
        res = run_version_check(index, notes_out=notes_out)
        for v in res.violations:
            print(f"  {v}")
        print(res.summary)
        return 0 if res.ok else 1

    if fix:
        res = run_format_check(ctx, index, base=base, fix=True, require=True)
        for v in res.violations:
            print(v)
        print(res.summary)
        return 0 if res.ok else 1

    selected: List[str] = []
    changed_list: Optional[List[str]] = None
    if only:
        unknown = [name for name in only if name not in ALL_CHECKS and name != "version"]
        if unknown:
            print(f"Unknown check(s): {', '.join(unknown)} (available: {', '.join(ALL_CHECKS)}, version)")
            return 2
        selected = list(only)
    elif changed or staged:
        changed_list = index.changed_files(staged=staged, base=base)
        if not changed_list:
            print("No changes.")
            print("CHECK_OK")
            return 0
        selected.append("repo")
        if any(f.startswith(("qml/", "assets/icons/")) for f in changed_list):
            selected.append("qml")
        if any(f.startswith(("qml/", "src/", "translations/")) for f in changed_list):
            selected.append("translations")
        if any(_CPP_RE.search(f) for f in changed_list):
            selected.append("format")
        selected.append("whitespace")
    else:
        selected = ["repo", "qml", "translations"]
        if include_format or base or require_format:
            selected.append("format")

    def _exec_one(name: str) -> CheckResult:
        if name == "repo":
            return run_repo_check(index, changed_files=changed_list)
        if name == "qml":
            return run_qml_check(index)
        if name == "translations":
            return run_translations_check(index)
        if name == "format":
            return run_format_check(ctx, index, staged=staged, base=base, require=require_format)
        if name == "whitespace":
            return _run_whitespace_check(ctx, staged=staged)
        if name == "version":
            return run_version_check(index, notes_out=notes_out)
        return CheckResult(name, True, "")

    results: Dict[str, CheckResult] = {}
    if len(selected) > 1:
        with ThreadPoolExecutor(max_workers=min(len(selected), 4)) as pool:
            futures = {name: pool.submit(_exec_one, name) for name in selected}
            for name in selected:
                results[name] = futures[name].result()
    else:
        for name in selected:
            results[name] = _exec_one(name)

    failed: List[str] = []
    for name in selected:
        res = results[name]
        print(f">> check:{name}", flush=True)
        for violation in res.violations:
            print(violation)
        print(res.summary)
        if not res.ok:
            failed.append(name)

    if failed:
        print(f"\nCHECK_FAIL: {', '.join(failed)}")
        return 1
    print("\nCHECK_OK")
    return 0
