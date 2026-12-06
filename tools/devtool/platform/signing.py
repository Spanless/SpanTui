"""Pluggable code/package signing strategies for Windows and macOS."""

from __future__ import annotations

import json
import os
import re
import shutil
from abc import ABC, abstractmethod
from pathlib import Path
from typing import List, Optional, Sequence, Tuple

from devtool.context import DevContext, DevError, ps_single_quote, run_cmd, run_windows_powershell

_SDK_VER_RE = re.compile(r"^\d+(\.\d+){3}$")


def _parse_ver(text: str) -> Tuple[int, ...]:
    return tuple(int(p) for p in text.split("."))


def windows_sdk_bins() -> List[Path]:
    pf86 = os.environ.get("ProgramFiles(x86)") or r"C:\Program Files (x86)"
    kits_bin = Path(pf86) / "Windows Kits" / "10" / "bin"
    if not kits_bin.is_dir():
        return []
    versions = [d for d in kits_bin.iterdir() if d.is_dir() and _SDK_VER_RE.match(d.name)]
    versions.sort(key=lambda d: _parse_ver(d.name), reverse=True)
    return [d / "x64" for d in versions]


def find_windows_tool(name: str, candidates: Sequence[Optional[Path]]) -> Path:
    for candidate in candidates:
        if candidate and candidate.is_file():
            return candidate.resolve()
    found = shutil.which(name)
    if found:
        return Path(found).resolve()
    raise DevError(
        f"{name} was not found; see docs/dev.md, or use `python dev.py package --quick` (portable only)."
    )


class SigningStrategy(ABC):
    """Pluggable signing backend (self-signed MSIX, macOS ad-hoc, future CA/SignPath)."""

    @property
    @abstractmethod
    def name(self) -> str:
        ...

    @property
    def is_self_signed(self) -> bool:
        return True

    def validate_prerequisites(self, ctx: DevContext) -> None:
        return None

    @abstractmethod
    def sign(self, target: Path, ctx: DevContext, **kwargs) -> Optional[Path]:
        """Sign target; optionally return an exported public certificate path."""


class NoSigning(SigningStrategy):
    @property
    def name(self) -> str:
        return "none"

    @property
    def is_self_signed(self) -> bool:
        return False

    def sign(self, target: Path, ctx: DevContext, **kwargs) -> Optional[Path]:
        return None


class SelfSignedMsixSigning(SigningStrategy):
    """Signs the Windows 11 shell identity MSIX using Cert:\\CurrentUser\\My CN=Span cert."""

    def __init__(self) -> None:
        self._signtool: Optional[Path] = None
        self._thumbprint: str = ""
        self._self_signed: bool = True

    @property
    def name(self) -> str:
        return "self-signed-msix"

    @property
    def is_self_signed(self) -> bool:
        return self._self_signed

    def validate_prerequisites(self, ctx: DevContext) -> None:
        sdk_bins = windows_sdk_bins()
        self._signtool = find_windows_tool("signtool.exe", [b / "signtool.exe" for b in sdk_bins])
        thumbprint = ctx.config.msix_cert_thumbprint
        ps_filter = (
            f"$_.Thumbprint -eq {ps_single_quote(thumbprint)}"
            if thumbprint
            else "$_.FriendlyName -eq 'SpanTui Shell Identity Signing'"
        )
        script = (
            "$certs = @(Get-ChildItem Cert:\\CurrentUser\\My -CodeSigningCert | Where-Object { "
            f"$_.Subject -eq 'CN=Span' -and $_.HasPrivateKey -and $_.NotAfter -gt [DateTime]::Now.AddDays(30) -and ({ps_filter}) "
            "}); "
            "if ($certs.Count -ne 1) { "
            "[Console]::Error.WriteLine(('Matched ' + $certs.Count + ' certificate(s) in Cert:\\CurrentUser\\My.')); "
            "exit 2 }; "
            "$c = $certs[0]; "
            "[pscustomobject]@{ thumbprint = $c.Thumbprint; selfSigned = ($c.Subject -eq $c.Issuer) } | ConvertTo-Json -Compress"
        )
        proc = run_windows_powershell(script, check=False, capture=True)
        if proc.returncode != 0 or not proc.stdout.strip():
            detail = (proc.stderr or proc.stdout or "").strip()
            msg = (
                "Exactly one usable CN=Span code-signing certificate is required for the shell identity package. "
                "Run `python dev.py vendor cert --backup-dir <folder>` once, or set SPANTUI_MSIX_CERT_THUMBPRINT."
            )
            if detail:
                msg = f"{msg}\n{detail}"
            raise DevError(msg)
        info = json.loads(proc.stdout.strip())
        self._thumbprint = str(info["thumbprint"])
        self._self_signed = bool(info["selfSigned"])

    def sign(self, target: Path, ctx: DevContext, **kwargs) -> Optional[Path]:
        if not self._signtool or not self._thumbprint:
            self.validate_prerequisites(ctx)
        assert self._signtool is not None
        run_cmd([str(self._signtool), "sign", "/sha1", self._thumbprint, "/fd", "SHA256", str(target)])
        cert_out: Optional[Path] = kwargs.get("cert_out")
        if cert_out is not None:
            script = (
                f"$c = Get-Item -LiteralPath {ps_single_quote(f'Cert:\\CurrentUser\\My\\{self._thumbprint}')}; "
                f"Export-Certificate -Cert $c -FilePath {ps_single_quote(cert_out)} -Force | Out-Null"
            )
            run_windows_powershell(script)
        return cert_out


class AdHocSigning(SigningStrategy):
    """Signs a macOS .app bundle with ad-hoc identity (not notarized)."""

    @property
    def name(self) -> str:
        return "ad-hoc"

    def sign(self, target: Path, ctx: DevContext, **kwargs) -> Optional[Path]:
        run_cmd(["codesign", "--force", "--deep", "--sign", "-", str(target)])
        run_cmd(["codesign", "--verify", "--deep", "--strict", str(target)])
        return None


def create_signer(platform_name: str, mode: str) -> SigningStrategy:
    if mode == "none":
        return NoSigning()
    if platform_name == "windows" and mode in ("auto", "self-signed"):
        return SelfSignedMsixSigning()
    if platform_name == "macos" and mode in ("auto", "ad-hoc"):
        return AdHocSigning()
    raise DevError(f"Unsupported signing mode {mode!r} for platform {platform_name!r}.")
