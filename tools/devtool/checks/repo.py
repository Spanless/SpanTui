"""Repository contract gate: layout, docs/provenance, comment anti-bloat, and CMake/CTest budgets."""

from __future__ import annotations

import os
import re
import unicodedata
from pathlib import Path
from typing import Dict, List, Optional, Sequence, Set, Tuple
from urllib.parse import unquote

from devtool.checks import CheckResult, RepoIndex, line_number_at
from devtool.context import sha256_file

ALLOWED_ROOT_ENTRIES: Set[str] = {
    "AGENTS.md",
    "README.md",
    "README.zh-CN.md",
    "CONTRIBUTING.md",
    "SECURITY.md",
    "CODE_OF_CONDUCT.md",
    "CHANGELOG.md",
    "LICENSE",
    "CMakeLists.txt",
    "dev.py",
    ".env.example",
    ".gitignore",
    ".gitattributes",
    ".editorconfig",
    ".clang-format",
    ".githooks/",
    ".github/",
    "src/",
    "qml/",
    "shaders/",
    "assets/",
    "translations/",
    "installer/",
    "tests/",
    "tools/",
    "docs/",
    "target/",
    ".dev/",
    ".env",
}
_ALLOWED_ROOT_LOWER = {item.lower() for item in ALLOWED_ROOT_ENTRIES}

MAX_NON_LEGAL_FILES = 6
MAX_NON_LEGAL_FILE_LINES = 90
MAX_NON_LEGAL_TOTAL_LINES = 320
MAX_COMMENT_BLOCK_LINES = 5
MAX_OVERALL_COMMENT_RATIO = 0.025
MAX_HEADER_COMMENT_RATIO = 0.05
MAX_CTEST_TARGETS = 16

_ALLOWED_DOCS_SUBDIRS = {"docs/legal", "docs/legal/licenses"}
_ROOT_MARKDOWN = ("AGENTS.md", "README.md", "README.zh-CN.md", "CONTRIBUTING.md")
_VENDOR_BINARIES = (
    ("docs/legal/libghostty-vt.md", "src/terminal/vendor/libghostty-vt/lib/libghostty-vt.a"),
    ("docs/legal/conpty.md", "src/terminal/vendor/conpty/x64/conpty.dll"),
    ("docs/legal/conpty.md", "src/terminal/vendor/conpty/x64/OpenConsole.exe"),
)

_FIRST_PARTY_EXTS = (".h", ".hpp", ".cpp", ".cc", ".c", ".mm", ".qml", ".js")
_HEADER_EXTS = {".h", ".hpp"}
_TEST_SOURCE_EXTS = (".h", ".hpp", ".cpp", ".cc", ".c", ".mm")
_BINARY_EXTS = {
    ".a", ".dll", ".exe", ".lib", ".so", ".dylib", ".o", ".obj", ".pdb",
    ".png", ".jpg", ".jpeg", ".gif", ".webp", ".ico", ".icns", ".bmp",
    ".ttf", ".otf", ".woff", ".woff2", ".eot",
    ".zip", ".tar", ".gz", ".xz", ".7z", ".nupkg", ".msi", ".msix", ".pdf",
    ".qm", ".rcc", ".qsb", ".spv", ".pyc", ".pyo",
}

_COMPILE_DEF_RE = re.compile(r"\b(?:target_|add_)compile_definitions\s*\(([^)]*)\)", re.IGNORECASE | re.DOTALL)
_PATH_EXPR_RE = re.compile(
    r"\$\{(?:CMAKE|PROJECT)_(?:CURRENT_)?(?:SOURCE|BINARY)_DIR\}|\$<TARGET_[A-Z_]*FILE[A-Z_]*:"
)
_FENCE_RE = re.compile(r"^[ \t]*```.*?^[ \t]*```[^\n]*$", re.MULTILINE | re.DOTALL)
_HEADING_RE = re.compile(r"^#{1,6}\s+(.+?)\s*#*\s*$", re.MULTILINE)
_LINK_RE = re.compile(r"\]\(([^)\s]+)\)")
_BANNER_RE = re.compile(r"(?:^|//|/\*)\s*(?:-{4,}|={4,})")
_MARKER_RE = re.compile(r"\b(TODO|FIXME|HACK|XXX)\b")
_DOC_REF_RE = re.compile(r"\bdocs/[\w./-]+\.md")
_FONT_CALL_RE = re.compile(r"^\s*spantui_add_font_resources\s*\(([^)]+)\)", re.MULTILINE)
_BENCHMARK_RE = re.compile(
    r"^\s*(?:qt_add_executable|add_executable|spantui_add_\w+)\s*\(\s*([A-Za-z0-9_-]*_benchmark)\b",
    re.MULTILINE | re.IGNORECASE,
)
_LIB_TEST_RE = re.compile(r"\bspantui_add_library_test\s*\(\s*([A-Za-z_][A-Za-z0-9_-]*)\b([^)]*)\)", re.DOTALL)
_LINK_LIBS_RE = re.compile(r"\btarget_link_libraries\s*\(\s*([A-Za-z_][A-Za-z0-9_-]*)\b([^)]*)\)", re.DOTALL)
_SPAN_APP_RE = re.compile(r"\bSpanApplication\b")
_SPANTUI_TEST_RE = re.compile(
    r"^\s*spantui_add_(?:library|terminal)_test\s*\(\s*([A-Za-z_][A-Za-z0-9_-]*)\b", re.MULTILINE
)
_ADD_TEST_RE = re.compile(r"^\s*add_test\s*\(\s*NAME\s+([A-Za-z_][A-Za-z0-9_-]*)\b", re.MULTILINE)
_QSLEEP_RE = re.compile(r"\bQTest::qSleep\s*\(")
_QTEST_MAIN_RE = re.compile(r"\bQTEST_MAIN\s*\(")


def _heading_slug(heading: str) -> str:
    kept = []
    for ch in heading.strip().lower():
        if ch in ("_", "-", " "):
            kept.append(ch)
        else:
            cat = unicodedata.category(ch)
            if cat and cat[0] in ("L", "N"):
                kept.append(ch)
    return "".join(kept).replace(" ", "-")


def _heading_slugs(index: RepoIndex, path: Path) -> Set[str]:
    text = _FENCE_RE.sub("", index.read_text(path))
    return {_heading_slug(m.group(1)) for m in _HEADING_RE.finditer(text)}


def _trailing_line_comment(line: str) -> str:
    if 'R"' in line:
        return ""
    in_double = False
    in_single = False
    escaped = False
    for k in range(len(line) - 1):
        ch = line[k]
        if escaped:
            escaped = False
            continue
        if (in_double or in_single) and ch == "\\":
            escaped = True
            continue
        if not in_single and ch == '"':
            in_double = not in_double
            continue
        if not in_double and ch == "'":
            in_single = not in_single
            continue
        if not in_double and not in_single and ch == "/" and line[k + 1] == "/":
            return line[k:]
    return ""


def _machine_path_needles(root: Path) -> List[str]:
    needles: Set[str] = set()
    for raw in (str(root), os.environ.get("USERPROFILE", ""), os.environ.get("HOME", "")):
        cleaned = raw.rstrip("\\/")
        if len(cleaned) < 4:
            continue
        for variant in (cleaned, cleaned.replace("\\", "/"), cleaned.replace("\\", "\\\\")):
            needles.add(variant.lower())
    return sorted(needles)


def _check_layout(index: RepoIndex, violations: List[str], changed_files: Optional[Sequence[str]]) -> None:
    def add(rule: str, loc: str, msg: str) -> None:
        violations.append(f"{loc}  [{rule}] {msg}")

    all_entries = index.tracked_and_untracked()

    # 1. Root whitelist (stat only entries whose top-level root is outside the whitelist)
    bad_roots: Set[str] = set()
    for entry in all_entries:
        root_key = entry.split("/", 1)[0] + "/" if "/" in entry else entry
        if root_key.lower() in _ALLOWED_ROOT_LOWER or root_key in bad_roots:
            continue
        if (index.root / entry).exists():
            bad_roots.add(root_key)
    for entry in sorted(bad_roots):
        add(
            "root",
            entry,
            "not in allowed root layout (tools/devtool/checks/repo.py): move under .dev/ or target/",
        )

    # 2. Tracked symlinks (git mode 120000)
    for rel in index.tracked_symlinks():
        add("link", rel, "tracked symbolic link")

    # 3. Machine-specific absolute paths (changed files only in incremental mode; cached text in full mode)
    needles = _machine_path_needles(index.root)
    if needles:
        needle_re = re.compile("|".join(re.escape(n) for n in needles), re.IGNORECASE)
        scan_candidates = list(changed_files) if changed_files is not None else all_entries
        for rel in scan_candidates:
            if rel.lower().startswith("src/terminal/vendor/"):
                continue
            path = index.root / rel
            if path.suffix.lower() in _BINARY_EXTS or not path.is_file():
                continue
            text = index.read_text(path)
            if "\x00" in text or not needle_re.search(text):
                continue
            hit_lines = [
                str(lineno)
                for lineno, line in enumerate(text.splitlines(), start=1)
                if needle_re.search(line)
            ]
            if hit_lines:
                add(
                    "machine",
                    f"{rel}:{hit_lines[0]}",
                    f"absolute path of this checkout or user profile ({len(hit_lines)} line(s)): "
                    "use a repository-relative path, .env or an environment placeholder",
                )

    # 4. CMake compile_definitions must not embed checkout/build paths (breaks cross-worktree sccache)
    cmake_files = [
        rel
        for rel in all_entries
        if rel.rsplit("/", 1)[-1] == "CMakeLists.txt" or rel.endswith(".cmake")
    ]
    for rel in cmake_files:
        path = index.root / rel
        if not path.is_file():
            continue
        text = index.read_text(path)
        for match in _COMPILE_DEF_RE.finditer(text):
            if _PATH_EXPR_RE.search(match.group(1)):
                add(
                    "define",
                    f"{rel}:{line_number_at(text, match.start())}",
                    "compile definition carries a checkout or build-tree path: objects are shared between checkouts (docs/dev.md)",
                )


def _check_docs(index: RepoIndex, violations: List[str], *, check_vendor_hashes: bool) -> Tuple[int, int]:
    def add(rule: str, loc: str, msg: str) -> None:
        violations.append(f"{loc}  [{rule}] {msg}")

    docs_dir = index.root / "docs"
    if docs_dir.is_dir():
        for subdir in sorted(p for p in docs_dir.rglob("*") if p.is_dir()):
            rel = index.rel(subdir)
            if rel.lower() not in _ALLOWED_DOCS_SUBDIRS:
                add(
                    "budget-dir",
                    rel,
                    "forbidden docs/ subdirectory (only docs/legal and docs/legal/licenses are allowed)",
                )

    doc_markdown = index.files_under("docs", suffixes=(".md",))
    non_legal = [p for p in doc_markdown if not index.rel(p).lower().startswith("docs/legal/")]
    if len(non_legal) > MAX_NON_LEGAL_FILES:
        add("budget-files", "docs/", f"non-legal doc count {len(non_legal)} exceeds limit {MAX_NON_LEGAL_FILES}")

    total_non_legal_lines = 0
    for doc in non_legal:
        line_count = len(index.read_text(doc).splitlines())
        total_non_legal_lines += line_count
        if line_count > MAX_NON_LEGAL_FILE_LINES:
            add(
                "budget-lines",
                index.rel(doc),
                f"{line_count} lines exceeds per-file limit {MAX_NON_LEGAL_FILE_LINES}",
            )
    if total_non_legal_lines > MAX_NON_LEGAL_TOTAL_LINES:
        add(
            "budget-total",
            "docs/",
            f"total non-legal doc lines {total_non_legal_lines} exceeds limit {MAX_NON_LEGAL_TOTAL_LINES}",
        )

    markdown_files = [
        index.root / name for name in _ROOT_MARKDOWN if (index.root / name).is_file()
    ] + doc_markdown

    slug_cache: Dict[Path, Set[str]] = {}
    for md in markdown_files:
        rel = index.rel(md)
        text = _FENCE_RE.sub("", index.read_text(md))
        for match in _LINK_RE.finditer(text):
            target = match.group(1)
            if target.startswith(("http://", "https://", "mailto:")):
                continue
            path_part, _, anchor = target.partition("#")
            resolved = (md.parent / unquote(path_part)).resolve() if path_part else md.resolve()
            if not resolved.exists():
                add("link", rel, f"missing target: {target}")
                continue
            if anchor and resolved.suffix.lower() == ".md":
                if resolved not in slug_cache:
                    slug_cache[resolved] = _heading_slugs(index, resolved)
                if unquote(anchor).lower() not in slug_cache[resolved]:
                    add("anchor", rel, f"no heading for #{anchor} in {path_part}")

    if check_vendor_hashes:
        for doc_rel, bin_rel in _VENDOR_BINARIES:
            bin_path = index.root / bin_rel
            doc_path = index.root / doc_rel
            if not bin_path.is_file():
                add("vendor", doc_rel, f"missing binary: {bin_rel}")
                continue
            if not doc_path.is_file():
                add("vendor", doc_rel, "missing legal provenance doc")
                continue
            digest = sha256_file(bin_path)
            if digest.lower() not in index.read_text(doc_path).lower():
                add("vendor", doc_rel, f"does not record the SHA-256 of {bin_rel} ({digest})")

    return len(non_legal), total_non_legal_lines


def _check_comments_and_doc_refs(index: RepoIndex, violations: List[str]) -> Tuple[float, float]:
    def add(rule: str, loc: str, msg: str) -> None:
        violations.append(f"{loc}  [{rule}] {msg}")

    def check_comment_text(rel: str, lineno: int, text: str) -> None:
        if _BANNER_RE.search(text):
            add("comment-banner", f"{rel}:{lineno}", "section banner divider (---- / ====) is forbidden")
        m = _MARKER_RE.search(text)
        if m:
            add("comment-marker", f"{rel}:{lineno}", f"forbidden {m.group(1)} comment marker")

    total_comment_lines = 0
    total_code_lines = 0
    header_comment_lines = 0
    header_code_lines = 0

    for dir_name in ("src", "qml"):
        for path in index.files_under(dir_name, suffixes=_FIRST_PARTY_EXTS):
            rel = index.rel(path)
            if rel.lower().startswith("src/terminal/vendor/"):
                continue
            text = index.read_text(path)
            if "docs/" in text:
                for match in _DOC_REF_RE.finditer(text):
                    doc_rel = match.group(0)
                    if not (index.root / doc_rel).is_file():
                        add("dead-doc-ref", f"{rel}:{line_number_at(text, match.start())}", f"missing doc: {doc_rel}")

            is_header = dir_name == "src" and path.suffix.lower() in _HEADER_EXTS
            in_block = False
            run_len = 0
            run_start = 0

            for idx, line in enumerate(text.splitlines(), start=1):
                trimmed = line.strip()
                is_comment = False
                comment_text = ""

                if in_block:
                    is_comment = True
                    comment_text = line
                    if "*/" in trimmed:
                        in_block = False
                elif not trimmed:
                    if run_len > MAX_COMMENT_BLOCK_LINES:
                        add(
                            "comment-block",
                            f"{rel}:{run_start}",
                            f"{run_len}-line contiguous comment block exceeds max {MAX_COMMENT_BLOCK_LINES}",
                        )
                    run_len = 0
                    continue
                elif trimmed.startswith("//"):
                    is_comment = True
                    comment_text = trimmed
                elif trimmed.startswith("/*"):
                    is_comment = True
                    comment_text = trimmed
                    if len(trimmed) < 4 or "*/" not in trimmed[2:]:
                        in_block = True
                else:
                    if run_len > MAX_COMMENT_BLOCK_LINES:
                        add(
                            "comment-block",
                            f"{rel}:{run_start}",
                            f"{run_len}-line contiguous comment block exceeds max {MAX_COMMENT_BLOCK_LINES}",
                        )
                    run_len = 0
                    total_code_lines += 1
                    if is_header:
                        header_code_lines += 1
                    if "//" in line and (_MARKER_RE.search(line) or "----" in line or "====" in line):
                        trailing = _trailing_line_comment(line)
                        if trailing:
                            check_comment_text(rel, idx, trailing)
                    continue

                if is_comment:
                    total_comment_lines += 1
                    if is_header:
                        header_comment_lines += 1
                    if run_len == 0:
                        run_start = idx
                    run_len += 1
                    check_comment_text(rel, idx, comment_text)

            if run_len > MAX_COMMENT_BLOCK_LINES:
                add(
                    "comment-block",
                    f"{rel}:{run_start}",
                    f"{run_len}-line contiguous comment block exceeds max {MAX_COMMENT_BLOCK_LINES}",
                )

    root_cmake = index.root / "CMakeLists.txt"
    if root_cmake.is_file():
        cmake_text = index.read_text(root_cmake)
        if "docs/" in cmake_text:
            for match in _DOC_REF_RE.finditer(cmake_text):
                doc_rel = match.group(0)
                if not (index.root / doc_rel).is_file():
                    add(
                        "dead-doc-ref",
                        f"CMakeLists.txt:{line_number_at(cmake_text, match.start())}",
                        f"missing doc: {doc_rel}",
                    )

    overall_ratio = total_comment_lines / total_code_lines if total_code_lines > 0 else 0.0
    header_ratio = header_comment_lines / header_code_lines if header_code_lines > 0 else 0.0
    if overall_ratio > MAX_OVERALL_COMMENT_RATIO:
        add(
            "comment-ratio",
            "src/+qml/",
            f"first-party comment ratio {overall_ratio:.2%} ({total_comment_lines}/{total_code_lines}) exceeds {MAX_OVERALL_COMMENT_RATIO:.1%}",
        )
    if header_ratio > MAX_HEADER_COMMENT_RATIO:
        add(
            "header-comment-ratio",
            "src/**/*.h",
            f"header comment ratio {header_ratio:.2%} ({header_comment_lines}/{header_code_lines}) exceeds {MAX_HEADER_COMMENT_RATIO:.1%}",
        )
    return overall_ratio, header_ratio


def _check_cmake_and_tests(index: RepoIndex, violations: List[str]) -> int:
    def add(rule: str, loc: str, msg: str) -> None:
        violations.append(f"{loc}  [{rule}] {msg}")

    root_cmake = index.root / "CMakeLists.txt"
    ctest_targets: Set[str] = set()
    if root_cmake.is_file():
        cmake_clean = re.sub(r"#[^\r\n]*", "", index.read_text(root_cmake))

        font_calls = list(_FONT_CALL_RE.finditer(cmake_clean))
        if len(font_calls) > 1:
            add(
                "font-qrc",
                "CMakeLists.txt",
                f"spantui_add_font_resources() called {len(font_calls)} times (max 1: SpanTui only)",
            )
        for m in font_calls:
            target = m.group(1).strip()
            if target != "SpanTui":
                add("font-qrc", "CMakeLists.txt", f"spantui_add_font_resources({target}) forbidden outside SpanTui")

        for m in _BENCHMARK_RE.finditer(cmake_clean):
            add("benchmark-target", "CMakeLists.txt", f"forbidden benchmark target: {m.group(1)}")

        app_link_targets: Set[str] = set()
        for m in _LIB_TEST_RE.finditer(cmake_clean):
            if _SPAN_APP_RE.search(m.group(2)):
                app_link_targets.add(m.group(1))
        for m in _LINK_LIBS_RE.finditer(cmake_clean):
            if m.group(1) != "SpanTui" and _SPAN_APP_RE.search(m.group(2)):
                app_link_targets.add(m.group(1))
        if len(app_link_targets) > 1:
            add(
                "span-application-link",
                "CMakeLists.txt",
                f"SpanApplication linked by {len(app_link_targets)} test targets (max 1): {', '.join(sorted(app_link_targets))}",
            )

        for m in _SPANTUI_TEST_RE.finditer(cmake_clean):
            ctest_targets.add(m.group(1))
        for m in _ADD_TEST_RE.finditer(cmake_clean):
            if m.group(1) != "workspace_startup_smoke":
                ctest_targets.add(m.group(1))
        if len(ctest_targets) > MAX_CTEST_TARGETS:
            add(
                "test-target-budget",
                "CMakeLists.txt",
                f"{len(ctest_targets)} QtTest CTest targets defined (max {MAX_CTEST_TARGETS})",
            )

    for path in index.files_under("tests", suffixes=_TEST_SOURCE_EXTS):
        rel = index.rel(path)
        for lineno, line in enumerate(index.read_text(path).splitlines(), start=1):
            if line.strip().startswith("//"):
                continue
            if _QSLEEP_RE.search(line):
                add("test-qsleep", f"{rel}:{lineno}", "QTest::qSleep() is forbidden in tests")
            if _QTEST_MAIN_RE.search(line):
                add(
                    "test-qtest-main",
                    f"{rel}:{lineno}",
                    "QTEST_MAIN() is forbidden (use QTEST_GUILESS_MAIN, QTEST_APPLESS_MAIN, or runSuites)",
                )

    return len(ctest_targets)


def run_repo_check(index: RepoIndex, *, changed_files: Optional[Sequence[str]] = None) -> CheckResult:
    violations: List[str] = []
    full = changed_files is None
    changed_list = list(changed_files) if changed_files is not None else []

    _check_layout(index, violations, changed_files)

    need_docs = full or any(f.startswith("docs/") or f in _ROOT_MARKDOWN for f in changed_list)
    need_vendor_hash = full or any(
        f.startswith(("docs/legal/", "src/terminal/vendor/")) for f in changed_list
    )
    need_comments = full or any(
        f.startswith(("src/", "qml/")) or f == "CMakeLists.txt" for f in changed_list
    )
    need_cmake = full or any(
        f.startswith("tests/") or f == "CMakeLists.txt" or f.endswith(".cmake") for f in changed_list
    )

    stats: List[str] = []
    if need_docs:
        doc_count, doc_lines = _check_docs(index, violations, check_vendor_hashes=need_vendor_hash)
        stats.append(f"docs {doc_count}/{doc_lines}L")
    if need_comments:
        overall, header = _check_comments_and_doc_refs(index, violations)
        stats.append(f"comments {overall:.2%}/{header:.2%}")
    if need_cmake:
        ctest_count = _check_cmake_and_tests(index, violations)
        stats.append(f"tests {ctest_count}/{MAX_CTEST_TARGETS}")

    ok = len(violations) == 0
    detail = f" ({', '.join(stats)})" if stats else ""
    summary = f"Repo check passed{detail}." if ok else f"Repo check FAILED: {len(violations)} violation(s)."
    return CheckResult("repo", ok, summary, violations)
