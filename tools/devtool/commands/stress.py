"""Build and launch the standalone terminal stress TUI (`python dev.py stress`)."""

from __future__ import annotations

import os
import subprocess
from typing import Sequence

from devtool.cmake_ops import configure_build_tree, run_cmake_build
from devtool.commands.build import build_product
from devtool.context import DevContext, DevError, run_cmd, timed_step
from devtool.platform.base import PlatformStrategy


def run_stress_command(
    ctx: DevContext,
    platform: PlatformStrategy,
    *,
    skip_tests: bool = False,
    jobs: int = 0,
    stress_args: Sequence[str] = (),
) -> int:
    toolchain = platform.resolve_toolchain(ctx, require_deploy=platform.needs_standalone_deploy)
    env = platform.build_env(ctx, toolchain)
    src_dir = ctx.root / "tools" / "terminal_stress_tui"
    build_dir = ctx.build_dir(subdir="terminal-stress-tui")
    effective_jobs = ctx.default_jobs(jobs)

    configure_build_tree(
        ctx,
        platform,
        toolchain,
        env,
        source_dir=src_dir,
        build_dir=build_dir,
        build_type="Release",
        extra_args=("-DBUILD_TESTING=ON",),
    )
    with timed_step("Build terminal-stress-tui"):
        run_cmake_build(toolchain, build_dir, env, targets=(), jobs=effective_jobs)

    if not skip_tests:
        with timed_step("Test terminal-stress-tui"):
            run_cmd([str(toolchain.ctest), "--test-dir", str(build_dir), "--output-on-failure"], env=env)

    exe = build_dir / platform.exe_name("terminal-stress-tui")
    if not exe.is_file():
        raise DevError(f"terminal-stress-tui binary missing: {exe}")

    platform.deploy_standalone_exe(toolchain, exe, env)

    if os.environ.get("TERM_PROGRAM", "").lower() == "spantui":
        return subprocess.run([str(exe), *stress_args], env=env).returncode

    app_exe = platform.app_executable(ctx.build_dir(), "SpanTui-test")
    if not app_exe.is_file():
        build_product(ctx, platform, jobs=effective_jobs)

    cmd_str = " ".join([f'"{exe}"', *stress_args])
    launch_args = [
        "--data-dir",
        str(ctx.data_dir()),
        "--terminal",
        "--cwd",
        str(ctx.root),
        "--command",
        cmd_str,
    ]
    subprocess.Popen([str(app_exe), *launch_args], cwd=str(app_exe.parent), env=env)
    return 0
