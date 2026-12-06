"""Release version gate: CMake X.Y.Z, brand manifests, CHANGELOG.md, origin tag ordering."""

from __future__ import annotations

import re
from pathlib import Path
from typing import List, Optional, Tuple

from devtool.checks import CheckResult, RepoIndex
from devtool.context import git

_CMAKE_VER_RE = re.compile(r"^project\(SpanTui\s+VERSION\s+(\S+)", re.MULTILINE)
_SEMVER_RE = re.compile(r"^(\d+)\.(\d+)\.(\d+)$")
_IDENTITY_RE = re.compile(r'<assemblyIdentity\b[^>]*?\bversion="([^"]+)"')
_STABLE_TAG_RE = re.compile(r"^v(\d+)\.(\d+)\.(\d+)$")


def _parse_semver(text: str) -> Optional[Tuple[int, int, int]]:
    m = _SEMVER_RE.match(text)
    if not m:
        return None
    return (int(m.group(1)), int(m.group(2)), int(m.group(3)))


def _extract_changelog_section(lines: List[str], pattern: re.Pattern[str]) -> Optional[List[str]]:
    headings = [i for i, line in enumerate(lines) if line.startswith("## ")]
    for pos, idx in enumerate(headings):
        if not pattern.match(lines[idx]):
            continue
        end = headings[pos + 1] if pos + 1 < len(headings) else len(lines)
        return lines[idx + 1 : end]
    return None


def run_version_check(
    index: RepoIndex,
    *,
    notes_out: Optional[Path] = None,
    check_origin_tags: bool = True,
) -> CheckResult:
    violations: List[str] = []
    cmake_text = index.read_text(index.root / "CMakeLists.txt")
    m = _CMAKE_VER_RE.search(cmake_text)
    if not m:
        return CheckResult("version", False, "VERSION_FAIL: no project(SpanTui VERSION ...) in CMakeLists.txt")
    version = m.group(1)
    parsed = _parse_semver(version)
    if parsed is None:
        return CheckResult("version", False, f"VERSION_FAIL: '{version}' in CMakeLists.txt is not X.Y.Z")

    # 1. Windows manifests
    for manifest in index.files_under("assets/brand", suffixes=(".manifest",)):
        text = index.read_text(manifest)
        ident = _IDENTITY_RE.search(text)
        if not ident:
            violations.append(f"assets/brand/{manifest.name}: no assemblyIdentity version")
        elif ident.group(1) != f"{version}.0":
            violations.append(
                f"assets/brand/{manifest.name}: assemblyIdentity version {ident.group(1)}, expected {version}.0"
            )

    # 2. CHANGELOG.md
    changelog_lines = index.read_text(index.root / "CHANGELOG.md").splitlines()
    unreleased = _extract_changelog_section(changelog_lines, re.compile(r"^## \[Unreleased\]"))
    if unreleased is not None and any(line.strip() for line in unreleased):
        violations.append(
            f"CHANGELOG.md: entries are still under ## [Unreleased]; move them under ## [{version}] "
            f"(raise the version first if {version} is already released)"
        )
    notes = _extract_changelog_section(changelog_lines, re.compile(rf"^## \[{re.escape(version)}\]"))
    if notes is None:
        violations.append(f"CHANGELOG.md: no ## [{version}] section")
    elif not any(line.strip() for line in notes):
        violations.append(f"CHANGELOG.md: the ## [{version}] section is empty")

    # 3. origin tag monotonicity
    if check_origin_tags:
        proc = git(index.root, "ls-remote", "--tags", "origin", "refs/tags/v*", check=False)
        if proc.returncode != 0:
            violations.append("origin: cannot list tags (git ls-remote failed)")
        else:
            tags = set()
            for line in proc.stdout.splitlines():
                parts = line.split()
                if len(parts) >= 2:
                    tag = parts[1].removeprefix("refs/tags/").removesuffix("^{}")
                    tags.add(tag)
            stable = sorted(
                (
                    (int(tm.group(1)), int(tm.group(2)), int(tm.group(3)))
                    for t in tags
                    if (tm := _STABLE_TAG_RE.match(t))
                )
            )
            if f"v{version}" in tags:
                violations.append(
                    f"origin: v{version} is already released; raise project(SpanTui VERSION ...) in CMakeLists.txt"
                )
            elif stable and parsed <= stable[-1]:
                latest_str = ".".join(str(x) for x in stable[-1])
                violations.append(f"origin: {version} is not above the latest stable release v{latest_str}")

    if violations:
        return CheckResult(
            "version",
            False,
            f"VERSION_FAIL: {version} is not ready to release ({len(violations)} violation(s))",
            violations,
        )

    if notes_out is not None and notes is not None:
        notes_out.parent.mkdir(parents=True, exist_ok=True)
        notes_out.write_text("\n".join(notes).strip() + "\n", encoding="utf-8", newline="\n")

    return CheckResult("version", True, f"VERSION_OK: {version}")
