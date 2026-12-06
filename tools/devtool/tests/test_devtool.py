"""Unit tests for the unified SpanTui devtool package."""

from __future__ import annotations

import subprocess
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

from devtool.checks import RepoIndex
from devtool.checks.qml import run_qml_check
from devtool.checks.repo import run_repo_check
from devtool.cmake_ops import parse_ninja_log
from devtool.commands.ci import affected_test_regex, touches_packaging_paths
from devtool.config import ConfigError, load_config, parse_dotenv
from devtool.context import DevError, ps_single_quote, windows_powershell_env
from devtool.platform.macos_bundle import (
    compute_dependency_closure,
    dependency_bundle_name,
    filter_wanted_qml_modules,
    is_qml_subdir_wanted,
    is_system_dep,
    rewrite_dep_to_rpath,
)
from devtool.platform.signing import AdHocSigning, NoSigning, SelfSignedMsixSigning, create_signer


class ConfigTests(unittest.TestCase):
    def test_zero_config_defaults_enable_local_tuning(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            cfg = load_config(root, root, environ={}, apply_to_env=False)
            self.assertEqual(cfg.default_config, "Debug")
            self.assertEqual(cfg.linker, "auto")
            self.assertEqual(cfg.sccache_mode, "auto")
            self.assertEqual(cfg.effective_debug_info("Debug"), "MINIMAL")
            self.assertEqual(cfg.effective_debug_info("Release"), "OFF")
            self.assertEqual(cfg.effective_debug_info("Debug", for_ci=True), "OFF")
            self.assertFalse(cfg.effective_qml_cachegen("Debug"))
            self.assertTrue(cfg.effective_qml_cachegen("Release"))
            self.assertTrue(cfg.effective_qml_cachegen("Debug", require_aot=True))

    def test_ci_enforces_qml_cachegen_and_env_overrides_dotenv(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            main = Path(tmp) / "main"
            wt = Path(tmp) / "wt"
            main.mkdir()
            wt.mkdir()
            (main / ".env").write_text(
                "SPANTUI_JOBS=4\nSPANTUI_DEBUG_INFO=ON\nSPANTUI_QML_CACHEGEN=ON\n",
                encoding="utf-8",
            )
            (wt / ".env").write_text("SPANTUI_JOBS=8\n", encoding="utf-8")

            cfg = load_config(
                wt,
                main,
                environ={"SPANTUI_DEBUG_INFO": "OFF", "GITHUB_ACTIONS": "true"},
                apply_to_env=False,
            )
            self.assertEqual(cfg.jobs, 8)
            self.assertEqual(cfg.debug_info, "OFF")
            self.assertTrue(cfg.in_ci)
            self.assertTrue(cfg.effective_qml_cachegen("Debug"))

    def test_retired_build_dir_raises(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            with self.assertRaises(ConfigError):
                load_config(root, root, environ={"SPANTUI_BUILD_DIR": "D:/old"}, apply_to_env=False)

    def test_parse_dotenv_strips_quotes_and_rejects_malformed(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            env_file = Path(tmp) / ".env"
            env_file.write_text('# comment\nexport FOO="bar baz"\nPLAIN=123\n', encoding="utf-8")
            parsed = parse_dotenv(env_file)
            self.assertEqual(parsed, {"FOO": "bar baz", "PLAIN": "123"})

            bad = Path(tmp) / ".bad"
            bad.write_text("NOT A VALID LINE\n", encoding="utf-8")
            with self.assertRaises(ConfigError):
                parse_dotenv(bad)


class SigningFactoryTests(unittest.TestCase):
    def test_create_signer_selects_platform_strategy(self) -> None:
        self.assertIsInstance(create_signer("windows", "auto"), SelfSignedMsixSigning)
        self.assertIsInstance(create_signer("macos", "auto"), AdHocSigning)
        self.assertIsInstance(create_signer("windows", "none"), NoSigning)
        self.assertIsInstance(create_signer("macos", "none"), NoSigning)
        with self.assertRaises(DevError):
            create_signer("windows", "ad-hoc")

    def test_windows_powershell_env_strips_psmodulepath_case_insensitively(self) -> None:
        original = {
            "PATH": r"C:\Windows\System32",
            "PSModulePath": r"C:\Program Files\PowerShell\7\Modules",
            "PSMODULEPATH": r"C:\Program Files\PowerShell\7\Modules",
            "SPANTUI_MSIX_CERT_THUMBPRINT": "ABCD",
        }
        cleaned = windows_powershell_env(original)
        self.assertNotIn("PSModulePath", cleaned)
        self.assertNotIn("PSMODULEPATH", cleaned)
        self.assertEqual(cleaned["PATH"], original["PATH"])
        self.assertEqual(cleaned["SPANTUI_MSIX_CERT_THUMBPRINT"], "ABCD")
        self.assertIn("PSModulePath", original)

    def test_ps_single_quote_escapes_apostrophes(self) -> None:
        self.assertEqual(ps_single_quote("plain"), "'plain'")
        self.assertEqual(ps_single_quote(r"C:\O'Brien\cert.cer"), r"'C:\O''Brien\cert.cer'")

    def test_self_signed_msix_validates_and_surfaces_powershell_diagnostics(self) -> None:
        ctx = SimpleNamespace(config=SimpleNamespace(msix_cert_thumbprint="AABBCC"))
        signer = SelfSignedMsixSigning()
        ok_proc = subprocess.CompletedProcess(
            ["powershell.exe"], 0, stdout='{"thumbprint":"AABBCC","selfSigned":false}\n', stderr=""
        )
        with (
            mock.patch("devtool.platform.signing.find_windows_tool", return_value=Path("signtool.exe")),
            mock.patch("devtool.platform.signing.run_windows_powershell", return_value=ok_proc) as run_ps,
        ):
            signer.validate_prerequisites(ctx)  # type: ignore[arg-type]
        self.assertFalse(signer.is_self_signed)
        self.assertIn("$_.Thumbprint -eq 'AABBCC'", run_ps.call_args.args[0])

        fail_proc = subprocess.CompletedProcess(
            ["powershell.exe"], 2, stdout="", stderr="Matched 0 certificate(s) in Cert:\\CurrentUser\\My.\n"
        )
        with (
            mock.patch("devtool.platform.signing.find_windows_tool", return_value=Path("signtool.exe")),
            mock.patch("devtool.platform.signing.run_windows_powershell", return_value=fail_proc),
        ):
            with self.assertRaises(DevError) as raised:
                signer.validate_prerequisites(ctx)  # type: ignore[arg-type]
        self.assertIn("Matched 0 certificate(s)", str(raised.exception))


class CiRoutingTests(unittest.TestCase):
    def test_affected_test_routing_scopes_module_changes(self) -> None:
        regex = affected_test_regex(["src/documents/text_buffer.cpp", "src/git/git_diff_store.cpp"])
        self.assertIsNotNone(regex)
        assert regex is not None
        self.assertIn("^documents_unit_tests$", regex)
        self.assertIn("^git_unit_test$", regex)
        self.assertNotIn("terminal_unit_test", regex)

    def test_foundation_or_tool_changes_trigger_full_suite(self) -> None:
        self.assertIsNone(affected_test_regex(["src/core/product_paths.cpp"]))
        self.assertIsNone(affected_test_regex(["src/graphics/glyph_atlas.cpp"]))
        self.assertIsNone(affected_test_regex(["shaders/glyph_quad.frag"]))
        self.assertIsNone(affected_test_regex(["CMakeLists.txt"]))
        self.assertIsNone(affected_test_regex(["tools/devtool/cli.py"]))

    def test_packaging_path_detection(self) -> None:
        self.assertFalse(touches_packaging_paths(["src/workspace/layout_tree.cpp", "docs/architecture.md"]))
        self.assertTrue(touches_packaging_paths(["installer/SpanTui.iss"]))
        self.assertTrue(touches_packaging_paths(["CMakeLists.txt"]))
        self.assertTrue(touches_packaging_paths(["tools/devtool/platform/macos_bundle.py"]))


class NinjaProfileTests(unittest.TestCase):
    def test_parse_ninja_log_keeps_latest_entry_per_output(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / ".ninja_log"
            log.write_text(
                "# ninja log v5\n"
                "0\t72000\t0\tSpanTui-test.exe\toldhash\n"
                "0\t1200\t0\tSpanTui-test.exe\tnewhash\n"
                "0\t5000\t0\tCMakeFiles/SpanTui.dir/qmlcache/Main_qml.cpp.obj\thash1\n"
                "0\t1000\t0\tSpanTui_autogen/mocs_compilation.cpp\thash3\n"
                "0\t1000\t0\tSpanTui_autogen/moc_foo.cpp\thash3\n",
                encoding="utf-8",
            )
            summary, slowest = parse_ninja_log(log)
            by_kind = {kind: (count, round(sec, 1)) for kind, count, sec in summary}
            self.assertEqual(by_kind["link"], (1, 1.2))
            self.assertEqual(by_kind["compile (QML)"], (1, 5.0))
            self.assertEqual(by_kind["moc"], (1, 1.0))
            self.assertEqual(slowest[0][1], "compile (QML)")


class MacosDeployLogicTests(unittest.TestCase):
    def test_filter_qml_modules_drops_unused_styles_and_virtual_keyboard(self) -> None:
        entries = [
            {"type": "module", "relativePath": "QtQuick"},
            {"type": "module", "relativePath": "QtQuick/Controls/Basic"},
            {"type": "module", "relativePath": "QtQuick/Controls/Material"},
            {"type": "module", "relativePath": "QtQuick/NativeStyle"},
            {"type": "module", "relativePath": "QtQuick/VirtualKeyboard"},
            {"type": "javascript", "relativePath": "QtQuick/ignored"},
        ]
        wanted = filter_wanted_qml_modules(entries)
        self.assertEqual(wanted, {"QtQuick", "QtQuick/Controls/Basic"})
        self.assertTrue(is_qml_subdir_wanted("QtQuick/Controls", wanted))
        self.assertFalse(is_qml_subdir_wanted("QtQuick/Controls/Material", wanted))
        self.assertFalse(is_qml_subdir_wanted("QtQuick/Particles", wanted))

    def test_rewrite_dep_to_rpath_handles_absolute_and_loader_path(self) -> None:
        self.assertIsNone(rewrite_dep_to_rpath("/usr/lib/libSystem.B.dylib"))
        self.assertIsNone(rewrite_dep_to_rpath("@rpath/QtCore.framework/Versions/A/QtCore"))
        self.assertEqual(
            rewrite_dep_to_rpath("/opt/homebrew/opt/qt/lib/QtCore.framework/Versions/A/QtCore"),
            "@rpath/QtCore.framework/Versions/A/QtCore",
        )
        self.assertEqual(
            rewrite_dep_to_rpath("@loader_path/../../lib/QtGui.framework/Versions/A/QtGui"),
            "@rpath/QtGui.framework/Versions/A/QtGui",
        )
        self.assertEqual(
            rewrite_dep_to_rpath("/opt/homebrew/opt/pcre2/lib/libpcre2-16.0.dylib"),
            "@rpath/libpcre2-16.0.dylib",
        )

    def test_dependency_closure_resolves_transitive_frameworks_and_skips_system(self) -> None:
        graph = {
            "SpanTui": [
                "/usr/lib/libSystem.B.dylib",
                "/System/Library/Frameworks/Cocoa.framework/Versions/A/Cocoa",
                "@rpath/QtQuick.framework/Versions/A/QtQuick",
            ],
            "QtQuick.framework": [
                "@rpath/QtQml.framework/Versions/A/QtQml",
                "@rpath/QtGui.framework/Versions/A/QtGui",
            ],
            "QtQml.framework": ["@rpath/QtCore.framework/Versions/A/QtCore"],
            "QtGui.framework": ["@rpath/QtCore.framework/Versions/A/QtCore"],
            "QtCore.framework": ["/opt/homebrew/lib/libpcre2-16.0.dylib"],
            "libpcre2-16.0.dylib": ["/usr/lib/libSystem.B.dylib"],
        }
        self.assertTrue(is_system_dep("/usr/lib/libSystem.B.dylib"))
        self.assertEqual(dependency_bundle_name("@rpath/QtCore.framework/Versions/A/QtCore"), "QtCore.framework")
        closure = compute_dependency_closure(["SpanTui"], lambda node: graph.get(node, []))
        self.assertEqual(
            closure,
            {"QtQuick.framework", "QtQml.framework", "QtGui.framework", "QtCore.framework", "libpcre2-16.0.dylib"},
        )


class ChecksFixtureTests(unittest.TestCase):
    def test_qml_check_enforces_hard_architecture_rules_and_icons(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            qml_dir = root / "qml" / "components" / "business"
            qml_dir.mkdir(parents=True)
            icons_dir = root / "assets" / "icons"
            icons_dir.mkdir(parents=True)
            (icons_dir / "ok-icon.svg").write_text(
                '<svg xmlns="http://www.w3.org/2000/svg"><path d="M0 0 L1 1"/></svg>\n',
                encoding="utf-8",
            )
            (qml_dir / "Sample.qml").write_text(
                "import QtQuick\n"
                "Item {\n"
                "  spacing: 12\n"
                '  color: "#ff0000" // style-ok: fixture\n'
                '  Text { text: "bad" }\n'
                '  iconName: "ok-icon"\n'
                '  icon: "missing-icon"\n'
                "}\n",
                encoding="utf-8",
            )
            res = run_qml_check(RepoIndex(root))
            self.assertFalse(res.ok)
            rules = [v.split("[", 1)[1].split("]", 1)[0] for v in res.violations]
            self.assertEqual(rules, ["raw-text", "icon-qml"])

    def test_repo_check_catches_comment_bloat_and_cmake_path_define(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "src").mkdir()
            (root / "src" / "bad.cpp").write_text(
                "// ---- banner\n"
                "// TODO remove\n"
                "int f() { return 1; }\n",
                encoding="utf-8",
            )
            (root / "CMakeLists.txt").write_text(
                'target_compile_definitions(foo PRIVATE ROOT="${CMAKE_SOURCE_DIR}")\n',
                encoding="utf-8",
            )
            index = RepoIndex(root)
            index._tracked = ["CMakeLists.txt", "src/bad.cpp"]
            index._tracked_symlinks = []
            index._untracked = []
            res = run_repo_check(index, changed_files=["CMakeLists.txt", "src/bad.cpp"])
            self.assertFalse(res.ok)
            rules = {v.split("[", 1)[1].split("]", 1)[0] for v in res.violations}
            self.assertTrue({"define", "comment-banner", "comment-marker"}.issubset(rules))


if __name__ == "__main__":
    unittest.main()
