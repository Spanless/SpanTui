"""Checkout/worktree resolution, cross-platform locking, paths, and process helpers."""

from __future__ import annotations

import contextlib
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Dict, Iterator, List, Mapping, Optional, Sequence, Tuple

from devtool.config import DevConfig, load_config

_SCCACHE_PORT_BASE = 42300
_SCCACHE_PORT_COUNT = 500
_VERSION_RE = re.compile(r"^project\(SpanTui\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)", re.MULTILINE)


class DevError(RuntimeError):
    """Expected user/environment/command failure reported cleanly without traceback."""

    def __init__(self, message: str, exit_code: int = 1) -> None:
        super().__init__(message)
        self.exit_code = exit_code


@dataclass(frozen=True)
class CheckoutInfo:
    root: Path
    main_root: Path
    git_dir: Path
    name: str
    is_worktree: bool


@dataclass(frozen=True)
class LinkedWorktree:
    id: str
    name: str
    path: Path
    exists: bool
    git_dir: Path


@dataclass(frozen=True)
class SccacheConfig:
    main_root: Path
    checkouts: Tuple[Path, ...]
    port: int
    directory: Path
    base_dirs: Tuple[Path, ...]


def path_key(path: Path) -> str:
    norm = str(path.resolve()).rstrip("\\/").lower()
    return hashlib.sha256(norm.encode("utf-8")).hexdigest()[:16]


def resolve_repo_path(base: Path, raw: str) -> Path:
    candidate = Path(raw)
    if candidate.is_absolute():
        return candidate.resolve()
    return (base / candidate).resolve()


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        while True:
            chunk = handle.read(65536)
            if not chunk:
                break
            digest.update(chunk)
    return digest.hexdigest()


def detect_checkout(root: Path) -> CheckoutInfo:
    checkout_root = root.resolve()
    dot_git = checkout_root / ".git"
    if dot_git.is_file():
        for line in dot_git.read_text(encoding="utf-8").splitlines():
            if line.startswith("gitdir:"):
                raw_gitdir = line[len("gitdir:") :].strip()
                git_dir = resolve_repo_path(checkout_root, raw_gitdir)
                common_file = git_dir / "commondir"
                if common_file.is_file():
                    common_dir = resolve_repo_path(
                        git_dir, common_file.read_text(encoding="utf-8").strip()
                    )
                    return CheckoutInfo(
                        root=checkout_root,
                        main_root=common_dir.parent,
                        git_dir=git_dir,
                        name=f"wt-{git_dir.name}",
                        is_worktree=True,
                    )
    return CheckoutInfo(
        root=checkout_root,
        main_root=checkout_root,
        git_dir=dot_git if dot_git.is_dir() else checkout_root / ".dev",
        name="main",
        is_worktree=False,
    )


def linked_worktrees(main_root: Path) -> List[LinkedWorktree]:
    admin_root = main_root / ".git" / "worktrees"
    if not admin_root.is_dir():
        return []
    result: List[LinkedWorktree] = []
    for admin in sorted(admin_root.iterdir(), key=lambda p: p.name):
        if not admin.is_dir():
            continue
        gitdir_file = admin / "gitdir"
        if not gitdir_file.is_file():
            continue
        dot_git = resolve_repo_path(admin, gitdir_file.read_text(encoding="utf-8").strip())
        wt_path = dot_git.parent
        result.append(
            LinkedWorktree(
                id=admin.name,
                name=f"wt-{admin.name}",
                path=wt_path,
                exists=wt_path.is_dir(),
                git_dir=admin,
            )
        )
    return result


class CheckoutLock:
    """Cross-platform per-checkout advisory file lock stored in git_dir (outside .dev/)."""

    def __init__(self, git_dir: Path) -> None:
        self.lock_path = git_dir / "spantui-dev.lock"
        self._handle = None

    def try_acquire(self) -> bool:
        self.lock_path.parent.mkdir(parents=True, exist_ok=True)
        handle = self.lock_path.open("a+b")
        try:
            if sys.platform == "win32":
                import msvcrt

                handle.seek(0)
                if handle.tell() == 0 and self.lock_path.stat().st_size == 0:
                    handle.write(b"\0")
                    handle.flush()
                handle.seek(0)
                msvcrt.locking(handle.fileno(), msvcrt.LK_NBLCK, 1)
            else:
                import fcntl

                fcntl.flock(handle.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
            self._handle = handle
            return True
        except OSError:
            handle.close()
            return False

    def acquire(self, *, wait_message: Optional[str] = None) -> None:
        if self.try_acquire():
            return
        if wait_message:
            print(wait_message, flush=True)
        while not self.try_acquire():
            time.sleep(0.15)

    def release(self) -> None:
        handle = self._handle
        if handle is None:
            return
        self._handle = None
        try:
            if sys.platform == "win32":
                import msvcrt

                handle.seek(0)
                msvcrt.locking(handle.fileno(), msvcrt.LK_UNLCK, 1)
            else:
                import fcntl

                fcntl.flock(handle.fileno(), fcntl.LOCK_UN)
        except OSError:
            pass
        finally:
            handle.close()

    def __enter__(self) -> "CheckoutLock":
        self.acquire()
        return self

    def __exit__(self, *_exc) -> None:
        self.release()


def is_checkout_busy(checkout_root: Path) -> bool:
    info = detect_checkout(checkout_root)
    lock = CheckoutLock(info.git_dir)
    if lock.try_acquire():
        lock.release()
        return False
    return True


def read_project_version(root: Path) -> str:
    cmake_lists = root / "CMakeLists.txt"
    if not cmake_lists.is_file():
        raise DevError(f"CMake project file was not found: {cmake_lists}")
    text = cmake_lists.read_text(encoding="utf-8")
    match = _VERSION_RE.search(text)
    if not match:
        raise DevError("Could not read project(SpanTui VERSION X.Y.Z) from CMakeLists.txt.")
    return match.group(1)


def read_pinned_versions(root: Path) -> Dict[str, str]:
    path = root / "tools" / "toolchain-versions.json"
    if not path.is_file():
        raise DevError(f"Pinned toolchain versions file missing: {path}")
    return json.loads(path.read_text(encoding="utf-8"))


@contextlib.contextmanager
def timed_step(name: str) -> Iterator[None]:
    print(f">> {name}...", flush=True)
    started = time.perf_counter()
    try:
        yield
    finally:
        elapsed = time.perf_counter() - started
        print(f"   {name} done in {elapsed:.1f}s", flush=True)


def run_cmd(
    args: Sequence[str],
    *,
    cwd: Optional[Path] = None,
    env: Optional[Mapping[str, str]] = None,
    check: bool = True,
    capture: bool = False,
) -> subprocess.CompletedProcess[str]:
    str_args = [str(a) for a in args]
    proc = subprocess.run(
        str_args,
        cwd=str(cwd) if cwd else None,
        env=dict(env) if env is not None else None,
        text=True,
        encoding="utf-8",
        errors="replace",
        capture_output=capture,
    )
    if check and proc.returncode != 0:
        detail = ""
        if capture:
            detail = (proc.stderr or proc.stdout or "").strip()
        msg = f"Command failed ({proc.returncode}): {' '.join(str_args)}"
        if detail:
            msg = f"{msg}\n{detail}"
        raise DevError(msg, exit_code=proc.returncode or 1)
    return proc


def ps_single_quote(value: object) -> str:
    return "'" + str(value).replace("'", "''") + "'"


def windows_powershell_env(env: Optional[Mapping[str, str]] = None) -> Dict[str, str]:
    """Strip PSModulePath so Windows PowerShell 5.1 does not inherit pwsh 7 modules."""
    source = os.environ if env is None else env
    return {k: v for k, v in source.items() if k.upper() != "PSMODULEPATH"}


def windows_powershell_exe(env: Optional[Mapping[str, str]] = None) -> str:
    source = os.environ if env is None else env
    sys_root = next((v for k, v in source.items() if k.upper() == "SYSTEMROOT" and v), r"C:\Windows")
    candidate = Path(sys_root) / "System32" / "WindowsPowerShell" / "v1.0" / "powershell.exe"
    return str(candidate) if candidate.is_file() else "powershell.exe"


def run_windows_powershell(
    script: str,
    *,
    cwd: Optional[Path] = None,
    env: Optional[Mapping[str, str]] = None,
    check: bool = True,
    capture: bool = False,
) -> subprocess.CompletedProcess[str]:
    prelude = (
        "$ErrorActionPreference = 'Stop'; "
        "try { [Console]::OutputEncoding = [System.Text.Encoding]::UTF8 } catch {};\n"
    )
    return run_cmd(
        [
            windows_powershell_exe(env),
            "-NoLogo",
            "-NoProfile",
            "-NonInteractive",
            "-Command",
            prelude + script,
        ],
        cwd=cwd,
        env=windows_powershell_env(env),
        check=check,
        capture=capture,
    )


def git(root: Path, *args: str, check: bool = True) -> subprocess.CompletedProcess[str]:
    return run_cmd(["git", "-C", str(root), *args], check=check, capture=True)


def remove_tree(path: Path) -> None:
    if not path.exists() and not path.is_symlink():
        return
    if path.is_symlink() or path.is_file():
        path.unlink(missing_ok=True)
        return

    def _on_error(func, target, _exc_info):
        try:
            os.chmod(target, 0o700)
            func(target)
        except OSError:
            pass

    shutil.rmtree(path, onerror=_on_error)


class DevContext:
    """Shared context passed to every command and platform strategy."""

    def __init__(self, repo_root: Path, config: Optional[DevConfig] = None) -> None:
        self.checkout = detect_checkout(repo_root)
        self.root = self.checkout.root
        self.main_root = self.checkout.main_root
        self.config = (
            config
            if config is not None
            else load_config(self.root, self.main_root, apply_to_env=True)
        )
        self.pinned = read_pinned_versions(self.root)

    @property
    def version(self) -> str:
        return read_project_version(self.root)

    def dev_dir(self, *parts: str, create: bool = True) -> Path:
        path = self.root / ".dev"
        for part in parts:
            path = path / part
        if create:
            path.mkdir(parents=True, exist_ok=True)
        return path

    def data_dir(self, *, create: bool = True) -> Path:
        if self.config.data_dir:
            path = resolve_repo_path(self.root, self.config.data_dir)
        else:
            path = self.root / ".dev" / "data"
        if create:
            path.mkdir(parents=True, exist_ok=True)
        return path

    def build_dir(self, *, checkout_root: Optional[Path] = None, subdir: str = "") -> Path:
        info = self.checkout if checkout_root is None else detect_checkout(checkout_root)
        if not self.config.build_root:
            base = (info.root / "target" / "build").resolve()
        else:
            base = (resolve_repo_path(info.main_root, self.config.build_root) / info.name).resolve()
        return base / subdir if subdir else base

    def release_dir(self, platform_slot: str, *, version: Optional[str] = None) -> Path:
        ver = version or self.version
        if not self.config.artifact_root:
            return (self.root / "target" / "release" / ver / platform_slot).resolve()
        return (
            resolve_repo_path(self.main_root, self.config.artifact_root)
            / "span-tui"
            / ver
            / platform_slot
        ).resolve()

    def worktree_root(self) -> Path:
        if not self.config.worktree_root:
            return self.main_root.parent / f"{self.main_root.name}.worktrees"
        return resolve_repo_path(self.main_root, self.config.worktree_root)

    def sccache_config(self) -> SccacheConfig:
        checkouts: List[Path] = [self.main_root]
        for wt in linked_worktrees(self.main_root):
            if wt.exists:
                checkouts.append(wt.path)

        base_dirs: List[Path] = []
        for co in checkouts:
            base_dirs.append(co)
            bdir = self.build_dir(checkout_root=co)
            try:
                bdir.relative_to(co)
            except ValueError:
                base_dirs.append(bdir)

        if self.config.sccache_dir:
            cache_dir = resolve_repo_path(self.main_root, self.config.sccache_dir)
        elif self.config.build_root:
            cache_dir = resolve_repo_path(self.main_root, self.config.build_root) / "sccache"
        else:
            cache_dir = (self.main_root / "target" / "sccache").resolve()

        port = _SCCACHE_PORT_BASE + int(path_key(self.main_root)[:6], 16) % _SCCACHE_PORT_COUNT
        unique_dirs = sorted(set(base_dirs), key=lambda p: len(str(p)), reverse=True)
        return SccacheConfig(
            main_root=self.main_root,
            checkouts=tuple(checkouts),
            port=port,
            directory=cache_dir,
            base_dirs=tuple(unique_dirs),
        )

    def default_jobs(self, cli_jobs: int = 0) -> int:
        if cli_jobs > 0:
            return cli_jobs
        if self.config.jobs > 0:
            return self.config.jobs
        return os.cpu_count() or 4
