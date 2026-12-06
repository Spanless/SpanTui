"""Pluggable code/package signing strategies for Windows and macOS."""

from __future__ import annotations

import os
import re
import shutil
from abc import ABC, abstractmethod
from pathlib import Path
from typing import List, Optional, Sequence, Tuple

from devtool.context import DevContext, DevError, run_cmd
from devtool.platform.win_crypto import (
    WindowsCertificate,
    list_current_user_my_certs,
    select_shell_signing_cert,
)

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
    """Signs the Windows 11 shell identity MSIX using CurrentUser\\My CN=Span cert via CryptoAPI."""

    def __init__(self) -> None:
        self._signtool: Optional[Path] = None
        self._cert: Optional[WindowsCertificate] = None

    @property
    def name(self) -> str:
        return "self-signed-msix"

    @property
    def is_self_signed(self) -> bool:
        return self._cert.is_self_signed if self._cert is not None else True

    def validate_prerequisites(self, ctx: DevContext) -> None:
        sdk_bins = windows_sdk_bins()
        self._signtool = find_windows_tool("signtool.exe", [b / "signtool.exe" for b in sdk_bins])
        self._cert = select_shell_signing_cert(
            list_current_user_my_certs(),
            thumbprint=ctx.config.msix_cert_thumbprint,
        )

    def sign(self, target: Path, ctx: DevContext, **kwargs) -> Optional[Path]:
        if not self._signtool or not self._cert:
            self.validate_prerequisites(ctx)
        assert self._signtool is not None and self._cert is not None
        run_cmd([str(self._signtool), "sign", "/sha1", self._cert.thumbprint, "/fd", "SHA256", str(target)])
        cert_out: Optional[Path] = kwargs.get("cert_out")
        if cert_out is not None:
            cert_out.parent.mkdir(parents=True, exist_ok=True)
            cert_out.write_bytes(self._cert.der_bytes)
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
