"""Platform-independent GitHub Release gate & publisher (`python dev.py release`)."""

from __future__ import annotations

import json
import os
import re
import shutil
from pathlib import Path
from typing import List, Optional, Sequence

from devtool.checks import RepoIndex
from devtool.checks.version import run_version_check
from devtool.commands.package import build_package
from devtool.context import DevContext, DevError, git, run_cmd, timed_step
from devtool.platform.base import PlatformStrategy

_GITHUB_REPO_RE = re.compile(r"github\.com[:/]([^/]+/[^/]+?)(?:\.git)?/?$")


def _github_repo(ctx: DevContext) -> str:
    env_repo = os.environ.get("GITHUB_REPOSITORY", "").strip()
    if env_repo:
        return env_repo
    origin = git(ctx.root, "remote", "get-url", "origin").stdout.strip()
    m = _GITHUB_REPO_RE.search(origin)
    if not m:
        raise DevError(f"origin is not a GitHub repository: {origin}")
    return m.group(1)


def _publish_assets(
    ctx: DevContext,
    *,
    repo: str,
    tag: str,
    version: str,
    head: str,
    notes_file: Path,
    assets: Sequence[Path],
    dry_run: bool,
    blocked: List[str],
) -> int:
    for asset in assets:
        if not asset.is_file():
            raise DevError(f"Release asset does not exist: {asset}")
        if asset.name.endswith("release-manifest.json"):
            manifest = json.loads(asset.read_text(encoding="utf-8"))
            if manifest.get("version") != version:
                raise DevError(
                    f"{asset} says version {manifest.get('version')}, expected {version}."
                )

    if dry_run:
        names = ", ".join(a.name for a in assets)
        print("Dry run: would now run")
        print(
            f'  gh release create {tag} {names} --repo {repo} --draft --target {head} '
            f'--title "SpanTui {version}" --notes-file {notes_file}'
        )
        print(f"  gh release edit {tag} --repo {repo} --draft=false --latest")
        if blocked:
            print(f"DRY_RUN_BLOCKED: a real release would stop at {len(blocked)} gate(s) above.")
            return 1
        print(f"DRY_RUN_OK: {tag} is ready to release.")
        return 0

    with timed_step(f"Publish GitHub release {tag}"):
        run_cmd(
            [
                "gh",
                "release",
                "create",
                tag,
                *(str(a) for a in assets),
                "--repo",
                repo,
                "--draft",
                "--target",
                head,
                "--title",
                f"SpanTui {version}",
                "--notes-file",
                str(notes_file),
            ]
        )
        run_cmd(["gh", "release", "edit", tag, "--repo", repo, "--draft=false", "--latest"])
    print(f"RELEASE_OK: https://github.com/{repo}/releases/tag/{tag}")
    return 0


def run_release_command(
    ctx: DevContext,
    platform: Optional[PlatformStrategy],
    *,
    dry_run: bool = False,
    publish_only: bool = False,
    assets: Sequence[str] = (),
    jobs: int = 0,
) -> int:
    version = ctx.version
    tag = f"v{version}"
    blocked: List[str] = []

    def stop_gate(msg: str) -> None:
        if not dry_run:
            raise DevError(msg)
        print(f"BLOCKED: {msg}")
        blocked.append(msg)

    has_gh = shutil.which("gh") is not None
    if not has_gh:
        stop_gate("The GitHub CLI (gh) is required: https://cli.github.com, then `gh auth login`.")

    repo = _github_repo(ctx)
    head = git(ctx.root, "rev-parse", "HEAD").stdout.strip()
    if not publish_only:
        git(ctx.root, "fetch", "--quiet", "origin", "master")
        master = git(ctx.root, "rev-parse", "origin/master").stdout.strip()
        if head != master:
            stop_gate(
                f"HEAD ({head}) is not origin/master ({master}); release from master's head."
            )
        dirty = git(ctx.root, "status", "--porcelain").stdout.strip()
        if dirty:
            stop_gate(f"The working tree has uncommitted changes:\n{dirty}")

    notes = ctx.dev_dir("tmp") / f"release-notes-{version}.md"
    notes.unlink(missing_ok=True)
    ver_result = run_version_check(RepoIndex(ctx.root), notes_out=notes)
    for v in ver_result.violations:
        print(f"  {v}")
    if not ver_result.ok:
        stop_gate(f"Version {version} is not ready to release; fix it on dev and merge to master first.")

    if publish_only:
        if not assets:
            raise DevError("--publish-only requires at least one --asset <file>.")
        asset_paths = [Path(a).resolve() for a in assets]
        return _publish_assets(
            ctx,
            repo=repo,
            tag=tag,
            version=version,
            head=head,
            notes_file=notes,
            assets=asset_paths,
            dry_run=dry_run,
            blocked=blocked,
        )

    assert platform is not None
    toolchain = platform.resolve_toolchain(ctx, require_deploy=True)
    for issue in platform.check_release_toolchain(ctx, toolchain):
        stop_gate(issue)

    in_master_ci = (
        os.environ.get("GITHUB_ACTIONS") == "true"
        and os.environ.get("GITHUB_WORKFLOW_REF", "").endswith("/.github/workflows/ci.yml@refs/heads/master")
    )
    if in_master_ci:
        print(f"CI release job: tested by run {os.environ.get('GITHUB_RUN_ID', '')} of this commit.")
    elif has_gh:
        proc = run_cmd(
            [
                "gh",
                "run",
                "list",
                "--repo",
                repo,
                "--workflow",
                "ci.yml",
                "--commit",
                head,
                "--event",
                "push",
                "--json",
                "status,conclusion,url",
            ],
            check=False,
            capture=True,
        )
        if proc.returncode != 0:
            stop_gate("Could not list CI runs of this commit (`gh auth status`?).")
        else:
            runs = json.loads(proc.stdout or "[]")
            if not runs:
                stop_gate(f"No CI push run for {head} yet.")
            elif runs[0].get("status") != "completed" or runs[0].get("conclusion") != "success":
                stop_gate(
                    f"CI for {head} is {runs[0].get('status')}/{runs[0].get('conclusion')}: {runs[0].get('url')}"
                )
            else:
                print(f"CI passed for {head}: {runs[0].get('url')}")

    print(f"{'Rehearsing' if dry_run else 'Releasing'} {tag} from {head}")
    pkg = build_package(ctx, platform, jobs=jobs)
    release_assets: List[Path] = list(pkg.publishable_assets)

    for extra in assets:
        extra_path = Path(extra).resolve()
        if not extra_path.is_file():
            raise DevError(f"Release asset {extra} does not exist.")
        if not extra_path.name.startswith(f"SpanTui-{version}-") and not extra_path.name.endswith("manifest.json"):
            raise DevError(f"Release asset {extra_path.name} is not named SpanTui-{version}-*.")
        release_assets.append(extra_path)

    return _publish_assets(
        ctx,
        repo=repo,
        tag=tag,
        version=version,
        head=head,
        notes_file=notes,
        assets=release_assets,
        dry_run=dry_run,
        blocked=blocked,
    )
