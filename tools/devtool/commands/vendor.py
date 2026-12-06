"""Low-frequency vendor & certificate maintenance (`python dev.py vendor`)."""

from __future__ import annotations

import base64
import os
import re
import secrets
import shutil
import subprocess
import sys
import urllib.request
import uuid
import zipfile
from datetime import datetime, timedelta, timezone
from pathlib import Path
from typing import Optional

from devtool.context import DevContext, DevError, git, remove_tree, run_cmd, sha256_file
from devtool.platform.macos import build_macos_ghostty_vt
from devtool.platform.win_crypto import (
    SHELL_CERT_FRIENDLY_NAME,
    SHELL_CERT_SUBJECT,
    WindowsCertificate,
    create_self_signed_shell_cert,
    delete_cert_from_current_user_my,
    export_pfx_bytes,
    list_current_user_my_certs,
    verify_authenticode_signature,
)


def _update_conpty(ctx: DevContext, version: str) -> int:
    if sys.platform != "win32":
        raise DevError("`vendor conpty` requires Windows (Authenticode verification).")
    target = ctx.root / "src" / "terminal" / "vendor" / "conpty" / "x64"
    work = ctx.dev_dir("tmp", f"conpty-{uuid.uuid4().hex}")
    try:
        pkg_id = "microsoft.windows.console.conpty"
        lower = version.lower()
        nupkg = work / f"{pkg_id}.{lower}.nupkg"
        url = f"https://api.nuget.org/v3-flatcontainer/{pkg_id}/{lower}/{pkg_id}.{lower}.nupkg"
        urllib.request.urlretrieve(url, nupkg)

        extracted = work / "package"
        with zipfile.ZipFile(nupkg, "r") as zf:
            zf.extractall(extracted)

        files = {
            "conpty.dll": extracted / "runtimes" / "win-x64" / "native" / "conpty.dll",
            "OpenConsole.exe": extracted / "build" / "native" / "runtimes" / "x64" / "OpenConsole.exe",
        }
        for name, src in files.items():
            if not src.is_file():
                raise DevError(f"{name} missing in NuGet package {version}")
            verify_authenticode_signature(src, expected_subject_prefix="CN=Microsoft Corporation,")

        target.mkdir(parents=True, exist_ok=True)
        for name, src in files.items():
            shutil.copy2(src, target / name)

        print(f"Package {version}  sha256 {sha256_file(nupkg).upper()}")
        for name in files:
            print(f"{name}  sha256 {sha256_file(target / name).upper()}")
        print("Record the version and hashes in docs/legal/conpty.md.")
        return 0
    finally:
        remove_tree(work)


def _update_ghostty_windows(
    ctx: DevContext,
    *,
    commit: str,
    zig_exe: str,
    source: str = "",
    llvm_bin: str = r"C:\Program Files\LLVM\bin",
) -> int:
    llvm = Path(llvm_bin)
    for tool in ("llvm-ar.exe", "llvm-strip.exe", "llvm-objcopy.exe"):
        if not (llvm / tool).is_file():
            raise DevError(f"{tool} not found in {llvm}.")

    target = ctx.root / "src" / "terminal" / "vendor" / "libghostty-vt"
    work = ctx.dev_dir("tmp", f"libghostty-{uuid.uuid4().hex}")
    try:
        src_dir = Path(source) if source else (work / "ghostty")
        if not source:
            run_cmd(["git", "clone", "--quiet", "--filter=blob:none", "https://github.com/ghostty-org/ghostty", str(src_dir)])
        run_cmd(["git", "-C", str(src_dir), "-c", "advice.detachedHead=false", "checkout", "--quiet", commit])
        head = run_cmd(["git", "-C", str(src_dir), "rev-parse", "HEAD"], capture=True).stdout.strip()

        env = dict(os.environ)
        env["ZIG_GLOBAL_CACHE_DIR"] = str(ctx.dev_dir("tools", "zig-cache", "global"))
        env["ZIG_LOCAL_CACHE_DIR"] = str(ctx.dev_dir("tools", "zig-cache", "local"))
        out = work / "out"
        run_cmd(
            [zig_exe, "build", "-Demit-lib-vt", "-Dtarget=x86_64-windows-gnu", "-Doptimize=ReleaseFast", "--prefix", str(out)],
            cwd=src_dir,
            env=env,
        )

        lib_path = out / "lib" / "ghostty-vt-static.lib"
        run_cmd([str(llvm / "llvm-strip.exe"), "--strip-debug", str(lib_path)])
        run_cmd([str(llvm / "llvm-objcopy.exe"), "--remove-section=.drectve", str(lib_path)])

        llvm_ar = str(llvm / "llvm-ar.exe")
        raw_members = run_cmd([llvm_ar, "t", str(lib_path)], capture=True).stdout.splitlines()
        member_names = [os.path.basename(m.strip()) for m in raw_members if m.strip()]
        if len(set(member_names)) != len(member_names):
            raise DevError("Archive member names are not unique once directories are dropped.")
        member_dir = work / "members"
        member_dir.mkdir(parents=True, exist_ok=True)
        repacked = work / "libghostty-vt.a"
        run_cmd([llvm_ar, "x", str(lib_path)], cwd=member_dir)
        run_cmd([llvm_ar, "rcsD", str(repacked), *member_names], cwd=member_dir)

        for part in ("include", "lib"):
            remove_tree(target / part)
        (target / "lib").mkdir(parents=True, exist_ok=True)
        shutil.copytree(out / "include", target / "include")
        shutil.copy2(repacked, target / "lib" / "libghostty-vt.a")
        shutil.copy2(src_dir / "LICENSE", target / "LICENSE")

        zig_ver = run_cmd([zig_exe, "version"], capture=True).stdout.strip()
        print(f"Commit {head}")
        print(f"libghostty-vt.a  sha256 {sha256_file(target / 'lib' / 'libghostty-vt.a').upper()}")
        print(f"Zig {zig_ver}")
        print("Record the commit, Zig version and hash in docs/legal/libghostty-vt.md.")
        return 0
    finally:
        remove_tree(work)


def _manage_shell_cert(ctx: DevContext, *, backup_dir: str, publish: bool, replace: bool) -> int:
    if sys.platform != "win32":
        raise DevError("`vendor cert` requires Windows (CurrentUser\\My certificate store).")
    backup = Path(backup_dir).resolve()
    root = ctx.root.resolve()
    try:
        backup.relative_to(root)
        raise DevError(
            f"Backup dir must be outside the checkout ({root}): private keys must never live in the repo."
        )
    except ValueError:
        pass

    backup.mkdir(parents=True, exist_ok=True)
    pfx = backup / "SpanTui-shell-signing.pfx"
    cer = backup / "SpanTui-shell-signing.cer"
    pw_file = backup / "SpanTui-shell-signing-password.txt"
    password = base64.b64encode(secrets.token_bytes(24)).decode("ascii")

    cutoff = datetime.now(timezone.utc) + timedelta(days=30)
    existing = [
        c
        for c in list_current_user_my_certs()
        if c.friendly_name == SHELL_CERT_FRIENDLY_NAME
        and c.subject == SHELL_CERT_SUBJECT
        and c.code_signing
        and c.has_private_key
        and c.not_after_utc > cutoff
    ]
    if len(existing) > 1:
        raise DevError(
            f"Multiple usable '{SHELL_CERT_FRIENDLY_NAME}' certificates exist; remove stale duplicate first."
        )

    cert: Optional[WindowsCertificate] = None
    pfx_bytes: Optional[bytes] = None
    if len(existing) == 1:
        cert = existing[0]
        try:
            pfx_bytes = export_pfx_bytes(cert.thumbprint, password)
        except PermissionError as exc:
            if not replace:
                raise DevError(
                    f"Certificate {cert.thumbprint} key is not exportable; re-run with --replace."
                ) from exc
            delete_cert_from_current_user_my(cert.thumbprint)
            cert = None

    if cert is None:
        work = ctx.dev_dir("tmp", f"cert-{uuid.uuid4().hex}")
        try:
            cert = create_self_signed_shell_cert(work)
        finally:
            remove_tree(work)
        pfx_bytes = export_pfx_bytes(cert.thumbprint, password)

    assert pfx_bytes is not None
    pfx.write_bytes(pfx_bytes)
    cer.write_bytes(cert.der_bytes)
    pw_file.write_text(password + "\n", encoding="ascii")
    thumbprint = cert.thumbprint
    print(f"Certificate {thumbprint} backed up to {backup}: {pfx.name}, {pw_file.name}, {cer.name}")

    if not publish:
        return 0

    if not shutil.which("gh"):
        raise DevError("The GitHub CLI (gh) is required to publish secrets.")
    origin = git(ctx.root, "remote", "get-url", "origin").stdout.strip()
    m = re.search(r"github\.com[:/]([^/]+/[^/]+?)(?:\.git)?/?$", origin)
    if not m:
        raise DevError(f"origin is not a GitHub repository: {origin}")
    repo = m.group(1)

    def _gh_stdin(stdin_text: str, *gh_args: str) -> str:
        proc = subprocess.run(
            ["gh", *gh_args],
            input=stdin_text,
            text=True,
            encoding="utf-8",
            capture_output=True,
        )
        if proc.returncode != 0:
            raise DevError(f"gh {' '.join(gh_args)} failed:\n{proc.stderr or proc.stdout}")
        return proc.stdout

    _gh_stdin(
        '{"deployment_branch_policy":{"protected_branches":false,"custom_branch_policies":true}}',
        "api",
        "--method",
        "PUT",
        f"repos/{repo}/environments/release",
        "--input",
        "-",
    )
    policies_out = run_cmd(
        ["gh", "api", f"repos/{repo}/environments/release/deployment-branch-policies", "--jq", ".branch_policies[].name"],
        capture=True,
    ).stdout
    policies = [line.strip() for line in policies_out.splitlines() if line.strip()]
    if "master" not in policies:
        run_cmd(
            [
                "gh",
                "api",
                "--method",
                "POST",
                f"repos/{repo}/environments/release/deployment-branch-policies",
                "-f",
                "name=master",
                "-f",
                "type=branch",
            ]
        )
    others = [p for p in policies if p != "master"]
    if others:
        raise DevError(f"Environment release also admits {', '.join(others)}; remove those policies first.")

    pfx_b64 = base64.b64encode(pfx.read_bytes()).decode("ascii")
    _gh_stdin(pfx_b64, "secret", "set", "SHELL_SIGNING_PFX", "--env", "release", "--repo", repo)
    _gh_stdin(password, "secret", "set", "SHELL_SIGNING_PFX_PASSWORD", "--env", "release", "--repo", repo)
    print(f"Environment release of {repo} admits master only and holds certificate {thumbprint}.")
    return 0


def run_vendor_command(
    ctx: DevContext,
    *,
    target: str,
    version: str = "",
    commit: str = "",
    zig: str = "",
    source: str = "",
    llvm_bin: str = r"C:\Program Files\LLVM\bin",
    out_dir: Optional[Path] = None,
    backup_dir: str = "",
    publish: bool = False,
    replace: bool = False,
) -> int:
    if target == "conpty":
        if not version:
            raise DevError("Usage: python dev.py vendor conpty --version <nuget-version>")
        return _update_conpty(ctx, version)
    if target == "ghostty":
        if not commit or not zig:
            raise DevError("Usage: python dev.py vendor ghostty --commit <sha> --zig <zig.exe>")
        return _update_ghostty_windows(ctx, commit=commit, zig_exe=zig, source=source, llvm_bin=llvm_bin)
    if target == "ghostty-macos":
        lib = build_macos_ghostty_vt(ctx, out_dir=out_dir)
        print(f"GHOSTTY_OK {lib}")
        return 0
    if target == "cert":
        if not backup_dir:
            raise DevError("Usage: python dev.py vendor cert --backup-dir <outside-repo-dir> [--publish] [--replace]")
        return _manage_shell_cert(ctx, backup_dir=backup_dir, publish=publish, replace=replace)
    if target == "fonts":
        run_cmd([sys.executable, str(ctx.root / "tools" / "fonts" / "make_span_fonts.py"), "--fetch"])
        return 0
    raise DevError(f"Unknown vendor target: {target} (conpty, ghostty, ghostty-macos, cert, fonts).")
