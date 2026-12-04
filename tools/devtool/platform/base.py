"""PlatformStrategy abstraction, shared sccache lifecycle, and manifest writer."""

from __future__ import annotations

import json
import os
import shutil
import socket
import subprocess
import time
from abc import ABC, abstractmethod
from dataclasses import dataclass, field
from pathlib import Path
from typing import Dict, List, Mapping, Optional, Sequence, Tuple

from devtool.context import (
    DevContext,
    is_checkout_busy,
    run_cmd,
    sha256_file,
)
from devtool.platform.signing import SigningStrategy, create_signer


@dataclass(frozen=True)
class ToolchainInfo:
    qt_root: Path
    qt6_dir: Path
    cmake: Path
    ctest: Path
    ninja: Path
    ninja_dir: Path
    c_compiler: Path
    cxx_compiler: Path
    compiler_bin_dir: Path
    linker: str = ""
    linker_dir: Optional[Path] = None
    deploy_tool: Optional[Path] = None
    extra: Dict[str, str] = field(default_factory=dict)


@dataclass(frozen=True)
class PackageResult:
    output_dir: Path
    artifacts: Tuple[str, ...]
    publishable_assets: Tuple[Path, ...]
    manifest_path: Path
    primary_archive: Path


def _norm_sccache_dir(path: Path) -> str:
    return str(path.resolve()).replace("\\", "/").rstrip("/").lower() + "/"


def _is_loopback_port_open(port: int, timeout: float = 0.05) -> bool:
    """Fast local port probe so stopped sccache does not stall 2s on Windows TCP retries."""
    try:
        with socket.create_connection(("127.0.0.1", port), timeout=timeout):
            return True
    except OSError:
        return False


def update_sccache_basedirs_registry(ctx: DevContext, cache_dir: Path, checkouts: Sequence[Path]) -> None:
    """Keep tools/sccache_launcher.cpp aware of all worktree source/build roots."""
    desired: List[str] = []
    for co in checkouts:
        norm_co = str(co.resolve()).replace("\\", "/").rstrip("/")
        desired.append(f"S {norm_co}")
        bdir = ctx.build_dir(checkout_root=co)
        for tree in (bdir, bdir / "release", bdir / "coverage"):
            norm_tree = str(tree.resolve()).replace("\\", "/").rstrip("/")
            desired.append(f"B {norm_tree}")

    registry = cache_dir / "spantui-basedirs.txt"
    existing = set()
    if registry.is_file():
        for line in registry.read_text(encoding="utf-8", errors="replace").splitlines():
            trimmed = line.strip()
            if trimmed:
                existing.add(trimmed.lower())

    missing: List[str] = []
    seen = set()
    for entry in desired:
        key = entry.lower()
        if key not in existing and key not in seen:
            seen.add(key)
            missing.append(entry)
    if not missing:
        return
    try:
        cache_dir.mkdir(parents=True, exist_ok=True)
        with registry.open("a", encoding="utf-8", newline="\n") as handle:
            handle.write("\n".join(missing) + "\n")
    except OSError:
        pass


def query_sccache_server(sccache_exe: str, env: Mapping[str, str]) -> Optional[Dict[str, object]]:
    proc = subprocess.run(
        [sccache_exe, "--show-stats", "--stats-format=json"],
        env=dict(env),
        text=True,
        encoding="utf-8",
        errors="replace",
        capture_output=True,
    )
    if proc.returncode != 0 or not proc.stdout.strip():
        return None
    try:
        data = json.loads(proc.stdout)
    except json.JSONDecodeError:
        return None

    def _sum_counts(obj) -> int:
        if not isinstance(obj, dict):
            return 0
        counts = obj.get("counts")
        if isinstance(counts, dict):
            return sum(int(v) for v in counts.values())
        return 0

    raw_loc = str(data.get("cache_location", ""))
    directory = raw_loc
    if '"' in raw_loc:
        parts = raw_loc.split('"')
        if len(parts) >= 2:
            directory = parts[1].replace("\\\\", "\\")
    stats = data.get("stats") or {}
    return {
        "basedirs": data.get("basedirs"),
        "direct_mode": bool(data.get("use_preprocessor_cache_mode", False)),
        "directory": directory,
        "hits": _sum_counts(stats.get("cache_hits")),
        "misses": _sum_counts(stats.get("cache_misses")),
        "version": str(data.get("version", "")),
    }


def configure_repo_sccache(ctx: DevContext, env: Dict[str, str]) -> None:
    """Configure repo-private sccache across Windows and macOS when mode is 'auto'."""
    mode = ctx.config.sccache_mode
    if mode in ("external", "off"):
        if mode == "external":
            env["SPANTUI_SCCACHE"] = "external"
        return

    sccache = shutil.which("sccache", path=env.get("PATH"))
    if not sccache:
        return

    cfg = ctx.sccache_config()
    cfg.directory.mkdir(parents=True, exist_ok=True)
    update_sccache_basedirs_registry(ctx, cfg.directory, cfg.checkouts)

    env["SCCACHE_SERVER_PORT"] = str(cfg.port)
    env["SCCACHE_DIR"] = str(cfg.directory)
    env["SCCACHE_CACHE_SIZE"] = ctx.config.sccache_size
    env["SCCACHE_BASEDIRS"] = os.pathsep.join(str(p) for p in cfg.base_dirs)
    # Direct mode caches absolute header paths and causes false hits across worktrees.
    env["SCCACHE_DIRECT"] = "false"

    # If the server is currently stopped, skip the slow TCP retry timeout: the first
    # compile invocation starts a fresh server using the exact env vars we just set.
    if not _is_loopback_port_open(cfg.port):
        return

    server = query_sccache_server(sccache, env)
    if server is None or server.get("basedirs") is None:
        return

    wanted = sorted(_norm_sccache_dir(p) for p in cfg.base_dirs)
    actual = sorted(_norm_sccache_dir(Path(str(p))) for p in server["basedirs"])  # type: ignore[arg-type]
    same_cache = _norm_sccache_dir(Path(str(server["directory"]))) == _norm_sccache_dir(cfg.directory)
    if wanted == actual and same_cache and not server.get("direct_mode"):
        return

    busy = [str(co) for co in cfg.checkouts if co != ctx.root and is_checkout_busy(co)]
    if busy:
        print(
            f"Compiler cache: not restarting sccache while a dev command runs in {', '.join(busy)}; "
            "this build may miss objects from newly added worktrees."
        )
        return

    print(f"Compiler cache: restarting sccache (port {cfg.port}) for {len(cfg.checkouts)} checkout(s)")
    subprocess.run([sccache, "--stop-server"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    started = subprocess.run([sccache, "--start-server"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if started.returncode != 0:
        print("Compiler cache: sccache did not restart; compiling through it anyway.")


def write_release_manifest(
    staging_dir: Path,
    *,
    version: str,
    platform_slot: str,
    built_at_utc: str,
    artifacts: Sequence[str],
    extra: Optional[Mapping[str, object]] = None,
) -> Path:
    """Write a unified SHA-256 release-manifest.json across platforms."""
    payload: Dict[str, object] = {
        "name": "SpanTui",
        "version": version,
        "platform": platform_slot,
        "builtAtUtc": built_at_utc,
        "generatedAtUtc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "artifacts": [
            {
                "file": rel,
                "size": (staging_dir / rel).stat().st_size,
                "sha256": sha256_file(staging_dir / rel),
            }
            for rel in artifacts
        ],
    }
    if extra:
        payload.update(extra)
    manifest_path = staging_dir / "release-manifest.json"
    manifest_path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
    return manifest_path


def first_output_line(exe: Path, args: Sequence[str]) -> str:
    try:
        proc = run_cmd([str(exe), *args], check=False, capture=True)
        text = (proc.stdout or proc.stderr or "").strip()
        return text.splitlines()[0].strip() if text else ""
    except OSError:
        return ""


class PlatformStrategy(ABC):
    """OS-specific strategy encapsulating toolchain discovery, runtime, and packaging."""

    @property
    @abstractmethod
    def name(self) -> str:
        ...

    @property
    @abstractmethod
    def platform_slot(self) -> str:
        ...

    @property
    def exe_suffix(self) -> str:
        return ""

    @property
    def needs_standalone_deploy(self) -> bool:
        return False

    def exe_name(self, stem: str) -> str:
        return f"{stem}{self.exe_suffix}"

    def qmake_path(self, toolchain: ToolchainInfo) -> Path:
        return toolchain.qt_root / "bin" / self.exe_name("qmake")

    def gcov_path(self, toolchain: ToolchainInfo) -> Path:
        return toolchain.cxx_compiler.parent / self.exe_name("gcov")

    def venv_bin_dir(self, venv_root: Path) -> Path:
        return venv_root / "bin"

    def signing_strategy(self, ctx: DevContext) -> SigningStrategy:
        return create_signer(self.name, ctx.config.signing_mode)

    @abstractmethod
    def resolve_toolchain(self, ctx: DevContext, *, require_deploy: bool = False) -> ToolchainInfo:
        ...

    @abstractmethod
    def build_env(self, ctx: DevContext, toolchain: ToolchainInfo) -> Dict[str, str]:
        ...

    @abstractmethod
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
        ...

    @abstractmethod
    def app_executable(self, build_dir: Path, output_name: str = "SpanTui-test") -> Path:
        ...

    def test_executable(self, build_dir: Path, test_name: str) -> Path:
        return build_dir / self.exe_name(test_name)

    def stop_running_image(self, executable: Path) -> None:
        return None

    def before_app_build(
        self,
        ctx: DevContext,
        toolchain: ToolchainInfo,
        build_dir: Path,
        env: Mapping[str, str],
        *,
        jobs: int = 0,
    ) -> None:
        return None

    def deploy_standalone_exe(self, toolchain: ToolchainInfo, exe: Path, env: Mapping[str, str]) -> None:
        return None

    @abstractmethod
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
        ...

    @abstractmethod
    def launch_app(
        self,
        ctx: DevContext,
        executable: Path,
        env: Mapping[str, str],
        *,
        app_args: Sequence[str],
        headless: bool,
    ) -> int:
        ...

    @abstractmethod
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
        ...

    def extra_doctor_rows(
        self, ctx: DevContext, toolchain: Optional[ToolchainInfo]
    ) -> List[Tuple[str, str, str]]:
        return []

    def check_release_toolchain(self, ctx: DevContext, toolchain: ToolchainInfo) -> List[str]:
        return []
