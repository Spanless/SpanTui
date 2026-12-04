"""Shared CMake configure/build operations and cross-platform Ninja log profiler."""

from __future__ import annotations

import re
from collections import defaultdict
from pathlib import Path
from typing import Dict, List, Mapping, Optional, Sequence, Tuple

from devtool.context import DevContext, remove_tree, run_cmd, timed_step
from devtool.platform.base import PlatformStrategy, ToolchainInfo

_QT6_CORE_RE = re.compile(r"^Qt6Core_DIR:[A-Z]+=(.+)$", re.MULTILINE)
_HOME_DIR_RE = re.compile(r"^CMAKE_HOME_DIRECTORY:INTERNAL=(.+)$", re.MULTILINE)


def _norm(path_str: str) -> str:
    return path_str.strip().replace("\\", "/").rstrip("/").lower()


def is_ninja_cache(build_dir: Path) -> bool:
    cache = build_dir / "CMakeCache.txt"
    if not cache.is_file():
        return False
    text = cache.read_text(encoding="utf-8", errors="replace")
    return "CMAKE_GENERATOR:INTERNAL=Ninja" in text


def is_foreign_qt(build_dir: Path, qt_root: Path) -> bool:
    cache = build_dir / "CMakeCache.txt"
    if not cache.is_file():
        return False
    match = _QT6_CORE_RE.search(cache.read_text(encoding="utf-8", errors="replace"))
    if not match:
        return False
    return not (_norm(match.group(1)) + "/").startswith(_norm(str(qt_root)) + "/")


def is_foreign_source(build_dir: Path, source_dir: Path) -> bool:
    cache = build_dir / "CMakeCache.txt"
    if not cache.is_file():
        return False
    match = _HOME_DIR_RE.search(cache.read_text(encoding="utf-8", errors="replace"))
    if not match:
        return False
    return _norm(match.group(1)) != _norm(str(source_dir))


def is_build_tree_current(build_dir: Path, configure_args: Sequence[str]) -> bool:
    stamp = build_dir / ".spantui-configure"
    if not (build_dir / "build.ninja").is_file() or not is_ninja_cache(build_dir) or not stamp.is_file():
        return False
    return stamp.read_text(encoding="utf-8") == "\n".join(configure_args)


def configure_build_tree(
    ctx: DevContext,
    platform: PlatformStrategy,
    toolchain: ToolchainInfo,
    env: Mapping[str, str],
    *,
    source_dir: Optional[Path] = None,
    build_dir: Path,
    build_type: str = "Debug",
    for_package: bool = False,
    for_ci: bool = False,
    extra_args: Sequence[str] = (),
    force: bool = False,
) -> None:
    src = source_dir or ctx.root
    platform_args = platform.cmake_configure_args(
        ctx,
        toolchain,
        build_type,
        for_package=for_package,
        for_ci=for_ci,
        extra_args=extra_args,
    )
    args = ["-S", str(src), "-B", str(build_dir), "-G", "Ninja", *platform_args]

    foreign_qt = is_foreign_qt(build_dir, toolchain.qt_root)
    if not force and not foreign_qt and is_build_tree_current(build_dir, args):
        print(f"Using existing build directory: {build_dir}")
        return

    cache = build_dir / "CMakeCache.txt"
    if cache.is_file():
        reason = ""
        if not is_ninja_cache(build_dir):
            reason = "uses a non-Ninja generator"
        elif foreign_qt:
            reason = "was configured against another Qt"
        elif is_foreign_source(build_dir, src):
            reason = "was configured for another source folder"
        if reason:
            print(f"Build tree {reason}; resetting CMake cache in {build_dir}")
            cache.unlink(missing_ok=True)
            remove_tree(build_dir / "CMakeFiles")

    with timed_step(f"CMake configure ({build_type})"):
        run_cmd([str(toolchain.cmake), *args], env=env, check=True)
    (build_dir / ".spantui-configure").write_text("\n".join(args), encoding="utf-8")


def run_cmake_build(
    toolchain: ToolchainInfo,
    build_dir: Path,
    env: Mapping[str, str],
    *,
    targets: Sequence[str] = ("SpanTui",),
    jobs: int = 0,
) -> None:
    filtered = [t for t in targets if t]
    args: List[str] = [str(toolchain.cmake), "--build", str(build_dir)]
    if filtered:
        args.extend(["--target", *filtered])
    if jobs > 0:
        args.extend(["--parallel", str(jobs)])
    else:
        args.append("--parallel")
    run_cmd(args, env=env, check=True)


def _classify_ninja_output(output: str) -> str:
    norm = output.replace("\\", "/")
    if re.search(r"qmlcache/.*\.(obj|o)$", norm):
        return "compile (QML)"
    if re.search(r"\.(obj|o)$", norm):
        return "compile (C++)"
    if re.search(r"qmlcache/.*\.cpp$", norm):
        return "qmlcachegen"
    if re.search(r"_autogen/|mocs_compilation|moc_", norm):
        return "moc"
    if re.search(r"qrc_|\.rcc/", norm):
        return "rcc"
    if re.search(r"\.(exe|dll|dylib)$|/Contents/MacOS/", norm):
        return "link"
    if norm.endswith(".a"):
        return "archive"
    return "other"


def parse_ninja_log(log_path: Path) -> Tuple[List[Tuple[str, int, float]], List[Tuple[float, str, str]]]:
    """Return (summary_by_kind, slowest_steps) from a Ninja .ninja_log file."""
    if not log_path.is_file():
        return [], []
    # Ninja appends runs to .ninja_log; keep the latest record per output path.
    latest_by_output: Dict[str, Tuple[str, float, str]] = {}
    for line in log_path.read_text(encoding="utf-8", errors="replace").splitlines():
        if not line or line.startswith("#"):
            continue
        fields = line.split("\t")
        if len(fields) < 5:
            continue
        try:
            seconds = (int(fields[1]) - int(fields[0])) / 1000.0
        except ValueError:
            continue
        output = fields[3]
        step_id = f"{fields[0]}/{fields[1]}/{fields[4]}"
        latest_by_output[output] = (step_id, seconds, output)

    seen = set()
    steps: List[Tuple[float, str, str]] = []
    totals: Dict[str, List[float]] = defaultdict(lambda: [0.0, 0.0])  # [count, seconds]
    for step_id, seconds, output in latest_by_output.values():
        if step_id in seen:
            continue
        seen.add(step_id)
        kind = _classify_ninja_output(output)
        steps.append((seconds, kind, output))
        totals[kind][0] += 1
        totals[kind][1] += seconds

    summary = sorted(
        [(kind, int(vals[0]), vals[1]) for kind, vals in totals.items()],
        key=lambda item: item[2],
        reverse=True,
    )
    slowest = sorted(steps, key=lambda item: item[0], reverse=True)
    return summary, slowest


def print_ninja_profile(build_dir: Path, *, top_n: int = 20) -> None:
    log_path = build_dir / ".ninja_log"
    if not log_path.is_file():
        print("No Ninja log.")
        return
    summary, slowest = parse_ninja_log(log_path)
    if not summary:
        print("Ninja log is empty.")
        return
    print(f"\n{'Kind':<16} {'Steps':>6} {'CPU Seconds':>12}")
    print(f"{'-' * 16} {'-' * 6} {'-' * 12}")
    for kind, count, seconds in summary:
        print(f"{kind:<16} {count:>6} {seconds:>12.1f}")
    print(f"\nTop {min(top_n, len(slowest))} slowest build steps:")
    print(f"{'Seconds':>8}  {'Kind':<15} Output")
    for seconds, kind, output in slowest[:top_n]:
        print(f"{seconds:>8.1f}  {kind:<15} {output}")
