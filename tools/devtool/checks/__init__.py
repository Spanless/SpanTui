"""Shared thread-safe repo file index and unified static-check result model."""

from __future__ import annotations

import os
import threading
from dataclasses import dataclass, field
from pathlib import Path
from typing import Dict, List, Optional, Sequence, Tuple

from devtool.context import git


@dataclass
class CheckResult:
    name: str
    ok: bool
    summary: str
    violations: List[str] = field(default_factory=list)


class RepoIndex:
    """Lazy-cached, thread-safe git and directory index shared across all static checks."""

    def __init__(self, root: Path) -> None:
        self.root = root.resolve()
        self._lock = threading.Lock()
        self._tracked: Optional[List[str]] = None
        self._tracked_symlinks: Optional[List[str]] = None
        self._untracked: Optional[List[str]] = None
        self._text_cache: Dict[Path, str] = {}
        self._dir_walk_cache: Dict[str, List[Path]] = {}

    def rel(self, path: Path) -> str:
        return path.resolve().relative_to(self.root).as_posix()

    def read_text(self, path: Path) -> str:
        resolved = path.resolve()
        cached = self._text_cache.get(resolved)
        if cached is not None:
            return cached
        text = resolved.read_text(encoding="utf-8", errors="replace")
        with self._lock:
            self._text_cache[resolved] = text
        return text

    def _load_stage_index(self) -> Tuple[List[str], List[str]]:
        with self._lock:
            if self._tracked is None or self._tracked_symlinks is None:
                tracked: List[str] = []
                symlinks: List[str] = []
                out = git(self.root, "ls-files", "-s").stdout
                for line in out.splitlines():
                    if not line:
                        continue
                    meta, sep, rel = line.partition("\t")
                    if not sep:
                        continue
                    tracked.append(rel)
                    if meta.startswith("120000 "):
                        symlinks.append(rel)
                self._tracked = tracked
                self._tracked_symlinks = symlinks
            return list(self._tracked), list(self._tracked_symlinks)

    def tracked_files(self) -> List[str]:
        tracked, _ = self._load_stage_index()
        return tracked

    def tracked_symlinks(self) -> List[str]:
        _, symlinks = self._load_stage_index()
        return symlinks

    def untracked_files(self) -> List[str]:
        with self._lock:
            if self._untracked is None:
                out = git(self.root, "ls-files", "--others", "--exclude-standard").stdout
                self._untracked = [line for line in out.splitlines() if line]
            return list(self._untracked)

    def tracked_and_untracked(self) -> List[str]:
        return sorted(set(self.tracked_files()) | set(self.untracked_files()))

    def changed_files(self, *, staged: bool = False, base: str = "") -> List[str]:
        if staged:
            out = git(self.root, "diff", "--cached", "--name-only").stdout
            return sorted({line for line in out.splitlines() if line})
        if base:
            out = git(self.root, "diff", "--name-only", base).stdout
            return sorted({line for line in out.splitlines() if line})
        out = git(self.root, "diff", "--name-only", "HEAD").stdout
        files = {line for line in out.splitlines() if line}
        files.update(self.untracked_files())
        return sorted(files)

    def files_under(self, subdir: str, *, suffixes: Optional[Sequence[str]] = None) -> List[Path]:
        norm_sub = subdir.replace("\\", "/").strip("/")
        all_files = self._dir_walk_cache.get(norm_sub)
        if all_files is None:
            base = self.root / norm_sub
            found: List[Path] = []
            if base.is_dir():
                for dirpath, dirnames, filenames in os.walk(base):
                    dirnames.sort()
                    dp = Path(dirpath)
                    for fname in sorted(filenames):
                        found.append(dp / fname)
            with self._lock:
                self._dir_walk_cache.setdefault(norm_sub, found)
                all_files = self._dir_walk_cache[norm_sub]
        if suffixes is None:
            return list(all_files)
        suffix_set = {s.lower() for s in suffixes}
        return [p for p in all_files if p.suffix.lower() in suffix_set]


def line_number_at(text: str, offset: int) -> int:
    return text.count("\n", 0, offset) + 1
