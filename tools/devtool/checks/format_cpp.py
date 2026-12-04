"""clang-format check over added/modified C++ lines (skips src/terminal/vendor/)."""

from __future__ import annotations

import os
import re
import shutil
from pathlib import Path
from typing import List, Optional

from devtool.checks import CheckResult, RepoIndex
from devtool.context import DevContext, DevError, git, remove_tree, run_cmd

_CPP_EXT_RE = re.compile(r"\.(h|hpp|cpp|cc)$", re.IGNORECASE)
_HUNK_RE = re.compile(r"^@@ -\S+ \+(\d+)(?:,(\d+))? @@")
_VER_RE = re.compile(r"version (\d+)\.")


def find_clang_format(ctx: DevContext) -> Optional[Path]:
    if ctx.config.clang_format:
        p = Path(ctx.config.clang_format)
        return p.resolve() if p.is_file() else None
    found = shutil.which("clang-format")
    if found:
        return Path(found).resolve()
    if os.name == "nt":
        pf = os.environ.get("ProgramFiles")
        if pf:
            cand = Path(pf) / "LLVM" / "bin" / "clang-format.exe"
            if cand.is_file():
                return cand
    return None


def run_format_check(
    ctx: DevContext,
    index: RepoIndex,
    *,
    staged: bool = False,
    base: str = "",
    fix: bool = False,
    require: bool = False,
) -> CheckResult:
    if staged and base:
        raise DevError("--staged and --base exclude each other.")
    if staged and fix:
        raise DevError("--fix rewrites the working tree; use it without --staged.")

    cf = find_clang_format(ctx)
    if cf is None:
        msg = "clang-format not found (PATH, SPANTUI_CLANG_FORMAT, or %ProgramFiles%\\LLVM\\bin)."
        if require:
            return CheckResult("format", False, f"FORMAT_FAIL: {msg}", [msg])
        return CheckResult("format", True, f"WARN: {msg} C++ formatting skipped.")

    pinned = ctx.pinned.get("clangFormat", "")
    ver_out = run_cmd([str(cf), "--version"], check=False, capture=True).stdout.strip()
    m = _VER_RE.search(ver_out)
    if m and pinned and m.group(1) != pinned.split(".", 1)[0]:
        print(f"WARN: {ver_out} differs from pinned clang-format {pinned}; results may differ from CI.")

    diff_args = ["--cached"] if staged else ([base] if base else ["HEAD"])
    diff_files = [
        line
        for line in git(ctx.root, "diff", "--name-only", "--diff-filter=ACMR", *diff_args).stdout.splitlines()
        if line
    ]
    untracked = set() if (staged or base) else set(index.untracked_files())
    cpp_files = sorted(
        {
            f
            for f in (diff_files + list(untracked))
            if _CPP_EXT_RE.search(f) and not f.startswith("src/terminal/vendor/")
        }
    )
    if not cpp_files:
        return CheckResult("format", True, "FORMAT_OK: no C++ changes.")

    stage_root = ctx.dev_dir("tmp", "format-check", create=False)
    if staged:
        remove_tree(stage_root)
        stage_root.mkdir(parents=True, exist_ok=True)

    violations: List[str] = []
    unformatted: List[str] = []
    try:
        for rel in cpp_files:
            line_ranges: List[str] = []
            if rel in untracked:
                line_ranges.append("1:2147483647")
            else:
                diff_out = git(ctx.root, "diff", "-U0", *diff_args, "--", rel).stdout
                for hunk in diff_out.splitlines():
                    hm = _HUNK_RE.match(hunk)
                    if not hm:
                        continue
                    start = int(hm.group(1))
                    count = int(hm.group(2)) if hm.group(2) is not None else 1
                    if count > 0:
                        line_ranges.append(f"{start}:{start + count - 1}")
            if not line_ranges:
                continue

            target = ctx.root / rel
            if staged:
                git(ctx.root, "checkout-index", "--prefix=.dev/tmp/format-check/", "--", rel)
                target = stage_root / rel

            line_args = [f"--lines={rng}" for rng in line_ranges]
            if fix:
                run_cmd([str(cf), "--style=file", "-i", *line_args, str(target)], check=True)
            else:
                proc = run_cmd(
                    [str(cf), "--style=file", "--dry-run", "--Werror", *line_args, str(target)],
                    check=False,
                    capture=True,
                )
                if proc.returncode != 0:
                    unformatted.append(rel)
                    combined = (proc.stderr or "") + "\n" + (proc.stdout or "")
                    shown = 0
                    for line in combined.splitlines():
                        if ": error:" in line or ": warning:" in line:
                            cleaned = line.replace(str(stage_root) + os.sep, "").replace(str(ctx.root) + os.sep, "")
                            violations.append("  " + cleaned)
                            shown += 1
                            if shown >= 5:
                                break
    finally:
        if staged:
            remove_tree(stage_root)

    if fix:
        return CheckResult("format", True, f"FORMAT_FIXED: {len(cpp_files)} file(s)")
    if unformatted:
        violations.append(
            "  Fix them with: python dev.py check --fix"
        )
        return CheckResult(
            "format",
            False,
            f"FORMAT_FAIL: changed lines need clang-format in {len(unformatted)} file(s): {', '.join(unformatted)}",
            violations,
        )
    return CheckResult("format", True, f"FORMAT_OK: {len(cpp_files)} file(s)")
