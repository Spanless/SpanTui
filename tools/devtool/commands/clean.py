"""Clean checkout-local scratch and dev runtime data (`python dev.py clean`)."""

from __future__ import annotations

from typing import Optional

from devtool.context import DevContext, DevError, remove_tree
from devtool.platform.base import PlatformStrategy


def run_clean_command(ctx: DevContext, platform: Optional[PlatformStrategy]) -> int:
    dev = ctx.root / ".dev"
    if not dev.exists():
        print("Nothing to clean: .dev/ does not exist.")
        print("CLEAN_OK")
        return 0

    if platform is not None:
        platform.stop_running_image(platform.app_executable(ctx.build_dir(), "SpanTui-test"))

    print(f"Removing {dev}")
    remove_tree(dev)
    if dev.exists():
        remaining = sum(1 for p in dev.rglob("*") if p.is_file())
        raise DevError(
            f"{remaining} file(s) under .dev/ are still in use; close the program holding them and re-run."
        )
    print("CLEAN_OK")
    return 0
