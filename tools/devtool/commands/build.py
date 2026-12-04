"""Unified CMake/Ninja incremental build command (`python dev.py build`)."""

from __future__ import annotations

import time
from pathlib import Path
from typing import Dict, Tuple

from devtool.cmake_ops import configure_build_tree, print_ninja_profile, run_cmake_build
from devtool.context import DevContext, DevError, remove_tree, timed_step
from devtool.platform.base import PlatformStrategy, ToolchainInfo


def build_product(
    ctx: DevContext,
    platform: PlatformStrategy,
    *,
    configuration: str = "",
    all_targets: bool = False,
    clean: bool = False,
    reconfigure: bool = False,
    jobs: int = 0,
    for_ci: bool = False,
    show_profile: bool = False,
) -> Tuple[ToolchainInfo, Dict[str, str], Path, Path]:
    build_type = configuration or ctx.config.default_config
    build_dir = ctx.build_dir()
    app = platform.app_executable(build_dir, "SpanTui-test")
    effective_jobs = ctx.default_jobs(jobs)

    toolchain = platform.resolve_toolchain(ctx)
    env = platform.build_env(ctx, toolchain)

    if clean and build_dir.exists():
        print(f"Removing build directory: {build_dir}")
        remove_tree(build_dir)

    configure_build_tree(
        ctx,
        platform,
        toolchain,
        env,
        build_dir=build_dir,
        build_type=build_type,
        for_ci=for_ci,
        force=reconfigure,
    )
    platform.stop_running_image(app)
    platform.before_app_build(ctx, toolchain, build_dir, env, jobs=effective_jobs)

    targets = () if all_targets else ("SpanTui",)
    label = "all targets" if all_targets else f"SpanTui ({app.name})"
    with timed_step(f"Build {label}"):
        run_cmake_build(toolchain, build_dir, env, targets=targets, jobs=effective_jobs)

    if not app.is_file():
        raise DevError(f"SpanTui-test executable was not produced: {app}")

    if show_profile or ctx.config.build_profile:
        print_ninja_profile(build_dir)

    return toolchain, env, build_dir, app


def run_build_command(
    ctx: DevContext,
    platform: PlatformStrategy,
    *,
    configuration: str = "",
    all_targets: bool = False,
    clean: bool = False,
    reconfigure: bool = False,
    jobs: int = 0,
    show_profile: bool = False,
) -> int:
    started = time.perf_counter()
    _, _, _, app = build_product(
        ctx,
        platform,
        configuration=configuration,
        all_targets=all_targets,
        clean=clean,
        reconfigure=reconfigure,
        jobs=jobs,
        show_profile=show_profile,
    )
    print(f"Build complete in {time.perf_counter() - started:.1f}s: {app}")
    return 0
