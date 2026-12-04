"""Precision macOS Qt bundle deployer (replaces slow macdeployqt + prune cycle)."""

from __future__ import annotations

import json
import os
import re
import shutil
from pathlib import Path
from typing import Dict, Iterable, List, Mapping, Optional, Sequence, Set

from devtool.context import DevError, remove_tree, run_cmd

_FRAMEWORK_RE = re.compile(r"([^/]+\.framework)/")
_SYSTEM_DEP_PREFIXES = ("/System/Library/", "/usr/lib/")
_BUNDLE_PREFIXES = ("@rpath/", "@executable_path/", "@loader_path/")

DROPPED_PLUGIN_TYPES = ("platforms", "quick", "platforminputcontexts", "qmltooling", "styles")
DROPPED_PLUGIN_FILES = (
    "networkinformation/libqglib.dylib",
    "sqldrivers/libqsqlodbc.dylib",
    "sqldrivers/libqsqlpsql.dylib",
    "sqldrivers/libqsqlmimer.dylib",
    "sqldrivers/libqsqloci.dylib",
    "sqldrivers/libqsqlibase.dylib",
)
UNUSED_QML_MODULES = tuple(
    f"QtQuick/Controls/{style}"
    for style in (
        "designer",
        "FluentWinUI3",
        "Fusion",
        "Imagine",
        "Material",
        "Universal",
        "Windows",
        "iOS",
        "macOS",
    )
) + ("QtQuick/NativeStyle",)


def is_macho(path: Path) -> bool:
    if path.is_symlink() or not path.is_file():
        return False
    try:
        with path.open("rb") as handle:
            magic = handle.read(4)
    except OSError:
        return False
    return magic in (b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe", b"\xfe\xed\xfa\xcf")


def is_system_dep(dep: str) -> bool:
    return dep.startswith(_SYSTEM_DEP_PREFIXES)


def dependency_bundle_name(dep: str) -> str:
    """Normalize a Mach-O dependency entry to 'QtCore.framework' or 'libfoo.dylib'."""
    match = _FRAMEWORK_RE.search(dep)
    if match:
        return match.group(1)
    return os.path.basename(dep)


def rewrite_dep_to_rpath(dep: str) -> Optional[str]:
    """Return @rpath/... replacement for a non-system dep, or None if no change needed."""
    if is_system_dep(dep) or dep.startswith("@rpath/"):
        return None
    match = _FRAMEWORK_RE.search(dep)
    if match:
        idx = dep.index(match.group(1))
        new_dep = "@rpath/" + dep[idx:]
    else:
        new_dep = "@rpath/" + os.path.basename(dep)
    return new_dep if new_dep != dep else None


def filter_wanted_qml_modules(scan_entries: Sequence[Mapping[str, object]]) -> Set[str]:
    """Filter qmlimportscanner JSON entries down to shipped QML module paths."""
    modules: Set[str] = set()
    for item in scan_entries:
        if item.get("type") != "module":
            continue
        rel = str(item.get("relativePath") or "").replace("\\", "/").strip("/")
        if not rel:
            continue
        if any(rel == unused or rel.startswith(unused + "/") for unused in UNUSED_QML_MODULES):
            continue
        if "VirtualKeyboard" in rel:
            continue
        modules.add(rel)
    return modules


def is_qml_subdir_wanted(relative: str, wanted_modules: Set[str]) -> bool:
    norm = relative.replace("\\", "/").strip("/")
    if any(norm == unused or norm.startswith(unused + "/") for unused in UNUSED_QML_MODULES):
        return False
    if "VirtualKeyboard" in norm:
        return False
    return norm in wanted_modules or any(m.startswith(norm + "/") for m in wanted_modules)


def compute_dependency_closure(roots: Iterable[str], deps_lookup) -> Set[str]:
    """Pure BFS closure over normalized non-system dependency names (unit-testable)."""
    needed: Set[str] = set()
    pending = list(roots)
    visited_nodes = set(pending)
    while pending:
        node = pending.pop()
        for raw_dep in deps_lookup(node):
            if is_system_dep(raw_dep):
                continue
            name = dependency_bundle_name(raw_dep)
            if name not in needed:
                needed.add(name)
            if name not in visited_nodes:
                visited_nodes.add(name)
                pending.append(name)
    return needed


def otool_deps(binary: Path) -> List[str]:
    out = run_cmd(["otool", "-L", str(binary)], capture=True).stdout
    deps: List[str] = []
    for line in out.splitlines()[1:]:
        dep = line.strip().split(" (", 1)[0]
        if dep:
            deps.append(dep)
    if deps and os.path.basename(deps[0]) == binary.name and (
        deps[0].endswith(f"/{binary.name}") or deps[0] == binary.name
    ):
        return deps[1:]
    return deps


def otool_rpaths(binary: Path) -> List[str]:
    out = run_cmd(["otool", "-l", str(binary)], capture=True).stdout
    rpaths: List[str] = []
    in_rpath = False
    for line in out.splitlines():
        stripped = line.strip()
        if stripped.startswith("cmd LC_RPATH"):
            in_rpath = True
        elif stripped.startswith("cmd "):
            in_rpath = False
        elif in_rpath and stripped.startswith("path "):
            rpaths.append(stripped[len("path ") :].split(" (offset", 1)[0].strip())
    return rpaths


def otool_minos(binary: Path) -> str:
    out = run_cmd(["otool", "-l", str(binary)], capture=True).stdout
    in_build = False
    for line in out.splitlines():
        stripped = line.strip()
        if "LC_BUILD_VERSION" in stripped:
            in_build = True
        elif stripped.startswith("cmd "):
            in_build = False
        elif in_build and stripped.startswith("minos "):
            return stripped.split()[1]
    return ""


def _resolve_external_dep(dep: str, *, binary_path: Optional[Path], search_dirs: Sequence[Path]) -> Optional[Path]:
    if is_system_dep(dep):
        return None
    if dep.startswith("/"):
        p = Path(dep)
        return p if p.exists() else None
    if dep.startswith("@loader_path/") and binary_path is not None:
        rel = dep[len("@loader_path/") :]
        candidate = (binary_path.parent / rel).resolve()
        return candidate if candidate.exists() else None
    if dep.startswith("@rpath/"):
        rel = dep[len("@rpath/") :]
        for root in search_dirs:
            candidate = root / rel
            if candidate.exists():
                return candidate
    return None


def _copy_framework(src_fw: Path, dst_frameworks: Path) -> Path:
    """Copy a Qt/macOS framework cleanly (skipping Headers, .prl, debug symbols)."""
    fw_name = src_fw.name
    stem = fw_name[: -len(".framework")]
    dst_fw = dst_frameworks / fw_name
    if dst_fw.exists():
        return dst_fw / "Versions" / "A" / stem

    ver_src = src_fw / "Versions" / "A"
    if not ver_src.is_dir():
        ver_src = (src_fw / "Versions" / "Current").resolve()
    ver_name = ver_src.name if ver_src.parent.name == "Versions" else "A"
    ver_dst = dst_fw / "Versions" / ver_name
    ver_dst.mkdir(parents=True, exist_ok=True)

    binary_src = ver_src / stem
    if not binary_src.is_file():
        binary_src = (src_fw / stem).resolve()
    binary_dst = ver_dst / stem
    shutil.copy2(binary_src, binary_dst)
    os.chmod(binary_dst, 0o755)

    res_src = ver_src / "Resources"
    if res_src.is_dir():
        shutil.copytree(
            res_src,
            ver_dst / "Resources",
            symlinks=True,
            ignore=shutil.ignore_patterns("*.prl", "*.dSYM"),
        )

    versions_dir = dst_fw / "Versions"
    os.symlink(ver_name, versions_dir / "Current")
    os.symlink(f"Versions/Current/{stem}", dst_fw / stem)
    if (ver_dst / "Resources").exists():
        os.symlink("Versions/Current/Resources", dst_fw / "Resources")
    return binary_dst


def _copy_qml_tree_precision(
    qt_qml: Path,
    qml_dst_root: Path,
    plugins_quick_dir: Path,
    wanted_modules: Set[str],
) -> List[Path]:
    copied_plugins: List[Path] = []
    qml_dst_root.mkdir(parents=True, exist_ok=True)
    plugins_quick_dir.mkdir(parents=True, exist_ok=True)

    def _holds_module(folder: Path) -> bool:
        for _, _, files in os.walk(folder):
            if "qmldir" in files:
                return True
        return False

    def _walk(src_dir: Path, rel_prefix: str) -> None:
        dst_dir = qml_dst_root / rel_prefix if rel_prefix else qml_dst_root
        for entry in sorted(src_dir.iterdir(), key=lambda p: p.name):
            rel = f"{rel_prefix}/{entry.name}" if rel_prefix else entry.name
            if entry.is_dir():
                if entry.name == "designer" or "VirtualKeyboard" in entry.name:
                    continue
                if any(rel == u or rel.startswith(u + "/") for u in UNUSED_QML_MODULES):
                    continue
                if _holds_module(entry) and not is_qml_subdir_wanted(rel, wanted_modules):
                    continue
                if not rel_prefix and not is_qml_subdir_wanted(rel, wanted_modules):
                    continue
                _walk(entry, rel)
            elif entry.is_file():
                if not rel_prefix:
                    continue
                if entry.name.endswith((".qmltypes", ".prl")) or "VirtualKeyboard" in entry.name:
                    continue
                dst_dir.mkdir(parents=True, exist_ok=True)
                if entry.suffix == ".dylib" and is_macho(entry.resolve()):
                    plugin_dst = plugins_quick_dir / entry.name
                    if not plugin_dst.exists():
                        shutil.copy2(entry.resolve(), plugin_dst)
                        os.chmod(plugin_dst, 0o755)
                        copied_plugins.append(plugin_dst)
                    link_path = dst_dir / entry.name
                    if link_path.exists() or link_path.is_symlink():
                        link_path.unlink()
                    os.symlink(os.path.relpath(plugin_dst, dst_dir), link_path)
                else:
                    shutil.copy2(entry, dst_dir / entry.name)

    _walk(qt_qml, "")
    return copied_plugins


def _rewrite_macho_paths(
    binary: Path,
    *,
    expected_id: Optional[str],
    required_rpaths: Sequence[str],
    strip_build_rpaths: bool = False,
) -> None:
    os.chmod(binary, 0o755)
    args: List[str] = []
    if expected_id:
        args.extend(["-id", expected_id])

    for dep in otool_deps(binary):
        replacement = rewrite_dep_to_rpath(dep)
        if replacement:
            args.extend(["-change", dep, replacement])

    existing_rpaths = otool_rpaths(binary)
    if strip_build_rpaths:
        for rp in existing_rpaths:
            if not rp.startswith(_BUNDLE_PREFIXES):
                args.extend(["-delete_rpath", rp])
    for rp in required_rpaths:
        if rp not in existing_rpaths:
            args.extend(["-add_rpath", rp])

    if args:
        run_cmd(["install_name_tool", *args, str(binary)])


def _thin_universal_bundle(contents: Path, executable: Path) -> None:
    target_archs = run_cmd(["lipo", "-archs", str(executable)], capture=True).stdout.split()
    if len(target_archs) != 1:
        return
    arch = target_archs[0]
    for path in contents.rglob("*"):
        if not is_macho(path):
            continue
        archs = run_cmd(["lipo", "-archs", str(path)], capture=True).stdout.split()
        if len(archs) < 2:
            continue
        if arch not in archs:
            raise DevError(f"{path.relative_to(contents)} has no {arch} slice.")
        thin = path.with_name(path.name + ".thin")
        run_cmd(["lipo", str(path), "-thin", arch, "-output", str(thin)])
        shutil.copymode(path, thin)
        thin.replace(path)


def prune_unused_frameworks(contents: Path) -> None:
    """Re-prune Frameworks/ after dropping temporary plugins (e.g. libqoffscreen.dylib)."""
    frameworks = contents / "Frameworks"
    plugins = contents / "PlugIns"
    executable = contents / "MacOS" / "SpanTui"
    roots = [executable]
    if plugins.is_dir():
        for p in plugins.rglob("*"):
            if is_macho(p):
                roots.append(p)

    def _bundle_binary(name: str) -> Optional[Path]:
        item = frameworks / name
        if name.endswith(".framework"):
            candidate = item / name[: -len(".framework")]
            return candidate if candidate.exists() else None
        return item if item.exists() else None

    needed: Set[str] = set()
    pending = list(roots)
    while pending:
        cur = pending.pop()
        for dep in otool_deps(cur):
            if is_system_dep(dep):
                continue
            name = dependency_bundle_name(dep)
            if name in needed:
                continue
            needed.add(name)
            nxt = _bundle_binary(name)
            if nxt is not None:
                pending.append(nxt)

    for entry in sorted(frameworks.iterdir(), key=lambda p: p.name):
        if entry.name not in needed:
            remove_tree(entry)
            print(f"pruned Frameworks/{entry.name}")


def verify_macos_bundle_deps(contents: Path) -> None:
    frameworks = contents / "Frameworks"
    missing: List[str] = []
    for path in contents.rglob("*"):
        if not is_macho(path):
            continue
        for dep in otool_deps(path):
            if is_system_dep(dep):
                continue
            if not dep.startswith("@rpath/"):
                missing.append(f"{path.relative_to(contents)} -> non-rpath {dep}")
                continue
            name = dependency_bundle_name(dep)
            expected = (
                frameworks / name / name[: -len(".framework")]
                if name.endswith(".framework")
                else frameworks / name
            )
            if not expected.exists():
                missing.append(f"{path.relative_to(contents)} -> {name}")
    if missing:
        raise DevError("Unresolved macOS bundle dependencies:\n  " + "\n  ".join(missing))


def deploy_macos_bundle(
    *,
    app: Path,
    qml_source_dir: Path,
    qt_libs: Path,
    qt_plugins: Path,
    qt_libexecs: Path,
    qt_qml: Path,
    include_offscreen: bool = True,
) -> None:
    contents = app / "Contents"
    executable = contents / "MacOS" / "SpanTui"
    plugins_dst = contents / "PlugIns"
    frameworks_dst = contents / "Frameworks"
    qml_dst = contents / "Resources" / "qml"
    plugins_dst.mkdir(parents=True, exist_ok=True)
    frameworks_dst.mkdir(parents=True, exist_ok=True)

    scan_out = run_cmd(
        [str(qt_libexecs / "qmlimportscanner"), "-rootPath", str(qml_source_dir), "-importPath", str(qt_qml)],
        capture=True,
    ).stdout
    wanted_modules = filter_wanted_qml_modules(json.loads(scan_out))
    quick_plugins = _copy_qml_tree_precision(qt_qml, qml_dst, plugins_dst / "quick", wanted_modules)

    (contents / "Resources" / "qt.conf").write_text(
        "[Paths]\nPlugins = PlugIns\nImports = Resources/qml\nQml2Imports = Resources/qml\n",
        encoding="utf-8",
    )

    plat_dst = plugins_dst / "platforms"
    plat_dst.mkdir(parents=True, exist_ok=True)
    root_plugins: List[Path] = list(quick_plugins)
    for plat_name in ("libqcocoa.dylib", "libqoffscreen.dylib") if include_offscreen else ("libqcocoa.dylib",):
        src = qt_plugins / "platforms" / plat_name
        if not src.is_file():
            raise DevError(f"Required Qt platform plugin missing: {src}")
        dst = plat_dst / plat_name
        shutil.copy2(src, dst)
        os.chmod(dst, 0o755)
        root_plugins.append(dst)

    search_dirs: List[Path] = [qt_libs]
    for rp in otool_rpaths(executable):
        if not rp.startswith(_BUNDLE_PREFIXES):
            p = Path(rp)
            if p.is_dir() and p not in search_dirs:
                search_dirs.append(p)
    for extra in (Path("/opt/homebrew/lib"), Path("/usr/local/lib")):
        if extra.is_dir() and extra not in search_dirs:
            search_dirs.append(extra)

    resolved_cache: Dict[str, Optional[Path]] = {}

    def _resolve(raw_or_name: str, *, binary_path: Optional[Path] = None) -> Optional[Path]:
        cache_key = f"{binary_path.parent if (binary_path and raw_or_name.startswith('@loader_path/')) else ''}|{raw_or_name}"
        if cache_key in resolved_cache:
            return resolved_cache[cache_key]
        found = _resolve_external_dep(raw_or_name, binary_path=binary_path, search_dirs=search_dirs)
        if not found:
            name = dependency_bundle_name(raw_or_name)
            for root in search_dirs:
                if name.endswith(".framework"):
                    stem = name[: -len(".framework")]
                    cand = root / name / "Versions" / "A" / stem
                    if not cand.exists():
                        cand = root / name / stem
                else:
                    cand = root / name
                if cand.exists():
                    found = cand
                    break
        resolved_cache[cache_key] = found
        return found

    def _qt_closure(seed_binaries: Sequence[Path]) -> Set[str]:
        needed: Set[str] = set()
        pending: List[Path] = list(seed_binaries)
        seen_paths: Set[Path] = set(pending)
        while pending:
            cur = pending.pop()
            for dep in otool_deps(cur):
                if is_system_dep(dep):
                    continue
                name = dependency_bundle_name(dep)
                needed.add(name)
                resolved = _resolve(dep, binary_path=cur) or _resolve(name)
                if resolved and resolved not in seen_paths:
                    seen_paths.add(resolved)
                    pending.append(resolved)
        return needed

    base_needed = _qt_closure([executable, *root_plugins])
    base_qt_frameworks = {n for n in base_needed if n.startswith("Qt") and n.endswith(".framework")}

    all_plugins: List[Path] = list(root_plugins)
    dropped_files = set(DROPPED_PLUGIN_FILES)
    for kind_dir in sorted(qt_plugins.iterdir(), key=lambda p: p.name):
        if not kind_dir.is_dir() or kind_dir.name in DROPPED_PLUGIN_TYPES:
            continue
        for plugin in sorted(kind_dir.rglob("*.dylib")):
            rel = plugin.relative_to(qt_plugins).as_posix()
            if rel in dropped_files or "VirtualKeyboard" in plugin.name or not is_macho(plugin):
                continue
            plugin_qt = {
                dependency_bundle_name(d)
                for d in otool_deps(plugin)
                if not is_system_dep(d) and dependency_bundle_name(d).startswith("Qt")
            }
            if plugin_qt <= base_qt_frameworks:
                dst = plugins_dst / rel
                dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(plugin, dst)
                os.chmod(dst, 0o755)
                all_plugins.append(dst)

    copied_frameworks: Dict[str, Path] = {}
    pending_copy: List[Path] = [executable, *all_plugins]
    inspected: Set[Path] = set()
    while pending_copy:
        cur = pending_copy.pop()
        if cur in inspected:
            continue
        inspected.add(cur)
        for dep in otool_deps(cur):
            if is_system_dep(dep):
                continue
            name = dependency_bundle_name(dep)
            if name in copied_frameworks:
                continue
            src = _resolve(dep, binary_path=cur) or _resolve(name)
            if src is None:
                raise DevError(f"Could not resolve macOS dependency {dep} required by {cur}")
            if name.endswith(".framework"):
                fw_root = src
                while fw_root.name != name and fw_root.parent != fw_root:
                    fw_root = fw_root.parent
                dst_bin = _copy_framework(fw_root, frameworks_dst)
                copied_frameworks[name] = dst_bin
                pending_copy.append(dst_bin)
            else:
                dst_lib = frameworks_dst / name
                shutil.copy2(src.resolve(), dst_lib)
                os.chmod(dst_lib, 0o755)
                copied_frameworks[name] = dst_lib
                pending_copy.append(dst_lib)

    _thin_universal_bundle(contents, executable)
    _rewrite_macho_paths(
        executable,
        expected_id=None,
        required_rpaths=("@executable_path/../Frameworks",),
        strip_build_rpaths=True,
    )
    for plugin in all_plugins:
        depth = len(plugin.relative_to(contents).parts) - 1
        rel_fw = "@loader_path/" + ("../" * depth) + "Frameworks"
        _rewrite_macho_paths(plugin, expected_id=None, required_rpaths=(rel_fw,), strip_build_rpaths=True)
    for name, dst_bin in copied_frameworks.items():
        if name.endswith(".framework"):
            rel_id = f"@rpath/{dst_bin.relative_to(frameworks_dst).as_posix()}"
            _rewrite_macho_paths(dst_bin, expected_id=rel_id, required_rpaths=("@loader_path/../../..",))
        else:
            _rewrite_macho_paths(dst_bin, expected_id=f"@rpath/{name}", required_rpaths=("@loader_path",))

    verify_macos_bundle_deps(contents)
