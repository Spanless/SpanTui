"""Windows platform strategy (MinGW, Qt SDK, Inno Setup, MSIX)."""

from __future__ import annotations

import ctypes
import ctypes.wintypes as wintypes
import json
import os
import re
import shutil
import subprocess
import time
import zipfile
from pathlib import Path
from typing import Dict, List, Mapping, Optional, Sequence, Tuple

from devtool.cmake_ops import configure_build_tree, run_cmake_build
from devtool.context import (
    DevContext,
    DevError,
    remove_tree,
    run_cmd,
    sha256_file,
    timed_step,
)
from devtool.platform.base import (
    PackageResult,
    PlatformStrategy,
    ToolchainInfo,
    configure_repo_sccache,
    first_output_line,
    write_release_manifest,
)
from devtool.platform.signing import find_windows_tool, windows_sdk_bins

_VERSION_DIR_RE = re.compile(r"^\d+(\.\d+){1,2}$")
_DLL_IMPORT_RE = re.compile(r"DLL Name:\s*(\S+)")

_UNUSED_CONTROLS_STYLES = (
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
_KEPT_CONTROLS_DLLS = {
    "Qt6QuickControls2.dll",
    "Qt6QuickControls2Basic.dll",
    "Qt6QuickControls2BasicStyleImpl.dll",
    "Qt6QuickControls2Impl.dll",
}


def _parse_version_tuple(text: str) -> Tuple[int, ...]:
    return tuple(int(part) for part in text.split("."))


def _fixed_drives() -> List[Path]:
    drives: List[Path] = []
    if os.name != "nt":
        return drives
    mask = ctypes.windll.kernel32.GetLogicalDrives()
    for i in range(26):
        if mask & (1 << i):
            letter = f"{chr(65 + i)}:\\"
            if ctypes.windll.kernel32.GetDriveTypeW(letter) == 3:
                drives.append(Path(letter))
    return drives


def _find_qt_kit(sdk_root: Optional[Path]) -> Optional[Path]:
    if not sdk_root or not sdk_root.is_dir():
        return None
    versions = [d for d in sdk_root.iterdir() if d.is_dir() and _VERSION_DIR_RE.match(d.name)]
    versions.sort(key=lambda d: _parse_version_tuple(d.name), reverse=True)
    for ver_dir in versions:
        kit = ver_dir / "mingw_64"
        if (kit / "bin" / "qmake.exe").is_file():
            return kit
    return None


def _resolve_qt_sdk_root(ctx: DevContext) -> Optional[Path]:
    if ctx.config.qt_sdk_root:
        sdk = Path(ctx.config.qt_sdk_root)
        if not sdk.is_dir():
            raise DevError(
                f"SPANTUI_QT_SDK_ROOT={sdk} does not exist; point it at the Qt install root "
                "(the folder holding 6.x.y\\ and Tools\\). See docs/dev.md."
            )
        return sdk.resolve()

    candidates: List[Path] = [drive / "Qt" for drive in _fixed_drives()]
    for tool in ("qmake.exe", "qtpaths.exe", "cmake.exe"):
        found = shutil.which(tool)
        if not found:
            continue
        up3 = Path(found).resolve().parent.parent.parent
        if tool == "cmake.exe":
            if up3.name.lower() == "tools":
                candidates.append(up3.parent)
        else:
            candidates.append(up3.parent)

    for candidate in candidates:
        if _find_qt_kit(candidate):
            return candidate.resolve()
    return None


def _find_linker(ctx: DevContext) -> Tuple[str, Optional[Path]]:
    mode = ctx.config.linker
    if mode in ("default", ""):
        return "", None

    target_linker = "lld" if mode == "auto" else mode
    exe_name = f"ld.{target_linker}.exe"
    candidates: List[Path] = []
    if ctx.config.linker_dir:
        candidates.append(Path(ctx.config.linker_dir))
    else:
        found = shutil.which(exe_name)
        if found:
            candidates.append(Path(found).parent)
        pf = os.environ.get("ProgramFiles")
        if target_linker == "lld" and pf:
            candidates.append(Path(pf) / "LLVM" / "bin")

    for directory in candidates:
        if (directory / exe_name).is_file():
            return target_linker, directory.resolve()

    if mode == "auto":
        return "", None
    raise DevError(
        f"SPANTUI_LINKER={mode}, but {exe_name} was not found: install it (lld comes with LLVM) "
        "or set SPANTUI_LINKER_DIR in .env. See docs/dev.md."
    )


def _running_pids_for_image(executable: Path) -> List[int]:
    if os.name != "nt":
        return []
    target = str(executable.resolve()).lower()
    kernel32 = ctypes.windll.kernel32
    TH32CS_SNAPPROCESS = 0x00000002
    PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
    INVALID_HANDLE_VALUE = wintypes.HANDLE(-1).value

    class PROCESSENTRY32W(ctypes.Structure):
        _fields_ = [
            ("dwSize", wintypes.DWORD),
            ("cntUsage", wintypes.DWORD),
            ("th32ProcessID", wintypes.DWORD),
            ("th32DefaultHeapID", ctypes.POINTER(ctypes.c_ulong)),
            ("th32ModuleID", wintypes.DWORD),
            ("cntThreads", wintypes.DWORD),
            ("th32ParentProcessID", wintypes.DWORD),
            ("pcPriClassBase", wintypes.LONG),
            ("dwFlags", wintypes.DWORD),
            ("szExeFile", wintypes.WCHAR * 260),
        ]

    snap = kernel32.CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)
    if snap == INVALID_HANDLE_VALUE:
        return []
    pids: List[int] = []
    exe_name = executable.name.lower()
    try:
        entry = PROCESSENTRY32W()
        entry.dwSize = ctypes.sizeof(PROCESSENTRY32W)
        if not kernel32.Process32FirstW(snap, ctypes.byref(entry)):
            return []
        buf = ctypes.create_unicode_buffer(1024)
        while True:
            if entry.szExeFile.lower() == exe_name:
                proc_handle = kernel32.OpenProcess(
                    PROCESS_QUERY_LIMITED_INFORMATION, False, entry.th32ProcessID
                )
                if proc_handle:
                    try:
                        size = wintypes.DWORD(len(buf))
                        if kernel32.QueryFullProcessImageNameW(proc_handle, 0, buf, ctypes.byref(size)):
                            if buf.value.lower() == target:
                                pids.append(int(entry.th32ProcessID))
                    finally:
                        kernel32.CloseHandle(proc_handle)
            if not kernel32.Process32NextW(snap, ctypes.byref(entry)):
                break
    finally:
        kernel32.CloseHandle(snap)
    return pids


def _terminate_pid(pid: int) -> None:
    if os.name != "nt":
        return
    kernel32 = ctypes.windll.kernel32
    handle = kernel32.OpenProcess(0x0001, False, pid)
    if handle:
        try:
            kernel32.TerminateProcess(handle, 1)
        finally:
            kernel32.CloseHandle(handle)


def _create_zip_windows(archive_path: Path, parent_dir: Path, folder_name: str) -> None:
    bsdtar = Path(os.environ.get("SystemRoot", r"C:\Windows")) / "System32" / "tar.exe"
    if bsdtar.is_file():
        run_cmd([str(bsdtar), "-a", "-c", "-f", str(archive_path), "-C", str(parent_dir), folder_name])
        return
    src_root = parent_dir / folder_name
    with zipfile.ZipFile(archive_path, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        for file_path in sorted(src_root.rglob("*")):
            if file_path.is_file():
                zf.write(file_path, file_path.relative_to(parent_dir).as_posix())


class WindowsStrategy(PlatformStrategy):
    @property
    def name(self) -> str:
        return "windows"

    @property
    def platform_slot(self) -> str:
        return "windows-x64"

    @property
    def exe_suffix(self) -> str:
        return ".exe"

    @property
    def needs_standalone_deploy(self) -> bool:
        return True

    def venv_bin_dir(self, venv_root: Path) -> Path:
        return venv_root / "Scripts"

    def resolve_toolchain(self, ctx: DevContext, *, require_deploy: bool = False) -> ToolchainInfo:
        sdk = _resolve_qt_sdk_root(ctx)
        qt_root = Path(ctx.config.qt_root) if ctx.config.qt_root else _find_qt_kit(sdk)

        mingw_bin: Optional[Path] = Path(ctx.config.mingw_bin) if ctx.config.mingw_bin else None
        if not mingw_bin and sdk and (sdk / "Tools").is_dir():
            mingw_dirs = sorted(
                [d for d in (sdk / "Tools").iterdir() if d.is_dir() and d.name.lower().startswith("mingw")],
                key=lambda d: d.name,
                reverse=True,
            )
            for candidate in mingw_dirs:
                if (candidate / "bin" / "g++.exe").is_file():
                    mingw_bin = candidate / "bin"
                    break

        cmake: Optional[Path] = Path(ctx.config.cmake) if ctx.config.cmake else None
        if not cmake:
            sdk_cmake = sdk / "Tools" / "CMake_64" / "bin" / "cmake.exe" if sdk else None
            if sdk_cmake and sdk_cmake.is_file():
                cmake = sdk_cmake
            elif found := shutil.which("cmake.exe"):
                cmake = Path(found)

        ninja_dir: Optional[Path] = Path(ctx.config.ninja_dir) if ctx.config.ninja_dir else None
        if not ninja_dir:
            sdk_ninja = sdk / "Tools" / "Ninja" / "ninja.exe" if sdk else None
            if sdk_ninja and sdk_ninja.is_file():
                ninja_dir = sdk_ninja.parent
            elif found := shutil.which("ninja.exe"):
                ninja_dir = Path(found).parent

        missing: List[str] = []
        if not qt_root:
            missing.append("Qt mingw_64 kit (set SPANTUI_QT_SDK_ROOT or SPANTUI_QT_ROOT)")
        if not cmake:
            missing.append("CMake (SPANTUI_CMAKE, or cmake.exe on PATH)")
        if not mingw_bin:
            missing.append("MinGW bin directory (SPANTUI_MINGW_BIN)")
        if not ninja_dir:
            missing.append("Ninja directory (SPANTUI_NINJA_DIR, or ninja.exe on PATH)")
        if missing:
            raise DevError(
                "Toolchain not found: "
                + "; ".join(missing)
                + ". Copy .env.example to .env if needed; `python dev.py doctor` shows discovery details."
            )

        assert qt_root and cmake and mingw_bin and ninja_dir
        qt_root, cmake, mingw_bin, ninja_dir = (
            qt_root.resolve(),
            cmake.resolve(),
            mingw_bin.resolve(),
            ninja_dir.resolve(),
        )
        qt6_dir = qt_root / "lib" / "cmake" / "Qt6"
        ctest = cmake.parent / "ctest.exe"
        ninja = ninja_dir / "ninja.exe"
        c_compiler = mingw_bin / "gcc.exe"
        cxx_compiler = mingw_bin / "g++.exe"
        windeployqt = qt_root / "bin" / "windeployqt.exe"

        for required, label in (
            (qt_root / "bin" / "qmake.exe", "Qt SDK (qmake.exe)"),
            (qt6_dir / "Qt6Config.cmake", "Qt6 CMake package"),
            (cmake, "CMake"),
            (ctest, "CTest"),
            (ninja, "Ninja"),
            (c_compiler, "MinGW gcc"),
            (cxx_compiler, "MinGW g++"),
        ):
            if not required.is_file():
                raise DevError(f"{label} was not found: {required}")
        if require_deploy and not windeployqt.is_file():
            raise DevError(f"windeployqt was not found: {windeployqt}")

        linker, linker_dir = _find_linker(ctx)
        return ToolchainInfo(
            qt_root=qt_root,
            qt6_dir=qt6_dir,
            cmake=cmake,
            ctest=ctest,
            ninja=ninja,
            ninja_dir=ninja_dir,
            c_compiler=c_compiler,
            cxx_compiler=cxx_compiler,
            compiler_bin_dir=mingw_bin,
            linker=linker,
            linker_dir=linker_dir,
            deploy_tool=windeployqt,
        )

    def build_env(self, ctx: DevContext, toolchain: ToolchainInfo) -> Dict[str, str]:
        env = dict(os.environ)
        prepend: List[str] = []
        if toolchain.linker_dir:
            prepend.append(str(toolchain.linker_dir))
        prepend.extend([str(toolchain.qt_root / "bin"), str(toolchain.compiler_bin_dir), str(toolchain.ninja_dir)])
        env["PATH"] = os.pathsep.join(prepend) + os.pathsep + env.get("PATH", "")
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
            f"-DCMAKE_C_COMPILER={toolchain.c_compiler}",
            f"-DCMAKE_CXX_COMPILER={toolchain.cxx_compiler}",
            f"-DQt6_DIR={toolchain.qt6_dir}",
            f"-DSPANTUI_LINKER={toolchain.linker}",
            f"-DSPANTUI_DEBUG_INFO={debug_info}",
            f"-DSPANTUI_QML_CACHEGEN={'ON' if qml_cachegen else 'OFF'}",
        ]
        if ctx.config.sccache_mode == "off":
            args.append("-DSPANTUI_DISABLE_SCCACHE=ON")
        args.extend(extra_args)
        return args

    def app_executable(self, build_dir: Path, output_name: str = "SpanTui-test") -> Path:
        return build_dir / f"{output_name}.exe"

    def stop_running_image(self, executable: Path) -> None:
        pids = _running_pids_for_image(executable)
        if not pids:
            return
        print(f"Stopping {len(pids)} running process(es) at {executable}...")
        for pid in pids:
            _terminate_pid(pid)
        deadline = time.monotonic() + 1.0
        while time.monotonic() < deadline:
            if not _running_pids_for_image(executable):
                break
            time.sleep(0.05)

    def before_app_build(
        self,
        ctx: DevContext,
        toolchain: ToolchainInfo,
        build_dir: Path,
        env: Mapping[str, str],
        *,
        jobs: int = 0,
    ) -> None:
        svg = ctx.root / "assets" / "brand" / "spantui.svg"
        ico = ctx.root / "assets" / "brand" / "spantui.ico"
        stamp = build_dir / ".spantui-icon.sha256"
        if ctx.config.icon_hash_skip and svg.is_file() and ico.is_file() and stamp.is_file():
            if stamp.read_text(encoding="utf-8").strip() == sha256_file(svg):
                return
        with timed_step("Refresh product icon from SVG"):
            run_cmake_build(toolchain, build_dir, env, targets=("spantui_brand_icon_refresh",), jobs=jobs)
        if svg.is_file():
            stamp.write_text(sha256_file(svg), encoding="utf-8")

    def deploy_standalone_exe(self, toolchain: ToolchainInfo, exe: Path, env: Mapping[str, str]) -> None:
        if toolchain.deploy_tool:
            run_cmd(
                [
                    str(toolchain.deploy_tool),
                    "--no-translations",
                    "--no-system-d3d-compiler",
                    "--no-opengl-sw",
                    "--compiler-runtime",
                    "--verbose",
                    "0",
                    str(exe),
                ],
                env=env,
            )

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
        creation_flags = getattr(subprocess, "CREATE_NO_WINDOW", 0) if headless else 0
        proc = subprocess.Popen(
            [str(executable), *app_args],
            cwd=str(executable.parent),
            env=dict(env),
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            creationflags=creation_flags,
        )
        deadline = time.monotonic() + max(1, seconds)
        while proc.poll() is None and time.monotonic() < deadline:
            time.sleep(0.2)
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait(timeout=3)
            return True, None, f"pid was {proc.pid}"
        return False, proc.returncode, ""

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
        run_env["QT_ASSUME_STDERR_HAS_CONSOLE"] = "1"
        run_env["QT_FORCE_STDERR_LOGGING"] = "1"
        if headless:
            proc = subprocess.Popen(
                [str(executable), *app_args],
                cwd=str(executable.parent),
                env=run_env,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
            )
            print(f"Launched headless pid {proc.pid} (logs in {ctx.data_dir() / 'last-launch.log'})")
            return 0
        print(f"Starting {executable.name} (attached -- Ctrl+C stops)...")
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
        staging = Path(f"{output_dir}.staging")
        portable = staging / "SpanTui-portable"
        installer_script = ctx.root / "installer" / "SpanTui.iss"
        shell_source = ctx.root / "installer" / "shell-extension"
        pre_image = build_dir / "SpanTui-pre.exe"

        iscc: Optional[Path] = None
        makeappx: Optional[Path] = None
        signer = self.signing_strategy(ctx)
        if not portable_only:
            pf86 = Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"))
            pf = Path(os.environ.get("ProgramFiles", r"C:\Program Files"))
            iscc = find_windows_tool(
                "ISCC.exe",
                [
                    Path(ctx.config.iscc) if ctx.config.iscc else None,
                    pf86 / "Inno Setup 6" / "ISCC.exe",
                    pf / "Inno Setup 6" / "ISCC.exe",
                ],
            )
            makeappx = find_windows_tool("makeappx.exe", [b / "makeappx.exe" for b in windows_sdk_bins()])
            signer.validate_prerequisites(ctx)

        if clean and build_dir.exists():
            print(f"Removing release build directory: {build_dir}")
            remove_tree(build_dir)

        self.stop_running_image(pre_image)
        configure_build_tree(
            ctx,
            self,
            toolchain,
            env,
            build_dir=build_dir,
            build_type="Release",
            for_package=True,
            extra_args=("-DSPANTUI_OUTPUT_NAME=SpanTui-pre", "-DSPANTUI_INSTALLED_IMAGE=ON"),
            force=force_configure,
        )
        self.before_app_build(ctx, toolchain, build_dir, env, jobs=jobs)
        with timed_step("Release build"):
            run_cmake_build(toolchain, build_dir, env, targets=("SpanTui", "SpanTui-shell-extension"), jobs=jobs)
        with timed_step("Release image smoke"):
            smoke_args = ["--headless", "--isolated-workspace", "--data-dir", str(ctx.data_dir())]
            alive, code, _ = self.run_smoke(
                ctx, pre_image, env, app_args=smoke_args, seconds=ctx.config.smoke_seconds, headless=True
            )
            if not alive:
                raise DevError(f"Release image exited early with code {code}: {pre_image}")

        remove_tree(staging)
        try:
            with timed_step("Portable tree"):
                licenses = portable / "licenses"
                (licenses / "Qt").mkdir(parents=True, exist_ok=True)
                (portable / "shell").mkdir(parents=True, exist_ok=True)

                shutil.copy2(pre_image, portable / "SpanTui.exe")
                shutil.copy2(build_dir / "SpanTui-shell-extension.dll", portable / "SpanTui-shell-extension.dll")
                run_cmd(
                    [
                        str(toolchain.compiler_bin_dir / "strip.exe"),
                        "--strip-all",
                        str(portable / "SpanTui.exe"),
                        str(portable / "SpanTui-shell-extension.dll"),
                    ],
                    env=env,
                )

                for item in (ctx.root / "src" / "terminal" / "vendor" / "conpty" / "x64").iterdir():
                    if item.is_file():
                        shutil.copy2(item, portable / item.name)
                for ps1 in shell_source.glob("*.ps1"):
                    shutil.copy2(ps1, portable / "shell" / ps1.name)

                (portable / "portable.txt").write_text(
                    "SpanTui keeps all of its data in the data folder next to SpanTui.exe\n"
                    "while this file exists. Delete this file to use %LOCALAPPDATA%\\SpanTui instead.\n",
                    encoding="ascii",
                )

                shutil.copy2(ctx.root / "docs" / "legal" / "third-party-notices.md", portable / "THIRD_PARTY_NOTICES.md")
                for src_file in (ctx.root / "docs" / "legal" / "licenses").iterdir():
                    if src_file.is_file():
                        shutil.copy2(src_file, licenses / src_file.name)
                for font_lic in (ctx.root / "assets" / "fonts").glob("SpanFonts-LICENSE-*.txt"):
                    shutil.copy2(font_lic, licenses / font_lic.name)
                shutil.copy2(ctx.root / "LICENSE", licenses / "SpanTui-LICENSE.txt")
                shutil.copy2(
                    ctx.root / "src" / "terminal" / "vendor" / "libghostty-vt" / "LICENSE",
                    licenses / "libghostty-vt-LICENSE.txt",
                )
                shutil.copy2(
                    ctx.root / "src" / "terminal" / "vendor" / "conpty" / "LICENSE",
                    licenses / "ConPTY-LICENSE.txt",
                )

                sbom_dir = toolchain.qt_root / "sbom"
                for module in ("qtbase", "qtdeclarative", "qtsvg", "qtimageformats"):
                    matches = [p for p in sbom_dir.glob(f"{module}-*.spdx") if not p.name.endswith(".source.spdx")]
                    if len(matches) != 1:
                        raise DevError(f"Expected one Qt SBOM for {module}; found {len(matches)}.")
                    shutil.copy2(matches[0], licenses / "Qt" / matches[0].name)

                assert toolchain.deploy_tool is not None
                run_cmd(
                    [
                        str(toolchain.deploy_tool),
                        "--release",
                        "--no-opengl-sw",
                        "--no-translations",
                        "--no-system-d3d-compiler",
                        "--skip-plugin-types",
                        "qmltooling,platforminputcontexts,generic,styles",
                        "--exclude-plugins",
                        "qsqlibase,qsqlmimer,qsqloci,qsqlodbc,qsqlpsql",
                        "--compiler-runtime",
                        "--qmldir",
                        str(ctx.root / "qml"),
                        str(portable / "SpanTui.exe"),
                    ],
                    env=env,
                )

                gpl_files = list(portable.rglob("*VirtualKeyboard*"))
                if gpl_files:
                    raise DevError(
                        "GPL-only Qt Virtual Keyboard files reached the package: "
                        + ", ".join(str(p) for p in gpl_files)
                    )

                qml_dir = portable / "qml"
                for style in _UNUSED_CONTROLS_STYLES:
                    remove_tree(qml_dir / "QtQuick" / "Controls" / style)
                remove_tree(qml_dir / "QtQuick" / "NativeStyle")
                for dll in portable.glob("Qt6QuickControls2*.dll"):
                    if dll.name not in _KEPT_CONTROLS_DLLS:
                        dll.unlink(missing_ok=True)
                (portable / "Qt6QuickNativeStyle.dll").unlink(missing_ok=True)
                for qmltypes in qml_dir.rglob("*.qmltypes"):
                    qmltypes.unlink(missing_ok=True)
                for designer_dir in list(qml_dir.rglob("designer")):
                    if designer_dir.is_dir():
                        remove_tree(designer_dir)

                objdump = toolchain.compiler_bin_dir / "objdump.exe"
                shipped = {p.name.lower() for p in portable.iterdir() if p.is_file()}
                unresolved: List[str] = []
                for binary in portable.rglob("*"):
                    if not binary.is_file() or binary.suffix.lower() not in (".dll", ".exe"):
                        continue
                    out = run_cmd([str(objdump), "-p", str(binary)], env=env, capture=True).stdout
                    for match in _DLL_IMPORT_RE.finditer(out):
                        dep = match.group(1).lower()
                        if (dep.startswith("qt6") or dep.startswith("lib")) and dep not in shipped:
                            unresolved.append(f"{binary.name} -> {dep}")
                if unresolved:
                    raise DevError("Package imports do not resolve: " + ", ".join(unresolved))

                stamp = json.loads((build_dir / "spantui-build.json").read_text(encoding="utf-8"))
                (portable / "spantui-build.json").write_text(
                    json.dumps(
                        {"version": stamp["version"], "builtAtUtc": stamp["builtAtUtc"], "exe": "SpanTui.exe"},
                        indent=2,
                    )
                    + "\n",
                    encoding="utf-8",
                )

            with timed_step("Portable image smoke"):
                smoke_args = ["--headless", "--isolated-workspace", "--data-dir", str(ctx.data_dir())]
                alive, code, _ = self.run_smoke(
                    ctx,
                    portable / "SpanTui.exe",
                    env,
                    app_args=smoke_args,
                    seconds=ctx.config.smoke_seconds,
                    headless=True,
                )
                if not alive:
                    raise DevError(f"Portable image exited early with code {code}.")

            artifacts: List[str] = ["SpanTui-portable/SpanTui.exe", "SpanTui-portable/SpanTui-shell-extension.dll"]
            if not portable_only:
                assert iscc and makeappx
                with timed_step("Shell identity package"):
                    layout = staging / "shell-identity"
                    (layout / "Assets").mkdir(parents=True, exist_ok=True)
                    manifest_tpl = (shell_source / "AppxManifest.xml.in").read_text(encoding="utf-8")
                    (layout / "AppxManifest.xml").write_text(
                        manifest_tpl.replace("@VERSION@", f"{version}.0"), encoding="utf-8"
                    )
                    for asset in ("StoreLogo.png", "Square44x44Logo.png", "Square150x150Logo.png"):
                        shutil.copy2(ctx.root / "assets" / "brand" / asset, layout / "Assets" / asset)
                    msix = portable / "shell" / "SpanTui-shell-identity.msix"
                    run_cmd([str(makeappx), "pack", "/o", "/nv", "/d", str(layout), "/p", str(msix)])
                    signer.sign(msix, ctx, cert_out=portable / "shell" / "SpanTui-shell-identity.cer")
                    remove_tree(layout)

                with timed_step("Inno Setup installer"):
                    run_cmd(
                        [
                            str(iscc),
                            "/Qp",
                            f"/DMyAppVersion={version}",
                            f"/DMyAppSourceDir={portable}",
                            f"/DMyOutputDir={staging}",
                            f"/DMyShellCertificateSelfSigned={'1' if signer.is_self_signed else '0'}",
                            str(installer_script),
                        ]
                    )
                artifacts.extend(
                    [
                        "SpanTui-portable/shell/SpanTui-shell-identity.msix",
                        "SpanTui-portable/shell/SpanTui-shell-identity.cer",
                        f"SpanTui-{version}-Setup.exe",
                    ]
                )

            portable_zip_name = f"SpanTui-{version}-portable.zip"
            with timed_step("Portable archive"):
                _create_zip_windows(staging / portable_zip_name, staging, "SpanTui-portable")
            artifacts.append(portable_zip_name)

            stamp_data = json.loads((portable / "spantui-build.json").read_text(encoding="utf-8"))
            write_release_manifest(
                staging,
                version=version,
                platform_slot=self.platform_slot,
                built_at_utc=stamp_data["builtAtUtc"],
                artifacts=artifacts,
            )

            remove_tree(output_dir)
            output_dir.parent.mkdir(parents=True, exist_ok=True)
            shutil.move(str(staging), str(output_dir))
        finally:
            remove_tree(staging)

        publishable: List[Path] = []
        if not portable_only:
            publishable.append(output_dir / f"SpanTui-{version}-Setup.exe")
        publishable.extend([output_dir / portable_zip_name, output_dir / "release-manifest.json"])
        primary = output_dir / f"SpanTui-{version}-Setup.exe" if not portable_only else output_dir / portable_zip_name
        return PackageResult(
            output_dir=output_dir,
            artifacts=tuple(artifacts),
            publishable_assets=tuple(publishable),
            manifest_path=output_dir / "release-manifest.json",
            primary_archive=primary,
        )

    def check_release_toolchain(self, ctx: DevContext, toolchain: ToolchainInfo) -> List[str]:
        issues: List[str] = []
        qt_ver = first_output_line(self.qmake_path(toolchain), ["-query", "QT_VERSION"])
        gcc_ver = first_output_line(toolchain.cxx_compiler, ["-dumpfullversion"])
        if qt_ver != ctx.pinned["qt"]:
            issues.append(f"Qt {qt_ver} at {toolchain.qt_root} is not pinned Qt {ctx.pinned['qt']}.")
        if gcc_ver != ctx.pinned["mingwGcc"]:
            issues.append(
                f"MinGW gcc {gcc_ver} at {toolchain.compiler_bin_dir} is not pinned {ctx.pinned['mingwGcc']}."
            )
        return issues

    def extra_doctor_rows(
        self, ctx: DevContext, toolchain: Optional[ToolchainInfo]
    ) -> List[Tuple[str, str, str]]:
        rows: List[Tuple[str, str, str]] = []
        if toolchain:
            gcc_ver = first_output_line(toolchain.cxx_compiler, ["-dumpfullversion"])
            note = (
                f"CI/release pins MinGW {ctx.pinned['mingwGcc']}"
                if gcc_ver and gcc_ver != ctx.pinned["mingwGcc"]
                else ""
            )
            rows.append(("MinGW", f"{gcc_ver}  {toolchain.compiler_bin_dir}", note))
        rows.append(
            (
                "packaging",
                "checked by `python dev.py package`",
                "Inno Setup, Windows SDK, and CN=Span cert (`--quick` needs none).",
            )
        )
        return rows
