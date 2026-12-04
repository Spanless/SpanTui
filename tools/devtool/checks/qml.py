"""QML architecture and icon asset gate (exemptions: // style-ok: <reason>)."""

from __future__ import annotations

import json
import re
import xml.etree.ElementTree as ET
from dataclasses import dataclass
from typing import Dict, List, Optional, Set, Tuple

from devtool.checks import CheckResult, RepoIndex, line_number_at

_EXEMPT_FILES = {"BoundaryGallery.qml", "Theme.qml"}
_MARKER_RE = re.compile(r"//\s*style-ok", re.IGNORECASE)
_QML_ICON_REF_RE = re.compile(r'(?:iconName|\bicon):\s*"([a-z0-9-]+)"')


@dataclass(frozen=True)
class QmlRule:
    name: str
    pattern: re.Pattern[str]
    message: str
    except_files: Tuple[str, ...] = ()
    scope: Optional[re.Pattern[str]] = None


_RULES: Tuple[QmlRule, ...] = (
    QmlRule(
        "raw-text",
        re.compile(r"\bText\s*\{", re.IGNORECASE),
        "bare Text{} - use UiText, MonoText, TerminalText, or RenderText",
        except_files=("RenderText.qml",),
    ),
    QmlRule(
        "raw-control",
        re.compile(r"^[ \t]*(ToolTip|Popup)\s*\{", re.MULTILINE),
        "raw ToolTip/Popup - use Tip / AppPopup / AnchorPopup / AppDialog from common/",
        scope=re.compile(r"^qml/(components/business/|[^/]+\.qml$)"),
    ),
    QmlRule(
        "raw-text-input",
        re.compile(r"^[ \t]*(TextField|TextInput|TextArea)\s*\{", re.MULTILINE),
        "raw TextField/TextInput/TextArea - use UiField (or another common/ input)",
        scope=re.compile(r"^qml/(components/business/|[^/]+\.qml$)"),
    ),
    QmlRule(
        "shared-preferences",
        re.compile(r"\b(TerminalSettings|WorkspaceSettings)\b"),
        "common/base components must read preferences only through the Appearance singleton",
        scope=re.compile(r"^qml/components/(common|base)/"),
    ),
    QmlRule(
        "font-revision",
        re.compile(r"Appearance\.(uiFont|uiAuxFont|formHintFont|editorFont)\((?![^)\n]*fontRevision)", re.IGNORECASE),
        "sized Appearance font call without Appearance.fontRevision - binding would never refresh",
    ),
    QmlRule(
        "raw-color",
        re.compile(r'"#[0-9a-fA-F]{3,8}"'),
        "hex literal outside the palette - use a Theme role or mark // style-ok: <reason>",
        except_files=("ColorPickerPopup.qml", "ColorSchemeEditor.qml"),
    ),
)


def _local_name(tag: str) -> str:
    return tag.rsplit("}", 1)[-1] if "}" in tag else tag


def _line_at(text: str, offset: int) -> str:
    start = text.rfind("\n", 0, offset) + 1
    end = text.find("\n", offset)
    return text[start:] if end == -1 else text[start:end]


def _scan_svg_catalog(index: RepoIndex, violations: List[str]) -> Tuple[Dict[str, str], Dict[str, Set[str]]]:
    def add(rule: str, loc: str, msg: str) -> None:
        violations.append(f"{loc}  [{rule}] {msg}")

    svg_files: Dict[str, str] = {}
    path_ids: Dict[str, Set[str]] = {}

    for svg in index.files_under("assets/icons", suffixes=(".svg",)):
        rel = index.rel(svg)
        name = svg.stem
        if name in svg_files:
            add("icon-stem", rel, f"icon name '{name}' is also {svg_files[name]}")
            continue
        svg_files[name] = rel

        try:
            root_el = ET.fromstring(index.read_text(svg))
        except ET.ParseError as exc:
            add("icon-svg", rel, f"not well-formed XML: {exc}")
            continue

        if _local_name(root_el.tag) != "svg":
            add("icon-svg", rel, f"root element is <{_local_name(root_el.tag)}>, not <svg>")
            continue

        ids: Set[str] = set()
        visible = 0

        def _visit(el: ET.Element, in_defs: bool) -> None:
            nonlocal visible
            lname = _local_name(el.tag)
            now_defs = in_defs or (lname == "defs")
            if lname == "path" and (el.get("d") or "").strip():
                pid = el.get("id")
                if pid:
                    ids.add(pid)
                if not now_defs:
                    visible += 1
            for child in el:
                _visit(child, now_defs)

        _visit(root_el, False)
        if visible == 0:
            add("icon-svg", rel, "no <path d> outside <defs>")
        path_ids[name] = ids

    return svg_files, path_ids


def _check_icon_manifests(
    index: RepoIndex,
    svg_files: Dict[str, str],
    path_ids: Dict[str, Set[str]],
    violations: List[str],
) -> None:
    def add(rule: str, loc: str, msg: str) -> None:
        violations.append(f"{loc}  [{rule}] {msg}")

    file_icons_path = index.root / "assets" / "icons" / "file-icons.json"
    if file_icons_path.is_file():
        file_icons_rel = index.rel(file_icons_path)
        file_icons = None
        try:
            file_icons = json.loads(index.read_text(file_icons_path))
        except (OSError, json.JSONDecodeError) as exc:
            add("icon-files", file_icons_rel, f"not valid JSON: {exc}")

        if isinstance(file_icons, dict):
            mapped: List[Tuple[str, str]] = []
            for key in ("file", "folder", "folderExpanded", "rootFolder", "rootFolderExpanded"):
                val = file_icons.get(key)
                if isinstance(val, str):
                    mapped.append((key, val))
            for map_name in ("fileExtensions", "fileNames"):
                sub = file_icons.get(map_name)
                if isinstance(sub, dict):
                    for entry_key, entry_val in sub.items():
                        if isinstance(entry_val, str):
                            mapped.append((f"{map_name}.{entry_key}", entry_val))
            for label, icon_name in mapped:
                if icon_name and icon_name not in svg_files:
                    add("icon-files", file_icons_rel, f"{label} maps to '{icon_name}', which no SVG provides")

    for motion in index.files_under("assets/icons", suffixes=(".json",)):
        if not motion.name.endswith(".motion.json"):
            continue
        rel = index.rel(motion)
        name = motion.name[: -len(".motion.json")]
        if not motion.with_name(f"{name}.svg").is_file():
            add("icon-motion", rel, f"no {name}.svg beside it: the catalog never loads it")
            continue
        try:
            spec = json.loads(index.read_text(motion))
        except json.JSONDecodeError as exc:
            add("icon-motion", rel, f"not valid JSON: {exc}")
            continue
        parts = spec.get("parts") if isinstance(spec, dict) else None
        if not isinstance(parts, list) or not parts:
            add("icon-motion", rel, "no parts")
            continue
        if name not in path_ids:
            continue
        for part in parts:
            if not isinstance(part, dict):
                continue
            for key in ("path", "morph"):
                pid = part.get(key)
                if isinstance(pid, str) and pid and pid not in path_ids[name]:
                    add("icon-motion", rel, f"part '{part.get('id', '')}' {key} '{pid}' is no path id of {name}.svg")


def run_qml_check(index: RepoIndex) -> CheckResult:
    violations: List[str] = []
    svg_files, path_ids = _scan_svg_catalog(index, violations)
    has_icon_catalog = (index.root / "assets" / "icons").is_dir()

    qml_files = index.files_under("qml", suffixes=(".qml",))
    for path in qml_files:
        rel = index.rel(path)
        text = index.read_text(path)

        if path.name not in _EXEMPT_FILES:
            for rule in _RULES:
                if path.name in rule.except_files:
                    continue
                if rule.scope is not None and not rule.scope.search(rel):
                    continue
                for match in rule.pattern.finditer(text):
                    line = _line_at(text, match.start())
                    if _MARKER_RE.search(line):
                        continue
                    lineno = line_number_at(text, match.start())
                    violations.append(f"{rel}:{lineno}  [{rule.name}] {rule.message}\n    {line.strip()}")

        if has_icon_catalog:
            for match in _QML_ICON_REF_RE.finditer(text):
                name = match.group(1)
                if name not in svg_files:
                    lineno = line_number_at(text, match.start())
                    violations.append(f"{rel}:{lineno}  [icon-qml] no SVG named '{name}' under assets/icons")

    if has_icon_catalog:
        _check_icon_manifests(index, svg_files, path_ids, violations)

    ok = len(violations) == 0
    summary = (
        f"QML check passed ({len(qml_files)} files, {len(svg_files)} icons)."
        if ok
        else f"QML check FAILED: {len(violations)} violation(s)."
    )
    return CheckResult("qml", ok, summary, violations)
