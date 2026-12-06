"""Unified local & GitHub CI driver (`python dev.py ci`) with affected-test routing."""

from __future__ import annotations

import fnmatch
from typing import List, Optional, Sequence, Set, Tuple

from devtool.cmake_ops import print_ninja_profile
from devtool.commands.build import build_product
from devtool.commands.check import run_check_command
from devtool.commands.test import run_test_command
from devtool.context import DevContext, DevError, git
from devtool.platform.base import PlatformStrategy

FULL_SUITE_PATTERNS: Tuple[str, ...] = (
    "src/core/*",
    "src/platform/*",
    "src/graphics/*",
    "shaders/*",
    "CMakeLists.txt",
    "*/CMakeLists.txt",
    "dev.py",
    "tools/*",
    ".github/*",
    "tests/support/*",
)

PACKAGING_PATTERNS: Tuple[str, ...] = (
    "CMakeLists.txt",
    "*/CMakeLists.txt",
    "installer/*",
    "assets/*",
    "translations/*",
    "shaders/*",
    "src/main.cpp",
    "src/terminal/vendor/*",
    "tools/toolchain-versions.json",
    "tools/devtool/platform/*",
    "tools/devtool/commands/package.py",
    "tools/devtool/commands/release.py",
    ".github/actions/*",
    ".github/workflows/*",
)

TEST_ROUTES: Tuple[Tuple[Tuple[str, ...], Tuple[str, ...]], ...] = (
    (("src/documents/*", "tests/documents/*", "tests/markdown/*"), (r"^documents_unit_tests$",)),
    (("src/workspace/*", "tests/workspace/*"), (r"^workspace_unit_tests$",)),
    (
        ("src/application/*", "src/main.cpp", "qml/*", "translations/*", "assets/*"),
        (r"^application_tests$", r"^workspace_startup_smoke$"),
    ),
    (("src/update/*", "src/monitoring/*", "tests/application/*", "tests/update/*"), (r"^application_tests$",)),
    (("src/git/*", "tests/git/*"), (r"^git_unit_test$", r"^git_smoke_test$")),
    (("src/remote/*", "tests/remote/*"), (r"^remote_unit_test$", r"^remote_security_win_test$")),
    (
        ("src/terminal/*", "tests/terminal/*"),
        (r"^terminal_unit_test$", r"^terminal_session_test$", r"^win_conpty_process_test$", r"^mac_pty_process_test$"),
    ),
    (("tests/core/*",), (r"^core_unit_tests$",)),
    (("tests/platform/*",), (r"^process_containment_test$", r"^credential_protection_test$")),
)


def _matches_any(path: str, patterns: Sequence[str]) -> bool:
    return any(fnmatch.fnmatchcase(path, pat) for pat in patterns)


def affected_test_regex(files: Sequence[str]) -> Optional[str]:
    """Return regex of affected CTest names, '' if none, or None to fall back to full suite."""
    selected: Set[str] = set()
    for raw in files:
        norm = raw.strip().replace("\\", "/")
        if not norm:
            continue
        if _matches_any(norm, FULL_SUITE_PATTERNS):
            return None
        matched = False
        for patterns, tests in TEST_ROUTES:
            if _matches_any(norm, patterns):
                matched = True
                selected.update(tests)
        if not matched and (norm.startswith("src/") or norm.startswith("tests/")):
            return None
    return "|".join(sorted(selected))


def touches_packaging_paths(files: Sequence[str]) -> bool:
    """Return True if any changed file can affect release packaging or installer output."""
    for raw in files:
        norm = raw.strip().replace("\\", "/")
        if norm and _matches_any(norm, PACKAGING_PATTERNS):
            return True
    return False


def run_ci_command(
    ctx: DevContext,
    platform: PlatformStrategy,
    *,
    core: bool = False,
    base: str = "",
    skip_check: bool = False,
    jobs: int = 0,
    show_profile: bool = False,
) -> int:
    if not skip_check:
        rc = run_check_command(ctx)
        if rc != 0:
            print("CI_FAIL: check")
            return rc

    label = ""
    regex = ""
    test_desc = "full suite"

    if core:
        resolved_base = base
        if not resolved_base:
            proc = git(ctx.root, "merge-base", "origin/dev", "HEAD", check=False)
            resolved_base = proc.stdout.strip() if proc.returncode == 0 else ""
            if not resolved_base:
                raise DevError("No merge base with origin/dev; pass --base <revision>.")
        diff_out = git(ctx.root, "diff", "--name-only", resolved_base).stdout
        files: List[str] = [line for line in diff_out.splitlines() if line]
        untracked = git(ctx.root, "ls-files", "--others", "--exclude-standard").stdout
        files.extend(line for line in untracked.splitlines() if line)
        affected = affected_test_regex(files)
        print(f"Changed since {resolved_base[:12]}: {len(files)} file(s)")
        if affected is None:
            test_desc = "full suite: changes reach foundation libraries, build scripts, tools, or test support"
        else:
            label = "core"
            regex = affected
            test_desc = f"core + affected: {affected}" if affected else "core"

    print(">> build", flush=True)
    _, _, build_dir, _ = build_product(
        ctx,
        platform,
        configuration="Debug",
        jobs=jobs,
        for_ci=True,
        show_profile=False,
    )

    print(f">> test ({test_desc})", flush=True)
    test_rc = run_test_command(
        ctx,
        platform,
        label=label,
        regex=regex,
        configuration="Debug",
        jobs=jobs,
        for_ci=True,
    )

    if show_profile or ctx.config.build_profile or ctx.config.in_ci:
        print_ninja_profile(build_dir)

    if test_rc != 0:
        print("CI_FAIL: test")
        return test_rc
    print("CI_OK")
    return 0
