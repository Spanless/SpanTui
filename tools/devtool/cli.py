"""Unified CLI parser, checkout locking, and command dispatcher for dev.py."""

from __future__ import annotations

import argparse
import sys
import time
import traceback
from pathlib import Path
from typing import List, Sequence

from devtool.config import ConfigError, VALID_BUILD_CONFIGS
from devtool.context import CheckoutLock, DevContext, DevError
from devtool.platform import detect_platform

_UNLOCKED_COMMANDS = {"doctor", "check"}


def _build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="python dev.py",
        description="SpanTui unified cross-platform developer toolchain (Windows & macOS).",
    )
    parser.add_argument("--traceback", action="store_true", help="Print full Python traceback on error")
    sub = parser.add_subparsers(dest="command")

    sub.add_parser("doctor", help="Inspect toolchain discovery, local tuning defaults, and optional tools")

    p_build = sub.add_parser("build", help="Configure and incrementally build SpanTui")
    p_build.add_argument("--config", default="", choices=("",) + VALID_BUILD_CONFIGS)
    p_build.add_argument("--all", dest="all_targets", action="store_true", help="Build all targets")
    p_build.add_argument("--jobs", type=int, default=0)
    p_build.add_argument("--clean", action="store_true")
    p_build.add_argument("--reconfigure", action="store_true")
    p_build.add_argument("--profile", action="store_true", help="Print Ninja build timing breakdown")

    p_run = sub.add_parser("run", help="Build (unless --no-build) and launch SpanTui")
    p_run.add_argument("--config", default="", choices=("",) + VALID_BUILD_CONFIGS)
    p_run.add_argument("--all", dest="all_targets", action="store_true")
    p_run.add_argument("--jobs", type=int, default=0)
    p_run.add_argument("--clean", action="store_true")
    p_run.add_argument("--reconfigure", action="store_true")
    p_run.add_argument("--no-build", action="store_true", help="Launch existing binary without rebuilding")
    p_run.add_argument("--headless", action="store_true")
    p_run.add_argument("--show-window", action="store_true")
    p_run.add_argument("--smoke", action="store_true")
    p_run.add_argument("--smoke-seconds", type=int, default=0)
    p_run.add_argument("app_args", nargs=argparse.REMAINDER, help="Arguments passed after `--` to SpanTui")

    p_test = sub.add_parser("test", help="Build and run selected CTest targets")
    p_test.add_argument("-R", "--regex", action="append", default=[], help="CTest name regex (repeatable)")
    p_test.add_argument("--label", default="")
    p_test.add_argument("--function", action="append", default=[], help="QtTest function filter (repeatable)")
    p_test.add_argument("--repeat", type=int, default=1)
    p_test.add_argument("--config", default="", choices=("",) + VALID_BUILD_CONFIGS)
    p_test.add_argument("--jobs", type=int, default=0)
    p_test.add_argument("--reconfigure", action="store_true")
    p_test.add_argument("--build-only", action="store_true")
    p_test.add_argument("--list", dest="list_only", action="store_true")
    p_test.add_argument("--coverage", action="store_true")

    p_check = sub.add_parser("check", help="Run unified static checks (repo, qml, translations, format)")
    p_check.add_argument("--changed", action="store_true", help="Check only gates relevant to working-tree changes")
    p_check.add_argument("--staged", action="store_true", help="Check staged changes (pre-commit hook)")
    p_check.add_argument("--base", default="", help="Compare C++ format changes against git revision")
    p_check.add_argument("--fix", action="store_true", help="Auto-format changed C++ lines with clang-format")
    p_check.add_argument("--require-format", action="store_true", help="Fail if clang-format is missing")
    p_check.add_argument("--format", dest="include_format", action="store_true", help="Include C++ format check")
    p_check.add_argument("--version", dest="version_only", action="store_true", help="Run release version gate only")
    p_check.add_argument("--notes-out", default="", help="Write extracted release notes when running --version")
    p_check.add_argument("--only", action="append", default=[], help="Run specific check(s) only")

    p_ci = sub.add_parser("ci", help="Run CI pipeline (checks, AOT build, full or --core affected tests)")
    p_ci.add_argument("--core", action="store_true", help="Run core + affected tests only")
    p_ci.add_argument("--base", default="")
    p_ci.add_argument("--skip-check", action="store_true", help="Skip static checks (already run in CI lint job)")
    p_ci.add_argument("--jobs", type=int, default=0)
    p_ci.add_argument("--profile", action="store_true")

    p_pkg = sub.add_parser("package", help="Build signed/deployed Release packages and manifest")
    p_pkg.add_argument("--quick", dest="portable_only", action="store_true", help="Windows portable archive only")
    p_pkg.add_argument("--clean", action="store_true")
    p_pkg.add_argument("--reconfigure", action="store_true")
    p_pkg.add_argument("--jobs", type=int, default=0)
    p_pkg.add_argument("--out", default="", help="Override output directory")

    p_rel = sub.add_parser("release", help="Verify release gates and publish GitHub Release vX.Y.Z")
    p_rel.add_argument("--dry-run", action="store_true")
    p_rel.add_argument("--publish-only", action="store_true", help="Publish prebuilt --asset files without building")
    p_rel.add_argument("--asset", action="append", default=[], help="Asset file to attach (repeatable)")
    p_rel.add_argument("--jobs", type=int, default=0)

    p_wt = sub.add_parser("worktree", help="Manage parallel git worktrees with isolated build trees & shared sccache")
    p_wt.add_argument("action", nargs="?", default="list", choices=("add", "list", "remove", "prune"))
    p_wt.add_argument("wt_args", nargs="*")

    p_stress = sub.add_parser("stress", help="Build and run standalone terminal stress TUI")
    p_stress.add_argument("--skip-tests", action="store_true")
    p_stress.add_argument("--jobs", type=int, default=0)
    p_stress.add_argument("stress_args", nargs=argparse.REMAINDER)

    p_vendor = sub.add_parser("vendor", help="Maintain vendored binaries, fonts, and signing certificates")
    p_vendor.add_argument("target", choices=("conpty", "ghostty", "ghostty-macos", "cert", "fonts"))
    p_vendor.add_argument("--version", default="")
    p_vendor.add_argument("--commit", default="")
    p_vendor.add_argument("--zig", default="")
    p_vendor.add_argument("--source", default="")
    p_vendor.add_argument("--llvm-bin", default=r"C:\Program Files\LLVM\bin")
    p_vendor.add_argument("--out", default="")
    p_vendor.add_argument("--backup-dir", default="")
    p_vendor.add_argument("--publish", action="store_true")
    p_vendor.add_argument("--replace", action="store_true")

    sub.add_parser("clean", help="Delete .dev/ (dev runtime data and test scratch)")
    sub.add_parser("test-tools", help="Run Python unit tests for the devtool toolchain itself")

    return parser


def _strip_leading_dashdash(items: Sequence[str]) -> List[str]:
    lst = list(items)
    if lst and lst[0] == "--":
        return lst[1:]
    return lst


def _dispatch(ctx: DevContext, args: argparse.Namespace) -> int:
    cmd = args.command

    if cmd == "check":
        from devtool.commands.check import run_check_command

        return run_check_command(
            ctx,
            changed=args.changed,
            staged=args.staged,
            base=args.base,
            fix=args.fix,
            require_format=args.require_format,
            version_only=args.version_only,
            notes_out=Path(args.notes_out) if args.notes_out else None,
            only=args.only,
            include_format=args.include_format,
        )

    if cmd == "test-tools":
        import unittest

        suite = unittest.defaultTestLoader.discover(
            start_dir=str(ctx.root / "tools" / "devtool" / "tests"),
            pattern="test_*.py",
        )
        runner = unittest.TextTestRunner(verbosity=2)
        result = runner.run(suite)
        return 0 if result.wasSuccessful() else 1

    if cmd == "release" and args.publish_only:
        from devtool.commands.release import run_release_command

        return run_release_command(
            ctx,
            None,
            dry_run=args.dry_run,
            publish_only=True,
            assets=args.asset,
            jobs=args.jobs,
        )

    if cmd == "vendor":
        from devtool.commands.vendor import run_vendor_command

        return run_vendor_command(
            ctx,
            target=args.target,
            version=args.version,
            commit=args.commit,
            zig=args.zig,
            source=args.source,
            llvm_bin=args.llvm_bin,
            out_dir=Path(args.out) if args.out else None,
            backup_dir=args.backup_dir,
            publish=args.publish,
            replace=args.replace,
        )

    platform = detect_platform() if sys.platform in ("win32", "darwin") else None

    if cmd == "clean":
        from devtool.commands.clean import run_clean_command

        return run_clean_command(ctx, platform)

    if cmd == "worktree":
        from devtool.commands.worktree import run_worktree_command

        return run_worktree_command(ctx, platform, action=args.action, args=args.wt_args)

    if platform is None:
        raise DevError(f"Command `{cmd}` requires Windows or macOS (current host: {sys.platform}).")

    if cmd == "doctor":
        from devtool.commands.doctor import run_doctor_command

        return run_doctor_command(ctx, platform)

    if cmd == "build":
        from devtool.commands.build import run_build_command

        return run_build_command(
            ctx,
            platform,
            configuration=args.config,
            all_targets=args.all_targets,
            clean=args.clean,
            reconfigure=args.reconfigure,
            jobs=args.jobs,
            show_profile=args.profile,
        )

    if cmd == "run":
        from devtool.commands.run import run_run_command

        return run_run_command(
            ctx,
            platform,
            configuration=args.config,
            all_targets=args.all_targets,
            clean=args.clean,
            reconfigure=args.reconfigure,
            jobs=args.jobs,
            no_build=args.no_build,
            smoke=args.smoke,
            smoke_seconds=args.smoke_seconds,
            headless=args.headless,
            show_window=args.show_window,
            app_args=_strip_leading_dashdash(args.app_args),
        )

    if cmd == "test":
        from devtool.commands.test import run_test_command

        return run_test_command(
            ctx,
            platform,
            regex="|".join(args.regex),
            label=args.label,
            functions=args.function,
            repeat=args.repeat,
            configuration=args.config,
            jobs=args.jobs,
            reconfigure=args.reconfigure,
            build_only=args.build_only,
            list_only=args.list_only,
            coverage=args.coverage,
        )

    if cmd == "ci":
        from devtool.commands.ci import run_ci_command

        return run_ci_command(
            ctx,
            platform,
            core=args.core,
            base=args.base,
            skip_check=args.skip_check,
            jobs=args.jobs,
            show_profile=args.profile,
        )

    if cmd == "package":
        from devtool.commands.package import run_package_command

        return run_package_command(
            ctx,
            platform,
            portable_only=args.portable_only,
            clean=args.clean,
            reconfigure=args.reconfigure,
            jobs=args.jobs,
            out_dir=Path(args.out) if args.out else None,
        )

    if cmd == "release":
        from devtool.commands.release import run_release_command

        return run_release_command(
            ctx,
            platform,
            dry_run=args.dry_run,
            publish_only=False,
            assets=args.asset,
            jobs=args.jobs,
        )

    if cmd == "stress":
        from devtool.commands.stress import run_stress_command

        return run_stress_command(
            ctx,
            platform,
            skip_tests=args.skip_tests,
            jobs=args.jobs,
            stress_args=_strip_leading_dashdash(args.stress_args),
        )

    return 2


def main(argv: Sequence[str], repo_root: Path) -> int:
    parser = _build_parser()
    if not argv or argv[0] in ("help", "-h", "--help"):
        parser.print_help()
        return 0
    args = parser.parse_args(argv)
    if not args.command:
        parser.print_help()
        return 2

    started = time.perf_counter()
    exit_code = 1
    try:
        ctx = DevContext(repo_root)
        needs_lock = args.command not in _UNLOCKED_COMMANDS and not (
            args.command == "worktree" and args.action == "list"
        )
        if needs_lock:
            lock = CheckoutLock(ctx.checkout.git_dir)
            lock.acquire(wait_message="[dev] another dev command is running in this checkout; waiting...")
            try:
                exit_code = _dispatch(ctx, args)
            finally:
                lock.release()
        else:
            exit_code = _dispatch(ctx, args)
    except (DevError, ConfigError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        if args.traceback:
            traceback.print_exc()
        exit_code = getattr(exc, "exit_code", 1)
    except KeyboardInterrupt:
        print("\nInterrupted.", file=sys.stderr)
        exit_code = 130
    except Exception as exc:
        print(f"INTERNAL ERROR: {exc}", file=sys.stderr)
        traceback.print_exc()
        exit_code = 1

    elapsed = time.perf_counter() - started
    print(f"[dev] {args.command} finished in {elapsed:.1f}s, exit {exit_code}")
    return exit_code
