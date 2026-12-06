"""Platform strategy factory."""

from __future__ import annotations

import sys

from devtool.context import DevError
from devtool.platform.base import PlatformStrategy


def detect_platform(override: str = "") -> PlatformStrategy:
    key = (override or sys.platform).lower()
    if key in ("win32", "windows", "win"):
        from devtool.platform.windows import WindowsStrategy

        return WindowsStrategy()
    if key in ("darwin", "macos", "mac"):
        from devtool.platform.macos import MacOSStrategy

        return MacOSStrategy()
    raise DevError(f"Unsupported build platform: {key} (SpanTui builds on Windows and macOS).")
