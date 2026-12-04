"""Configuration model, .env loader, and zero-config tuning defaults."""

from __future__ import annotations

import os
import re
from dataclasses import dataclass, field
from pathlib import Path
from typing import Dict, List, Mapping, Optional, Tuple

_ENV_LINE_RE = re.compile(r"^(?:export\s+)?([A-Za-z_][A-Za-z0-9_]*)\s*=\s*(.*)$")

VALID_BUILD_CONFIGS = ("Debug", "Release", "RelWithDebInfo", "MinSizeRel")
VALID_DEBUG_INFO = ("auto", "ON", "MINIMAL", "OFF")
VALID_QML_CACHEGEN = ("auto", "ON", "OFF")
VALID_SCCACHE_MODES = ("auto", "external", "off")
VALID_RUN_MODES = ("window", "headless")
VALID_SIGNING_MODES = ("auto", "self-signed", "ad-hoc", "none")


class ConfigError(RuntimeError):
    """Raised when .env syntax or configuration values are invalid."""


def parse_dotenv(path: Path) -> Dict[str, str]:
    values: Dict[str, str] = {}
    if not path.is_file():
        return values
    text = path.read_text(encoding="utf-8")
    for number, raw_line in enumerate(text.splitlines(), start=1):
        line = raw_line.strip()
        if not line or line.startswith("#"):
            continue
        match = _ENV_LINE_RE.match(line)
        if not match:
            raise ConfigError(f"{path}:{number}: expected KEY=VALUE")
        key, val = match.group(1), match.group(2).strip()
        if len(val) >= 2 and val[0] == val[-1] and val[0] in ("'", '"'):
            val = val[1:-1]
        values[key] = val
    return values


def _parse_bool(raw: str, name: str, default: bool) -> bool:
    text = raw.strip().lower()
    if not text:
        return default
    if text in ("1", "true", "on", "yes"):
        return True
    if text in ("0", "false", "off", "no"):
        return False
    raise ConfigError(f"{name}={raw!r} must be ON or OFF.")


def _parse_int(raw: str, name: str, default: int, minimum: int = 0) -> int:
    text = raw.strip()
    if not text or text.lower() == "auto":
        return default
    try:
        value = int(text)
    except ValueError as exc:
        raise ConfigError(f"{name}={raw!r} must be an integer.") from exc
    if value < minimum:
        raise ConfigError(f"{name}={value} must be >= {minimum}.")
    return value


def _parse_enum(raw: str, name: str, allowed: Tuple[str, ...], default: str) -> str:
    text = raw.strip()
    if not text:
        return default
    lowered = {item.lower(): item for item in allowed}
    key = text.lower()
    if key in lowered:
        return lowered[key]
    raise ConfigError(f"{name}={raw!r} must be one of: {', '.join(allowed)}.")


@dataclass(frozen=True)
class DevConfig:
    """Resolved settings (process env > checkout .env > main .env > zero-config defaults)."""

    env_files_loaded: Tuple[Path, ...] = field(default_factory=tuple)

    # Toolchain path overrides
    qt_sdk_root: str = ""
    qt_root: str = ""
    mingw_bin: str = ""
    cmake: str = ""
    ninja_dir: str = ""
    clang_format: str = ""
    libghostty_vt_library: str = ""
    zig: str = ""

    # Build & local debug tuning (defaults enable zero-dependency local speedups)
    default_config: str = "Debug"
    linker: str = "auto"
    linker_dir: str = ""
    debug_info: str = "auto"
    qml_cachegen: str = "auto"
    jobs: int = 0
    build_profile: bool = False
    icon_hash_skip: bool = True
    rcc_source_date: str = "946684800"

    # Compiler cache (sccache)
    sccache_mode: str = "auto"
    sccache_dir: str = ""
    sccache_size: str = "2G"

    # Workspace & output directories (empty -> kept inside checkout's target/ and .dev/)
    build_root: str = ""
    artifact_root: str = ""
    worktree_root: str = ""
    data_dir: str = ""

    # Run & test defaults
    run_mode: str = "window"
    smoke_seconds: int = 5
    test_timeout: int = 300

    # Packaging & signing
    signing_mode: str = "auto"
    iscc: str = ""
    msix_cert_thumbprint: str = ""

    # CI detection
    in_ci: bool = False

    def effective_debug_info(self, build_type: str, *, for_ci: bool = False) -> str:
        """Resolve ON | MINIMAL | OFF for the given build type."""
        if self.debug_info != "auto":
            return self.debug_info
        if for_ci or self.in_ci:
            return "OFF"
        if build_type in ("Release", "MinSizeRel"):
            return "OFF"
        return "MINIMAL"

    def effective_qml_cachegen(
        self, build_type: str, *, require_aot: bool = False
    ) -> bool:
        """Resolve whether qmlcachegen precompilation is enabled.

        Release/package/CI builds always enforce AOT compilation; local Debug
        defaults to OFF for rapid UI iteration unless explicitly enabled.
        """
        if require_aot or build_type in ("Release", "MinSizeRel"):
            return True
        if self.qml_cachegen == "ON":
            return True
        if self.qml_cachegen == "OFF":
            return False
        if self.in_ci:
            return True
        return build_type != "Debug"


def load_config(
    checkout_root: Path,
    main_root: Path,
    *,
    environ: Optional[Mapping[str, str]] = None,
    apply_to_env: bool = True,
) -> DevConfig:
    """Load merged configuration from process environment and .env files."""
    env_source: Mapping[str, str] = os.environ if environ is None else environ
    merged: Dict[str, str] = dict(env_source)

    candidates: List[Path] = [checkout_root / ".env"]
    if main_root != checkout_root:
        candidates.append(main_root / ".env")

    loaded_files: List[Path] = []
    for candidate in candidates:
        if not candidate.is_file():
            continue
        loaded_files.append(candidate)
        for key, value in parse_dotenv(candidate).items():
            if not merged.get(key):
                merged[key] = value
                if apply_to_env and not os.environ.get(key):
                    os.environ[key] = value

    def get(key: str, default: str = "") -> str:
        return merged.get(key, default).strip()

    retired_build_dir = get("SPANTUI_BUILD_DIR")
    if not get("SPANTUI_BUILD_ROOT") and retired_build_dir:
        raise ConfigError(
            "SPANTUI_BUILD_DIR is no longer read. Set SPANTUI_BUILD_ROOT instead "
            "(each checkout builds in <root>/main or <root>/wt-<id>), or remove it "
            "to build inside target/build."
        )

    linker_raw = get("SPANTUI_LINKER", "auto")
    linker = linker_raw.lower() if linker_raw.lower() in ("auto", "default", "none") else linker_raw
    if linker == "none":
        linker = "default"

    return DevConfig(
        env_files_loaded=tuple(loaded_files),
        qt_sdk_root=get("SPANTUI_QT_SDK_ROOT"),
        qt_root=get("SPANTUI_QT_ROOT"),
        mingw_bin=get("SPANTUI_MINGW_BIN"),
        cmake=get("SPANTUI_CMAKE"),
        ninja_dir=get("SPANTUI_NINJA_DIR"),
        clang_format=get("SPANTUI_CLANG_FORMAT"),
        libghostty_vt_library=get("SPANTUI_LIBGHOSTTY_VT_LIBRARY"),
        zig=get("SPANTUI_ZIG"),
        default_config=_parse_enum(
            get("SPANTUI_DEFAULT_CONFIG"), "SPANTUI_DEFAULT_CONFIG", VALID_BUILD_CONFIGS, "Debug"
        ),
        linker=linker,
        linker_dir=get("SPANTUI_LINKER_DIR"),
        debug_info=_parse_enum(
            get("SPANTUI_DEBUG_INFO"), "SPANTUI_DEBUG_INFO", VALID_DEBUG_INFO, "auto"
        ),
        qml_cachegen=_parse_enum(
            get("SPANTUI_QML_CACHEGEN"), "SPANTUI_QML_CACHEGEN", VALID_QML_CACHEGEN, "auto"
        ),
        jobs=_parse_int(get("SPANTUI_JOBS"), "SPANTUI_JOBS", default=0, minimum=0),
        build_profile=_parse_bool(get("SPANTUI_BUILD_PROFILE"), "SPANTUI_BUILD_PROFILE", False),
        icon_hash_skip=_parse_bool(get("SPANTUI_ICON_HASH_SKIP"), "SPANTUI_ICON_HASH_SKIP", True),
        rcc_source_date=get("QT_RCC_SOURCE_DATE_OVERRIDE", "946684800") or "946684800",
        sccache_mode=_parse_enum(
            get("SPANTUI_SCCACHE"), "SPANTUI_SCCACHE", VALID_SCCACHE_MODES, "auto"
        ),
        sccache_dir=get("SPANTUI_SCCACHE_DIR"),
        sccache_size=get("SPANTUI_SCCACHE_SIZE", "2G") or "2G",
        build_root=get("SPANTUI_BUILD_ROOT"),
        artifact_root=get("SPANTUI_ARTIFACT_ROOT"),
        worktree_root=get("SPANTUI_WORKTREE_ROOT"),
        data_dir=get("SPANTUI_DATA_DIR"),
        run_mode=_parse_enum(get("SPANTUI_RUN_MODE"), "SPANTUI_RUN_MODE", VALID_RUN_MODES, "window"),
        smoke_seconds=_parse_int(get("SPANTUI_SMOKE_SECONDS"), "SPANTUI_SMOKE_SECONDS", default=5, minimum=1),
        test_timeout=_parse_int(get("SPANTUI_TEST_TIMEOUT"), "SPANTUI_TEST_TIMEOUT", default=300, minimum=10),
        signing_mode=_parse_enum(
            get("SPANTUI_SIGNING_MODE"), "SPANTUI_SIGNING_MODE", VALID_SIGNING_MODES, "auto"
        ),
        iscc=get("SPANTUI_ISCC"),
        msix_cert_thumbprint=get("SPANTUI_MSIX_CERT_THUMBPRINT").replace(" ", "").upper(),
        in_ci=get("GITHUB_ACTIONS").lower() == "true" or get("CI").lower() == "true",
    )
