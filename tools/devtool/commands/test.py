"""Unified CTest builder & runner (`python dev.py test`)."""

from __future__ import annotations

import json
import os
import re
import shutil
from pathlib import Path
from typing import Dict, List, Sequence

from devtool.cmake_ops import configure_build_tree, run_cmake_build
from devtool.context import DevContext, DevError, remove_tree, run_cmd, timed_step
from devtool.platform.base import PlatformStrategy

_ENV_DIR_RE = re.compile(r"^(TEMP|TMP|APPDATA|LOCALAPPDATA|TMPDIR|HOME)=set:(.+)$")
_ENV_MOD_RE = re.compile(r"^([^=]+)=([a-z_]+):(.*)$")


def _extract_test_properties(test_entry: dict) -> Dict[str, object]:
    props: Dict[str, object] = {}
    for prop in test_entry.get("properties") or []:
        name = prop.get("name")
        if name:
            props[name] = prop.get("value")
    return props


def _resolve_test_target(test_entry: dict, build_dir: Path, app_name: str) -> str:
    cmd = test_entry.get("command") or []
    if not cmd:
        return str(test_entry.get("name") or "")
    image = Path(cmd[0]).resolve()
    broot = build_dir.resolve()
    try:
        rel = image.relative_to(broot)
    except ValueError:
        return ""
    if len(rel.parts) == 1:
        stem = image.stem
        return "SpanTui" if stem.lower() == app_name.lower() else stem
    # macOS .app bundle: <build>/SpanTui-test.app/Contents/MacOS/SpanTui-test
    if len(rel.parts) >= 4 and rel.parts[0].lower() == f"{app_name.lower()}.app":
        return "SpanTui"
    return ""


def _apply_env_modifications(env: Dict[str, str], entries: Sequence[str]) -> Dict[str, str]:
    updated = dict(env)
    for entry in entries:
        m = _ENV_MOD_RE.match(entry)
        if not m:
            raise DevError(f"Unsupported CTest ENVIRONMENT_MODIFICATION entry: {entry}")
        name, op, val = m.group(1), m.group(2), m.group(3)
        current = updated.get(name, "")
        if op == "set":
            updated[name] = val
        elif op == "unset":
            updated.pop(name, None)
        elif op == "path_list_prepend":
            updated[name] = f"{val}{os.pathsep}{current}" if current else val
        elif op == "path_list_append":
            updated[name] = f"{current}{os.pathsep}{val}" if current else val
        else:
            raise DevError(f"Unsupported CTest environment operation: {op}")
    return updated


def _run_coverage_report(
    ctx: DevContext,
    gcov_exe: Path,
    build_dir: Path,
    gcovr: Path,
) -> None:
    report = build_dir / "report"
    remove_tree(report)
    report.mkdir(parents=True, exist_ok=True)
    summary_path = report / "summary.json"
    gcov = gcov_exe.as_posix()

    with timed_step("Coverage report"):
        run_cmd(
            [
                str(gcovr),
                "--root",
                str(ctx.root),
                "--object-directory",
                str(build_dir),
                "--gcov-executable",
                gcov,
                "--filter",
                "src/",
                "--exclude",
                "src/terminal/vendor/",
                "--exclude-throw-branches",
                "--exclude-unreachable-branches",
                "--gcov-ignore-errors",
                "all",
                "-j",
                "--json-summary",
                str(summary_path),
                "--html-nested",
                str(report / "index.html"),
            ],
            cwd=ctx.root,
            check=True,
        )

    data = json.loads(summary_path.read_text(encoding="utf-8"))
    layers: Dict[str, List[int]] = {}
    for item in data.get("files", []):
        rel = str(item["filename"]).replace("\\", "/")
        if rel.startswith("src/application/runtime/"):
            layer = "application/runtime"
        else:
            m = re.match(r"^src/([^/]+)/", rel)
            layer = m.group(1) if m else "main"
        totals = layers.setdefault(layer, [0, 0, 0, 0, 0, 0])
        totals[0] += int(item["line_covered"])
        totals[1] += int(item["line_total"])
        totals[2] += int(item["branch_covered"])
        totals[3] += int(item["branch_total"])
        totals[4] += int(item["function_covered"])
        totals[5] += int(item["function_total"])

    def _pct(cov: int, tot: int) -> str:
        return f"{100.0 * cov / tot:6.1f}%" if tot > 0 else "     -"

    grand = [0, 0, 0, 0, 0, 0]
    rows = [f"{'layer':<22} {'lines':>8} {'':>7} {'branches':>8} {'':>7} {'functions':>8}"]
    for name in sorted(layers):
        t = layers[name]
        for k in range(6):
            grand[k] += t[k]
        rows.append(
            f"{name:<22} {_pct(t[0], t[1])} {t[1]:>7} {_pct(t[2], t[3])} {t[3]:>7} {_pct(t[4], t[5])}"
        )
    rows.append(
        f"{'total':<22} {_pct(grand[0], grand[1])} {grand[1]:>7} {_pct(grand[2], grand[3])} {grand[3]:>7} {_pct(grand[4], grand[5])}"
    )
    (report / "layers.txt").write_text("\n".join(rows) + "\n", encoding="utf-8")
    for row in rows:
        print(row)
    print(f"Coverage report: {report / 'index.html'}")


def run_test_command(
    ctx: DevContext,
    platform: PlatformStrategy,
    *,
    regex: str = "",
    label: str = "",
    functions: Sequence[str] = (),
    repeat: int = 1,
    configuration: str = "",
    jobs: int = 0,
    reconfigure: bool = False,
    build_only: bool = False,
    list_only: bool = False,
    coverage: bool = False,
    for_ci: bool = False,
) -> int:
    build_type = configuration or ctx.config.default_config
    build_dir = ctx.build_dir(subdir="coverage" if coverage else "")
    extra_args = ("-DSPANTUI_COVERAGE=ON",) if coverage else ()
    app_name = "SpanTui-test"
    effective_jobs = ctx.default_jobs(jobs)

    toolchain = platform.resolve_toolchain(ctx)
    env = platform.build_env(ctx, toolchain)

    gcovr_path: Path | None = None
    if coverage:
        local_gcovr = platform.venv_bin_dir(ctx.root / ".dev" / "tools" / "gcovr") / platform.exe_name("gcovr")
        if local_gcovr.is_file():
            gcovr_path = local_gcovr
        elif found := shutil.which("gcovr"):
            gcovr_path = Path(found)
        if gcovr_path is None:
            raise DevError(
                "gcovr not found. Install it once: python -m venv .dev/tools/gcovr && "
                ".dev/tools/gcovr/.../pip install gcovr"
            )

    configure_build_tree(
        ctx,
        platform,
        toolchain,
        env,
        build_dir=build_dir,
        build_type=build_type,
        for_ci=for_ci,
        extra_args=extra_args,
        force=reconfigure,
    )
    run_cmake_build(toolchain, build_dir, env, targets=("build.ninja",), jobs=effective_jobs)

    selector: List[str] = ["-R", regex] if (regex and not label) else []
    ctest_json = run_cmd(
        [str(toolchain.ctest), "--test-dir", str(build_dir), "-N", "--show-only=json-v1", *selector],
        env=env,
        capture=True,
    ).stdout
    model = json.loads(ctest_json)
    tests = list(model.get("tests") or [])

    if label:
        # Union of --label and -R (CTest -L + -R would intersect).
        compiled = re.compile(regex) if regex else None
        filtered = []
        for entry in tests:
            props = _extract_test_properties(entry)
            labels = props.get("LABELS") or []
            if label in labels or (compiled and compiled.search(entry["name"])):
                filtered.append(entry)
        tests = filtered
        if tests:
            escaped = "|".join(re.escape(t["name"]) for t in tests)
            selector = ["-R", f"^({escaped})$"]

    if not tests:
        desc = " or ".join(p for p in (f"label {label}" if label else "", regex) if p) or "<all>"
        raise DevError(f"No CTest entries match {desc}.")

    targets: List[str] = []
    for entry in tests:
        target = _resolve_test_target(entry, build_dir, app_name)
        if target and target not in targets:
            targets.append(target)
        if list_only:
            shown = target or "(script, no build)"
            print(f"  {entry['name']:<44} {shown}")
    if list_only:
        return 0

    help_out = run_cmd([str(toolchain.cmake), "--build", str(build_dir), "--target", "help"], env=env, capture=True).stdout
    known_targets = {line.split(":", 1)[0].strip() for line in help_out.splitlines() if ": " in line}
    unknown = [t for t in targets if t not in known_targets]
    if unknown:
        for t in unknown:
            targets.remove(t)
        if "all" not in targets:
            targets.append("all")

    function_image: Path | None = None
    function_env_mods: List[str] = []
    if functions:
        if len(tests) != 1:
            raise DevError(f"--function needs -R to select exactly one test; '{regex}' selects {len(tests)}.")
        only_test = tests[0]
        cmd = only_test.get("command") or []
        if len(cmd) > 1:
            raise DevError(f"--function cannot be combined with test '{only_test['name']}', which passes its own arguments.")
        function_image = Path(cmd[0]) if cmd else platform.test_executable(build_dir, only_test["name"])
        props = _extract_test_properties(only_test)
        function_env_mods = list(props.get("ENVIRONMENT_MODIFICATION") or [])

    if targets:
        if "SpanTui" in targets:
            platform.stop_running_image(platform.app_executable(build_dir, app_name))
            platform.before_app_build(ctx, toolchain, build_dir, env, jobs=effective_jobs)
        with timed_step(f"Build {len(targets)} test target(s)"):
            run_cmake_build(toolchain, build_dir, env, targets=targets, jobs=effective_jobs)

    if build_only:
        print("TEST_BUILD_OK")
        return 0

    # Reset per-test isolated scratch dirs under .dev/tmp/tests/
    tmp_tests = ctx.dev_dir("tmp", "tests")
    for child in list(tmp_tests.iterdir()):
        remove_tree(child)
    for entry in tests:
        props = _extract_test_properties(entry)
        for mod in props.get("ENVIRONMENT_MODIFICATION") or []:
            m = _ENV_DIR_RE.match(str(mod))
            if m:
                Path(m.group(2)).mkdir(parents=True, exist_ok=True)

    if coverage:
        for gcda in build_dir.rglob("*.gcda"):
            gcda.unlink(missing_ok=True)

    test_exit = 0
    if function_image is not None:
        run_env = _apply_env_modifications(env, function_env_mods)
        with timed_step(f"Run {', '.join(functions)} x{repeat}"):
            for idx in range(1, repeat + 1):
                if repeat > 1:
                    print(f"-- run {idx} of {repeat}")
                proc = run_cmd([str(function_image), *functions], cwd=build_dir, env=run_env, check=False)
                test_exit = proc.returncode
                if test_exit != 0:
                    break
    else:
        ctest_args = [
            str(toolchain.ctest),
            "--test-dir",
            str(build_dir),
            "--output-on-failure",
            "--parallel",
            str(effective_jobs),
            "--timeout",
            str(ctx.config.test_timeout),
            *selector,
        ]
        if repeat > 1:
            ctest_args.extend(["--repeat", f"until-fail:{repeat}"])
        with timed_step(f"Run {len(tests)} test(s)"):
            proc = run_cmd(ctest_args, env=env, check=False)
            test_exit = proc.returncode

    if coverage and gcovr_path is not None:
        _run_coverage_report(ctx, platform.gcov_path(toolchain), build_dir, gcovr_path)

    if test_exit != 0:
        print("TEST_FAIL")
        return test_exit
    print("TEST_OK")
    return 0
