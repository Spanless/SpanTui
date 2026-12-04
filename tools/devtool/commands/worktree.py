"""Cross-platform git worktree manager (`python dev.py worktree`)."""

from __future__ import annotations

import os
import re
from pathlib import Path
from typing import Dict, List, Optional, Sequence

from devtool.context import (
    CheckoutLock,
    DevContext,
    DevError,
    detect_checkout,
    git,
    linked_worktrees,
    remove_tree,
    resolve_repo_path,
)
from devtool.platform.base import PlatformStrategy, configure_repo_sccache


def _is_spantui_build_tree(path: Path) -> bool:
    return (path / ".spantui-configure").is_file() or (path / "CMakeCache.txt").is_file()


def _worktree_branches(main_root: Path) -> Dict[str, str]:
    out = git(main_root, "worktree", "list", "--porcelain").stdout
    by_path: Dict[str, str] = {}
    cur_path = ""
    cur_branch = "(detached)"
    for line in out.splitlines() + [""]:
        if line.startswith("worktree "):
            cur_path = str(Path(line[9:]).resolve()).lower()
            cur_branch = "(detached)"
        elif line.startswith("branch "):
            cur_branch = line[7:].removeprefix("refs/heads/")
        elif line == "" and cur_path:
            by_path[cur_path] = cur_branch
            cur_path = ""
    return by_path


def _build_root(ctx: DevContext) -> Optional[Path]:
    if not ctx.config.build_root:
        return None
    return resolve_repo_path(ctx.main_root, ctx.config.build_root)


def _orphan_build_trees(build_root: Path, owned: set[str]) -> List[Path]:
    if not build_root.is_dir():
        return []
    return sorted(
        p
        for p in build_root.iterdir()
        if p.is_dir() and p.name.startswith("wt-") and p.name not in owned and _is_spantui_build_tree(p)
    )


def _sync_sccache(ctx: DevContext) -> None:
    env = dict(os.environ)
    configure_repo_sccache(ctx, env)


def run_worktree_command(
    ctx: DevContext,
    platform: Optional[PlatformStrategy],
    *,
    action: str = "list",
    args: Sequence[str] = (),
) -> int:
    main = ctx.main_root

    if action == "list":
        branches = _worktree_branches(main)
        main_branch = git(main, "branch", "--show-current", check=False).stdout.strip() or "(detached)"
        rows = [("main", main_branch, main, True)]
        for wt in linked_worktrees(main):
            br = branches.get(str(wt.path.resolve()).lower(), "(unknown)")
            rows.append((wt.name, br, wt.path, wt.exists))
        for name, br, path, exists in rows:
            state = "" if exists else "  (folder missing: run `python dev.py worktree prune`)"
            print(f"{name:<28} {br}{state}")
            print(f"    checkout: {path}")
            if exists:
                bdir = ctx.build_dir(checkout_root=path)
                built = "" if (bdir / "build.ninja").is_file() else "  (not built yet)"
                print(f"    build:    {bdir}{built}")
        broot = _build_root(ctx)
        if broot:
            owned = {row[0] for row in rows}
            for orphan in _orphan_build_trees(broot, owned):
                print(f"Orphaned build tree {orphan} (`python dev.py worktree prune` removes it)")
        return 0

    if action == "add":
        if not (1 <= len(args) <= 2):
            raise DevError("Usage: python dev.py worktree add <branch> [<base>]")
        branch = args[0]
        base = args[1] if len(args) == 2 else "dev"
        if git(main, "check-ref-format", "--branch", branch, check=False).returncode != 0:
            raise DevError(f"{branch} is not a valid branch name.")
        wt_path = ctx.worktree_root() / re.sub(r"[\\/]", "-", branch)
        if wt_path.exists():
            raise DevError(f"{wt_path} already exists.")
        wt_path.parent.mkdir(parents=True, exist_ok=True)
        has_branch = git(main, "show-ref", "--verify", "--quiet", f"refs/heads/{branch}", check=False).returncode == 0
        if has_branch:
            git(main, "worktree", "add", str(wt_path), branch)
        else:
            git(main, "worktree", "add", "-b", branch, str(wt_path), base)
        info = detect_checkout(wt_path)
        _sync_sccache(ctx)
        print(f"Worktree {info.name} on {branch}")
        print(f"  checkout: {wt_path}")
        print(f"  build:    {ctx.build_dir(checkout_root=wt_path)}")
        print(f"  data:     {wt_path / '.dev' / 'data'}")
        return 0

    if action == "remove":
        if len(args) != 1:
            raise DevError("Usage: python dev.py worktree remove <id|branch>")
        key = args[0]
        branches = _worktree_branches(main)
        key_path = str(Path(key).resolve()).lower() if Path(key).exists() else ""
        matches = []
        for wt in linked_worktrees(main):
            br = branches.get(str(wt.path.resolve()).lower(), "(unknown)")
            if (
                wt.id.lower() == key.lower()
                or wt.name.lower() == key.lower()
                or br == key
                or (key_path and str(wt.path.resolve()).lower() == key_path)
            ):
                matches.append((wt, br))
        if not matches:
            raise DevError(f"No linked worktree matches {key}; run `python dev.py worktree list`.")
        if len(matches) > 1:
            raise DevError(f"{key} matches multiple worktrees; pass its id from `python dev.py worktree list`.")
        wt, br = matches[0]
        if wt.path.resolve() == ctx.root.resolve():
            raise DevError("Run `python dev.py worktree remove` from another checkout than the one being removed.")

        lock = CheckoutLock(wt.git_dir)
        if not lock.try_acquire():
            raise DevError(f"A dev command is running in {wt.path}; wait for it to finish.")
        try:
            if wt.exists and platform is not None:
                bdir = ctx.build_dir(checkout_root=wt.path)
                platform.stop_running_image(platform.app_executable(bdir, "SpanTui-test"))
                platform.stop_running_image(platform.app_executable(bdir / "release", "SpanTui-pre"))
            proc = git(main, "worktree", "remove", str(wt.path), check=False)
            if proc.returncode != 0:
                raise DevError(f"git kept {wt.path}: commit or discard its changes first.\n{proc.stderr.strip()}")
        finally:
            lock.release()

        broot = _build_root(ctx)
        if broot:
            tree = broot / wt.name
            if tree.is_dir() and _is_spantui_build_tree(tree):
                print(f"Removing build tree {tree}")
                remove_tree(tree)
        _sync_sccache(ctx)
        print(f"Removed worktree {wt.name}. Branch {br} is kept; delete with `git branch -d {br}` once merged.")
        return 0

    if action == "prune":
        git(main, "worktree", "prune")
        _sync_sccache(ctx)
        broot = _build_root(ctx)
        if not broot or not broot.is_dir():
            print("Worktree records pruned; no SPANTUI_BUILD_ROOT build trees to check.")
            return 0
        owned = {wt.name for wt in linked_worktrees(main)}
        orphans = _orphan_build_trees(broot, owned)
        for orphan in orphans:
            print(f"Removing build tree {orphan}")
            remove_tree(orphan)
        print(f"Pruned: {len(orphans)} orphaned build tree(s) under {broot}.")
        return 0

    raise DevError(f"Unknown worktree action: {action} (expected add, list, remove, prune).")
