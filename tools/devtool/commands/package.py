"""Unified cross-platform Release packaging command (`python dev.py package`)."""

from __future__ import annotations

import time
from pathlib import Path
from typing import Optional

from devtool.context import DevContext
from devtool.platform.base import PackageResult, PlatformStrategy


def build_package(
    ctx: DevContext,
    platform: PlatformStrategy,
    *,
    portable_only: bool = False,
    clean: bool = False,
    reconfigure: bool = False,
    jobs: int = 0,
    out_dir: Optional[Path] = None,
) -> PackageResult:
    started = time.perf_counter()
    toolchain = platform.resolve_toolchain(ctx, require_deploy=True)
    env = platform.build_env(ctx, toolchain)

    build_dir = ctx.build_dir(subdir="release")
    output_dir = out_dir.resolve() if out_dir else ctx.release_dir(platform.platform_slot)
    effective_jobs = ctx.default_jobs(jobs)

    result = platform.package(
        ctx,
        toolchain,
        env,
        build_dir=build_dir,
        output_dir=output_dir,
        portable_only=portable_only,
        clean=clean,
        force_configure=reconfigure,
        jobs=effective_jobs,
    )
    elapsed = time.perf_counter() - started
    print(f"Package complete in {elapsed:.1f}s: {result.output_dir}")
    for rel in result.artifacts:
        artifact = result.output_dir / rel
        if artifact.is_file():
            print(f"  {artifact} ({artifact.stat().st_size:,} bytes)")
    return result


def run_package_command(
    ctx: DevContext,
    platform: PlatformStrategy,
    *,
    portable_only: bool = False,
    clean: bool = False,
    reconfigure: bool = False,
    jobs: int = 0,
    out_dir: Optional[Path] = None,
) -> int:
    build_package(
        ctx,
        platform,
        portable_only=portable_only,
        clean=clean,
        reconfigure=reconfigure,
        jobs=jobs,
        out_dir=out_dir,
    )
    return 0
