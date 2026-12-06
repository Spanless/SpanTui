"""Unified app launch & smoke command (`python dev.py run`)."""

from __future__ import annotations

import time
from typing import List, Sequence

from devtool.commands.build import build_product
from devtool.context import DevContext, DevError
from devtool.platform.base import PlatformStrategy


def _show_launch_diagnostics(ctx: DevContext) -> None:
    data = ctx.data_dir(create=False)
    for filename, tail_lines in (("last-launch.log", 80), ("crash-latest.log", 120)):
        log_path = data / filename
        if log_path.is_file():
            print(f"---- {log_path} ----")
            lines = log_path.read_text(encoding="utf-8", errors="replace").splitlines()
            for line in lines[-tail_lines:]:
                print(line)


def run_run_command(
    ctx: DevContext,
    platform: PlatformStrategy,
    *,
    configuration: str = "",
    all_targets: bool = False,
    clean: bool = False,
    reconfigure: bool = False,
    jobs: int = 0,
    no_build: bool = False,
    smoke: bool = False,
    smoke_seconds: int = 0,
    headless: bool = False,
    show_window: bool = False,
    app_args: Sequence[str] = (),
) -> int:
    started = time.perf_counter()
    if no_build:
        toolchain = platform.resolve_toolchain(ctx)
        env = platform.build_env(ctx, toolchain)
        build_dir = ctx.build_dir()
        app = platform.app_executable(build_dir, "SpanTui-test")
        if not app.is_file():
            raise DevError(f"SpanTui-test not built yet: {app} (omit --no-build or run `python dev.py build`).")
    else:
        _, env, _, app = build_product(
            ctx,
            platform,
            configuration=configuration,
            all_targets=all_targets,
            clean=clean,
            reconfigure=reconfigure,
            jobs=jobs,
        )

    default_headless = ctx.config.run_mode == "headless"
    use_headless = headless or (smoke and not show_window) or (default_headless and not show_window)

    effective_args: List[str] = list(app_args)
    if use_headless and "--headless" not in effective_args and "--no-window" not in effective_args:
        effective_args.insert(0, "--headless")
    if "--data-dir" not in effective_args:
        effective_args.extend(["--data-dir", str(ctx.data_dir())])
    if (
        smoke
        and "--isolated-workspace" not in effective_args
        and not any(a.startswith("--workspace-shot=") for a in effective_args)
    ):
        effective_args.append("--isolated-workspace")

    if smoke:
        secs = smoke_seconds if smoke_seconds > 0 else ctx.config.smoke_seconds
        mode_note = "headless" if use_headless else "with window"
        print(f"Smoke-launching {app.name} for {secs}s ({mode_note})...")
        alive, code, detail = platform.run_smoke(
            ctx, app, env, app_args=effective_args, seconds=secs, headless=use_headless
        )
        if not alive:
            print(f"SMOKE_FAIL: {app.name} exited early with code {code}")
            if detail:
                print(detail)
            _show_launch_diagnostics(ctx)
            return 1
        print(
            f"SMOKE_OK in {time.perf_counter() - started:.1f}s: {app.name} stayed alive for {secs}s ({detail}, {mode_note})"
        )
        return 0

    exit_code = platform.launch_app(ctx, app, env, app_args=effective_args, headless=use_headless)
    if exit_code != 0:
        print(f"{app.name} exited with code {exit_code}")
        _show_launch_diagnostics(ctx)
    return exit_code
