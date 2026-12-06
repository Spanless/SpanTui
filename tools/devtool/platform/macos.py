"""macOS (Apple Silicon) platform strategy."""

from __future__ import annotations

import json
import os
import plistlib
import re
import shutil
import subprocess
import time
from pathlib import Path
from typing import Dict, List, Mapping, Optional, Sequence, Tuple

from devtool.cmake_ops import configure_build_tree, run_cmake_build
from devtool.context import (
    DevContext,
    DevError,
    remove_tree,
    run_cmd,
    timed_step,
)
from devtool.platform.base import (
    PackageResult,
    PlatformStrategy,
    ToolchainInfo,
    configure_repo_sccache,
    write_release_manifest,
)
from devtool.platform.macos_bundle import (
    deploy_macos_bundle,
    otool_minos,
    prune_unused_frameworks,
    verify_macos_bundle_deps,
)

_GHOSTTY_COMMIT_RE = re.compile(r"\b([0-9a-f]{40})\b")


def read_ghostty_commit(root: Path) -> str:
    doc = root / "docs" / "legal" / "libghostty-vt.md"
    if not doc.is_file():
        raise DevError(f"Missing libghostty-vt provenance doc: {doc}")
    match = _GHOSTTY_COMMIT_RE.search(doc.read_text(encoding="utf-8"))
    if not match:
        raise DevError(f"No 40-char commit SHA recorded in {doc}")
    return match.group(1)


def _find_macos_qt(ctx: DevContext) -> Optional[Path]:
    if ctx.config.qt_root:
        p = Path(ctx.config.qt_root)
        return p.resolve() if (p / "bin" / "qmake").is_file() else None
    if ctx.config.qt_sdk_root:
        sdk = Path(ctx.config.qt_sdk_root)
        if sdk.is_dir():
            vers = sorted(
                [d for d in sdk.iterdir() if d.is_dir() and re.match(r"^\d+(\.\d+){1,2}$", d.name)],
                key=lambda d: tuple(int(x) for x in d.name.split(".")),
                reverse=True,
            )
            for ver in vers:
                for sub in ("macos", "clang_64"):
                    kit = ver / sub
                    if (kit / "bin" / "qmake").is_file():
                        return kit.resolve()
    for candidate in (Path("/opt/homebrew/opt/qt"), Path("/usr/local/opt/qt")):
        if (candidate / "bin" / "qmake").is_file():
            return candidate.resolve()
    qmake = shutil.which("qmake") or shutil.which("qmake6")
    if qmake:
        return Path(qmake).resolve().parent.parent
    return None


def build_macos_ghostty_vt(ctx: DevContext, *, out_dir: Optional[Path] = None) -> Path:
    """Build or reuse cached aarch64-macos libghostty-vt.a matching docs/legal/libghostty-vt.md."""
    commit = read_ghostty_commit(ctx.root)
    zig_ver = ctx.pinned["zig"]
    dest = out_dir or (ctx.root / "target" / "vendor" / f"libghostty-vt-{commit[:12]}-zig{zig_ver}")
    lib_path = dest / "lib" / "libghostty-vt.a"
    if lib_path.is_file():
        return lib_path

    zig_exe = ctx.config.zig or shutil.which("zig")
    if not zig_exe:
        raise DevError(
            "libghostty-vt.a for macOS was not found and `zig` is not on PATH. "
            "Set SPANTUI_LIBGHOSTTY_VT_LIBRARY in .env, or install zig "
            f"({zig_ver}) so `python3 dev.py` can build and cache it automatically."
        )

    src_dir = ctx.dev_dir("tmp", "ghostty-src")
    remove_tree(src_dir)
    src_dir.mkdir(parents=True, exist_ok=True)
    with timed_step(f"Build macOS libghostty-vt ({commit[:12]})"):
        run_cmd(["git", "init", "--quiet", str(src_dir)])
        run_cmd(
            ["git", "-C", str(src_dir), "fetch", "--quiet", "--depth", "1", "https://github.com/ghostty-org/ghostty", commit]
        )
        run_cmd(["git", "-C", str(src_dir), "-c", "advice.detachedHead=false", "checkout", "--quiet", "FETCH_HEAD"])
        dest.mkdir(parents=True, exist_ok=True)
        run_cmd(
            [
                str(zig_exe),
                "build",
                "-Demit-lib-vt",
                "-Demit-xcframework=false",
                "-Dtarget=aarch64-macos",
                "-Doptimize=ReleaseFast",
                "--prefix",
                str(dest),
            ],
            cwd=src_dir,
        )
    remove_tree(src_dir)
    if not lib_path.is_file():
        raise DevError(f"zig build finished but {lib_path} was not produced.")
    return lib_path


class MacOSStrategy(PlatformStrategy):
    @property
    def name(self) -> str:
        return "macos"

    @property
    def platform_slot(self) -> str:
        return "macos-arm64"

    def resolve_toolchain(self, ctx: DevContext, *, require_deploy: bool = False) -> ToolchainInfo:
        qt_root = _find_macos_qt(ctx)
        cmake = Path(ctx.config.cmake) if ctx.config.cmake else (Path(p) if (p := shutil.which("cmake")) else None)
        ninja_dir = (
            Path(ctx.config.ninja_dir)
            if ctx.config.ninja_dir
            else (Path(p).parent if (p := shutil.which("ninja")) else None)
        )
        cc = Path(p) if (p := shutil.which("clang")) else None
        cxx = Path(p) if (p := shutil.which("clang++")) else None

        missing: List[str] = []
        if not qt_root:
            missing.append("Qt 6 kit (set SPANTUI_QT_ROOT, or install via Homebrew/Qt installer)")
        if not cmake:
            missing.append("CMake (cmake on PATH or SPANTUI_CMAKE)")
        if not ninja_dir:
            missing.append("Ninja (ninja on PATH or SPANTUI_NINJA_DIR)")
        if not cc or not cxx:
            missing.append("AppleClang (install Xcode Command Line Tools)")
        if missing:
            raise DevError("Toolchain not found: " + "; ".join(missing) + ". See docs/dev.md.")

        assert qt_root and cmake and ninja_dir and cc and cxx
        ctest = cmake.parent / "ctest"
        if not ctest.is_file() and (found := shutil.which("ctest")):
            ctest = Path(found)
        qt6_dir = qt_root / "lib" / "cmake" / "Qt6"

        ghostty_lib = (
            Path(ctx.config.libghostty_vt_library).resolve()
            if ctx.config.libghostty_vt_library
            else build_macos_ghostty_vt(ctx)
        )
        if not ghostty_lib.is_file():
            raise DevError(f"SPANTUI_LIBGHOSTTY_VT_LIBRARY does not exist: {ghostty_lib}")

        linker = "" if ctx.config.linker in ("auto", "default", "") else ctx.config.linker
        return ToolchainInfo(
            qt_root=qt_root,
            qt6_dir=qt6_dir,
            cmake=cmake.resolve(),
            ctest=ctest.resolve(),
            ninja=(ninja_dir / "ninja").resolve(),
            ninja_dir=ninja_dir.resolve(),
            c_compiler=cc.resolve(),
            cxx_compiler=cxx.resolve(),
            compiler_bin_dir=cxx.resolve().parent,
            linker=linker,
            extra={"ghostty_lib": str(ghostty_lib)},
        )

    def build_env(self, ctx: DevContext, toolchain: ToolchainInfo) -> Dict[str, str]:
        env = dict(os.environ)
        env["PATH"] = f"{toolchain.qt_root / 'bin'}:{toolchain.ninja_dir}:{env.get('PATH', '')}"
        if not env.get("QT_RCC_SOURCE_DATE_OVERRIDE"):
            env["QT_RCC_SOURCE_DATE_OVERRIDE"] = ctx.config.rcc_source_date
        configure_repo_sccache(ctx, env)
        return env

    def cmake_configure_args(
        self,
        ctx: DevContext,
        toolchain: ToolchainInfo,
        build_type: str,
        *,
        for_package: bool = False,
        for_ci: bool = False,
        extra_args: Sequence[str] = (),
    ) -> List[str]:
        debug_info = ctx.config.effective_debug_info(build_type, for_ci=for_ci or for_package)
        qml_cachegen = ctx.config.effective_qml_cachegen(build_type, require_aot=for_package or for_ci)
        args = [
            f"-DCMAKE_BUILD_TYPE={build_type}",
            f"-DCMAKE_MAKE_PROGRAM={toolchain.ninja}",
            f"-DCMAKE_PREFIX_PATH={toolchain.qt_root}",
            f"-DSPANTUI_LIBGHOSTTY_VT_LIBRARY={toolchain.extra['ghostty_lib']}",
            f"-DSPANTUI_DEBUG_INFO={debug_info}",
            f"-DSPANTUI_QML_CACHEGEN={'ON' if qml_cachegen else 'OFF'}",
        ]
        if toolchain.linker:
            args.append(f"-DSPANTUI_LINKER={toolchain.linker}")
        if ctx.config.sccache_mode == "off":
            args.append("-DSPANTUI_DISABLE_SCCACHE=ON")
        args.extend(extra_args)
        return args

    def app_executable(self, build_dir: Path, output_name: str = "SpanTui-test") -> Path:
        return build_dir / f"{output_name}.app" / "Contents" / "MacOS" / output_name

    def run_smoke(
        self,
        ctx: DevContext,
        executable: Path,
        env: Mapping[str, str],
        *,
        app_args: Sequence[str],
        seconds: int,
        headless: bool,
    ) -> Tuple[bool, Optional[int], str]:
        run_env = dict(env)
        if headless:
            run_env["QT_QPA_PLATFORM"] = "offscreen"
        log_file = ctx.dev_dir("tmp", "smoke") / "macos-smoke.log"
        with log_file.open("w", encoding="utf-8") as handle:
            proc = subprocess.Popen(
                [str(executable), *app_args],
                cwd=str(executable.parent),
                env=run_env,
                stdout=handle,
                stderr=subprocess.STDOUT,
            )
            deadline = time.monotonic() + max(1, seconds)
            while proc.poll() is None and time.monotonic() < deadline:
                time.sleep(0.2)
            alive = proc.poll() is None
            if alive:
                proc.terminate()
                try:
                    proc.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait(timeout=3)
        output = log_file.read_text(encoding="utf-8", errors="replace")
        if not alive:
            tail = "\n".join(output.splitlines()[-40:])
            return False, proc.returncode, tail
        if re.search(r"is not installed|Cannot load library|could not be loaded", output):
            return False, 1, "Packaged app is missing a module or library:\n" + output
        return True, None, f"pid was {proc.pid}"

    def launch_app(
        self,
        ctx: DevContext,
        executable: Path,
        env: Mapping[str, str],
        *,
        app_args: Sequence[str],
        headless: bool,
    ) -> int:
        run_env = dict(env)
        if headless:
            run_env["QT_QPA_PLATFORM"] = "offscreen"
            proc = subprocess.Popen(
                [str(executable), *app_args],
                cwd=str(executable.parent),
                env=run_env,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
            print(f"Launched headless pid {proc.pid}")
            return 0
        return subprocess.run([str(executable), *app_args], cwd=str(executable.parent), env=run_env).returncode

    def package(
        self,
        ctx: DevContext,
        toolchain: ToolchainInfo,
        env: Dict[str, str],
        *,
        build_dir: Path,
        output_dir: Path,
        portable_only: bool = False,
        clean: bool = False,
        force_configure: bool = False,
        jobs: int = 0,
    ) -> PackageResult:
        version = ctx.version
        qmake = self.qmake_path(toolchain)
        qt_libs = Path(run_cmd([str(qmake), "-query", "QT_INSTALL_LIBS"], capture=True).stdout.strip())
        qt_plugins = Path(run_cmd([str(qmake), "-query", "QT_INSTALL_PLUGINS"], capture=True).stdout.strip())
        qt_libexecs = Path(run_cmd([str(qmake), "-query", "QT_INSTALL_LIBEXECS"], capture=True).stdout.strip())
        qt_qml = Path(run_cmd([str(qmake), "-query", "QT_INSTALL_QML"], capture=True).stdout.strip())

        min_macos = otool_minos(qt_libs / "QtCore.framework" / "QtCore")
        if not min_macos:
            raise DevError("Cannot read minimum macOS deployment target from QtCore.")

        if clean and build_dir.exists():
            remove_tree(build_dir)

        configure_build_tree(
            ctx,
            self,
            toolchain,
            env,
            build_dir=build_dir,
            build_type="Release",
            for_package=True,
            extra_args=(
                f"-DCMAKE_OSX_DEPLOYMENT_TARGET={min_macos}",
                "-DCMAKE_EXE_LINKER_FLAGS=-Wl,-dead_strip",
                "-DSPANTUI_OUTPUT_NAME=SpanTui",
            ),
            force=force_configure,
        )
        with timed_step("Release build"):
            run_cmake_build(toolchain, build_dir, env, targets=("SpanTui",), jobs=jobs)

        work = ctx.dev_dir("tmp", "package-macos")
        staging = Path(f"{output_dir}.staging")
        remove_tree(work)
        remove_tree(staging)
        work.mkdir(parents=True, exist_ok=True)
        staging.mkdir(parents=True, exist_ok=True)

        app = staging / "SpanTui.app"
        zip_name = f"SpanTui-{version}-macos-arm64.zip"
        zip_path = staging / zip_name
        signer = self.signing_strategy(ctx)
        signer.validate_prerequisites(ctx)

        try:
            with timed_step("Assemble app bundle & icon"):
                run_cmd(["ditto", str(build_dir / "SpanTui.app"), str(app)])
                (app / "Contents" / "Resources" / "qt.conf").unlink(missing_ok=True)

                run_cmd(
                    ["qlmanage", "-t", "-s", "1024", "-o", str(work), str(ctx.root / "assets" / "brand" / "spantui.svg")],
                    check=False,
                    capture=True,
                )
                png = work / "spantui.svg.png"
                if not png.is_file():
                    raise DevError("Quick Look could not render assets/brand/spantui.svg.")
                iconset = work / "SpanTui.iconset"
                iconset.mkdir(parents=True, exist_ok=True)
                for size in (16, 32, 128, 256, 512):
                    run_cmd(["sips", "-z", str(size), str(size), str(png), "--out", str(iconset / f"icon_{size}x{size}.png")], capture=True)
                    run_cmd(
                        ["sips", "-z", str(size * 2), str(size * 2), str(png), "--out", str(iconset / f"icon_{size}x{size}@2x.png")],
                        capture=True,
                    )
                run_cmd(["iconutil", "-c", "icns", str(iconset), "-o", str(app / "Contents" / "Resources" / "SpanTui.icns")])

                plist_path = app / "Contents" / "Info.plist"
                os.chmod(plist_path, 0o644)
                with plist_path.open("rb") as handle:
                    plist = plistlib.load(handle)
                plist["CFBundleIconFile"] = "SpanTui"
                plist["LSMinimumSystemVersion"] = min_macos
                with plist_path.open("wb") as handle:
                    plistlib.dump(plist, handle)

                actual_minos = otool_minos(app / "Contents" / "MacOS" / "SpanTui")
                if actual_minos != min_macos:
                    raise DevError(f"SpanTui was built for macOS {actual_minos}, expected {min_macos}.")

                stamp_data = json.loads((app / "Contents" / "MacOS" / "spantui-build.json").read_text(encoding="utf-8"))
                if stamp_data.get("version") != version:
                    raise DevError(f"spantui-build.json says version {stamp_data.get('version')}, expected {version}.")

            with timed_step("Precision Qt bundle deployment"):
                deploy_macos_bundle(
                    app=app,
                    qml_source_dir=ctx.root / "qml",
                    qt_libs=qt_libs,
                    qt_plugins=qt_plugins,
                    qt_libexecs=qt_libexecs,
                    qt_qml=qt_qml,
                    include_offscreen=True,
                )

            with timed_step(f"Sign bundle ({signer.name})"):
                signer.sign(app, ctx)

            with timed_step("Packaged app smoke"):
                smoke_data = work / "smoke"
                smoke_data.mkdir(parents=True, exist_ok=True)
                alive, code, detail = self.run_smoke(
                    ctx,
                    app / "Contents" / "MacOS" / "SpanTui",
                    env,
                    app_args=("--data-dir", str(smoke_data), "--isolated-workspace"),
                    seconds=ctx.config.smoke_seconds,
                    headless=True,
                )
                if not alive:
                    raise DevError(f"Packaged macOS app failed smoke (code {code}):\n{detail}")

            with timed_step("Drop smoke-only offscreen plugin & re-sign"):
                (app / "Contents" / "PlugIns" / "platforms" / "libqoffscreen.dylib").unlink(missing_ok=True)
                prune_unused_frameworks(app / "Contents")
                verify_macos_bundle_deps(app / "Contents")
                signer.sign(app, ctx)

            with timed_step("Archive zip"):
                run_cmd(["ditto", "-c", "-k", "--sequesterRsrc", "--keepParent", str(app), str(zip_path)])

            write_release_manifest(
                staging,
                version=version,
                platform_slot=self.platform_slot,
                built_at_utc=stamp_data["builtAtUtc"],
                artifacts=(zip_name,),
                extra={"minMacOS": min_macos},
            )

            remove_tree(output_dir)
            output_dir.parent.mkdir(parents=True, exist_ok=True)
            shutil.move(str(staging), str(output_dir))
        finally:
            remove_tree(staging)
            remove_tree(work)

        print(f"macOS {min_macos} or later")
        print(f"PACKAGE_OK {output_dir / zip_name}")
        return PackageResult(
            output_dir=output_dir,
            artifacts=(zip_name,),
            publishable_assets=(output_dir / zip_name, output_dir / "release-manifest.json"),
            manifest_path=output_dir / "release-manifest.json",
            primary_archive=output_dir / zip_name,
        )

    def extra_doctor_rows(
        self, ctx: DevContext, toolchain: Optional[ToolchainInfo]
    ) -> List[Tuple[str, str, str]]:
        rows: List[Tuple[str, str, str]] = []
        if toolchain:
            rows.append(("libghostty-vt", toolchain.extra.get("ghostty_lib", ""), ""))
        zig = ctx.config.zig or shutil.which("zig") or ""
        rows.append(
            (
                "zig",
                zig or "not found",
                f"Optional: auto-builds macOS libghostty-vt (CI pins {ctx.pinned['zig']}).",
            )
        )
        return rows
