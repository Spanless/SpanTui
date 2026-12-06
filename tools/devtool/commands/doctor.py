"""Unified environment & configuration diagnostics (`python dev.py doctor`)."""

from __future__ import annotations

import re
import shutil
from pathlib import Path
from typing import Optional

from devtool.checks.format_cpp import find_clang_format
from devtool.context import DevContext, DevError, git
from devtool.platform.base import PlatformStrategy, ToolchainInfo, first_output_line


def _row(label: str, value: str, note: str = "") -> None:
    print(f"  {label:<15} {value}")
    if note:
        print(f"  {'':<15} {note}")


def run_doctor_command(ctx: DevContext, platform: PlatformStrategy) -> int:
    print("Settings")
    candidates = [ctx.root / ".env"]
    if ctx.checkout.is_worktree:
        candidates.append(ctx.main_root / ".env")
    for env_file in candidates:
        state = "read" if env_file.is_file() else "absent (zero-config defaults apply; template: .env.example)"
        _row(".env", f"{env_file}  [{state}]")
    _row("platform", f"{platform.name} ({platform.platform_slot})")
    _row("checkout", f"{ctx.checkout.name}  {ctx.root}")
    _row("build tree", str(ctx.build_dir()))
    _row("data dir", str(ctx.data_dir(create=False)))
    _row("worktrees", str(ctx.worktree_root()), "`python dev.py worktree add <branch>` creates them here")

    cfg = ctx.config
    debug_eff = cfg.effective_debug_info(cfg.default_config)
    qml_eff = "ON" if cfg.effective_qml_cachegen(cfg.default_config) else "OFF (fast local QML)"
    jobs_eff = f"{ctx.default_jobs()} ({'auto' if cfg.jobs == 0 else 'configured'})"
    _row(
        "local tuning",
        f"config={cfg.default_config}, debug_info={debug_eff}, qml_cachegen={qml_eff}, jobs={jobs_eff}",
        "Override any setting in .env (CI/Release always enforce qml_cachegen=ON).",
    )

    print("Toolchain (required)")
    failed = False
    toolchain: Optional[ToolchainInfo] = None
    try:
        toolchain = platform.resolve_toolchain(ctx)
    except DevError as exc:
        print(f"  ERROR: {exc}")
        failed = True

    if toolchain:
        qt_ver = first_output_line(platform.qmake_path(toolchain), ["-query", "QT_VERSION"]) or toolchain.qt_root.parent.name
        qt_note = f"CI/release pins Qt {ctx.pinned['qt']}" if qt_ver != ctx.pinned["qt"] else ""
        _row("Qt", f"{qt_ver}  {toolchain.qt_root}", qt_note)

        cmake_ver = first_output_line(toolchain.cmake, ["--version"]).replace("cmake version ", "")
        _row("CMake", f"{cmake_ver}  {toolchain.cmake}")

        ninja_ver = first_output_line(toolchain.ninja, ["--version"])
        _row("Ninja", f"{ninja_ver}  {toolchain.ninja}")

        linker_val = (
            f"{toolchain.linker}  {toolchain.linker_dir or ''}".strip()
            if toolchain.linker
            else f"toolchain default (SPANTUI_LINKER={cfg.linker})"
        )
        _row("linker", linker_val)

    print("Optional")
    sccache_exe = shutil.which("sccache")
    if cfg.sccache_mode == "off":
        _row("sccache", "disabled (SPANTUI_SCCACHE=off)")
    elif not sccache_exe:
        _row("sccache", "not found", "Builds compile without cache; install sccache for cross-worktree caching.")
    elif cfg.sccache_mode == "external":
        _row("sccache", sccache_exe, "SPANTUI_SCCACHE=external: managed by caller environment.")
    else:
        sc_cfg = ctx.sccache_config()
        sc_ver = first_output_line(Path(sccache_exe), ["--version"]).replace("sccache ", "")
        _row(
            "sccache",
            f"{sc_ver}  {sccache_exe}",
            f"Shared by {len(sc_cfg.checkouts)} checkout(s): port {sc_cfg.port}, cache {sc_cfg.directory}",
        )

    cf = find_clang_format(ctx)
    if cf:
        ver_line = first_output_line(cf, ["--version"])
        m = re.search(r"version (\S+)", ver_line)
        cf_ver = m.group(1) if m else ver_line
        cf_note = f"CI pins {ctx.pinned['clangFormat']}" if cf_ver != ctx.pinned["clangFormat"] else ""
        _row("clang-format", f"{cf_ver}  {cf}", cf_note)
    else:
        _row("clang-format", "not found", "C++ format check warns and skips locally until installed.")

    hooks_proc = git(ctx.root, "config", "--get", "core.hooksPath", check=False)
    hooks = hooks_proc.stdout.strip()
    if hooks == ".githooks":
        _row("git hooks", ".githooks")
    else:
        _row("git hooks", "not enabled", "Run: git config core.hooksPath .githooks")

    for label, value, note in platform.extra_doctor_rows(ctx, toolchain):
        _row(label, value, note)

    if failed:
        print("DOCTOR_FAIL")
        return 1
    print("DOCTOR_OK")
    return 0
