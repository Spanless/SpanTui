"""Translation catalog lint for translations/SpanTui_zh_CN.ts."""

from __future__ import annotations

import re
import xml.etree.ElementTree as ET
from dataclasses import dataclass
from typing import Dict, List, Set, Tuple

from devtool.checks import CheckResult, RepoIndex, line_number_at

_CATALOG_REL = "translations/SpanTui_zh_CN.ts"
_KEY_SEP = "\x1f"

_STRING_SEQ_PAT = r'((?:"(?:\\.|[^"\\])*"\s*)+)'
_LITERAL_RE = re.compile(r'"((?:\\.|[^"\\])*)"')
_ESCAPE_RE = re.compile(r"\\(?:u([0-9A-Fa-f]{4})|([\s\S]))")

_QML_CALL_RE = re.compile(r"\bqsTr\s*\(\s*" + _STRING_SEQ_PAT)
_QML_TRANSLATOR_RE = re.compile(r'\bpragma\s+Translator\s*:\s*"((?:\\.|[^"\\])*)"')

_NON_CODE_RE = re.compile(
    r"(?P<line>//[^\n]*)"
    r"|(?P<block>/\*[\s\S]*?(?:\*/|\Z))"
    r'|(?P<raw_pre>(?:^|(?<=[^\w]))(?:u8|[uUL])?R")(?P<raw_body>(?P<delim>[^(]*)\([\s\S]*?\)(?P=delim))"'
    r'|"(?P<str_body>(?:\\[\s\S]|[^"\\\n])*)"?'
    r"|(?<!\d)'(?P<chr_body>(?:\\[\s\S]|[^'\\\n])*)'?"
)

_TR_RELEVANT_RE = re.compile(r"\btr\b|\bQ_(?:OBJECT|GADGET)\b|\bQ_DECLARE_TR_FUNCTIONS\b")
_CPP_CALL_RE = re.compile(r'(?:\b(\w+)::|(?<![\w.>:]))tr\s*\(\s*"')
_LITERAL_AT_RE = re.compile(_STRING_SEQ_PAT)
_EXPLICIT_CALL_RE = re.compile(
    r'QCoreApplication::translate\s*\(\s*"((?:\\.|[^"\\])*)"\s*,\s*' + _STRING_SEQ_PAT
)
_SCOPE_TOKEN_RE = re.compile(r"[;{}]")
_NAMESPACE_HEADER_RE = re.compile(r"\bnamespace\s*([\w:]*)\s*$")
_EXTERN_HEADER_RE = re.compile(r'\bextern\s*"\s*"\s*$')
_ENUM_HEADER_RE = re.compile(r"\benum\b")
_CLASS_HEADER_RE = re.compile(
    r"(?:^|[\s;}>])(?:class|struct)\s+(?:[A-Z][A-Z0-9_]*\s+)?(\w+)(?:\s+final)?\s*(?::[^;{}]*)?$"
)
_DECLARED_TR_RE = re.compile(r"\bQ_DECLARE_TR_FUNCTIONS\s*\(\s*(\w+)\s*\)")
_META_OBJECT_RE = re.compile(r"\bQ_(?:OBJECT|GADGET)\b")
_DEFINITION_RE = re.compile(r"\b(\w+)::~?\w+\s*\(")
_DEF_SUFFIX_RE = re.compile(r"\s*(?:(?:const|noexcept|override|final)\b\s*)*(?:\{|:(?!:))")
_PLACEHOLDER_RE = re.compile(r"%(?:L?[1-9][0-9]*|n)")

_SCOPE_NAMESPACE = 0
_SCOPE_CLASS = 1
_SCOPE_OTHER = 2


@dataclass(frozen=True)
class _Site:
    rel: str
    text: str
    offset: int

    def format(self) -> str:
        return f"{self.rel}:{line_number_at(self.text, self.offset)}"


def _decode_escape(match: re.Match[str]) -> str:
    hex_digits = match.group(1)
    if hex_digits is not None:
        return chr(int(hex_digits, 16))
    ch = match.group(2)
    return {
        "n": "\n",
        "r": "\r",
        "t": "\t",
        "b": "\b",
        "f": "\f",
        "v": "\v",
    }.get(ch, ch)


def _decode_string(raw: str) -> str:
    return _ESCAPE_RE.sub(_decode_escape, raw)


def _decode_literal_sequence(expr: str) -> str:
    return "".join(_decode_string(m.group(1)) for m in _LITERAL_RE.finditer(expr))


_NON_NL_RE = re.compile(r"[^\n]")


def _blank_non_newlines(text: str) -> str:
    return _NON_NL_RE.sub(" ", text)


def _blank_cpp_non_code(text: str) -> str:
    def _repl(match: re.Match[str]) -> str:
        full = match.group(0)
        for group_name in ("line", "block", "raw_body", "str_body", "chr_body"):
            val = match.group(group_name)
            if val is not None:
                start = match.start(group_name) - match.start()
                end = match.end(group_name) - match.start()
                return full[:start] + _blank_non_newlines(val) + full[end:]
        return full

    return _NON_CODE_RE.sub(_repl, text)


def _starts_member_definition(code: str, open_paren: int) -> bool:
    if open_paren >= len(code) or code[open_paren] != "(":
        return False
    depth = 0
    pos = open_paren
    length = len(code)
    while pos < length:
        ch = code[pos]
        if ch == "(":
            depth += 1
        elif ch == ")":
            depth -= 1
            if depth == 0:
                return _DEF_SUFFIX_RE.match(code, pos + 1) is not None
        pos += 1
    return False


def _format_key(key: str) -> str:
    context, source = key.split(_KEY_SEP, 1)
    escaped = source.replace("\r", "\\r").replace("\n", "\\n").replace("\t", "\\t")
    return f'{context} :: "{escaped}"'


def _placeholders(text: str) -> str:
    return " ".join(sorted(_PLACEHOLDER_RE.findall(text)))


def run_translations_check(index: RepoIndex) -> CheckResult:
    violations: List[str] = []
    exact_keys: Set[str] = set()
    key_sites: Dict[str, _Site] = {}
    context_problems = 0

    def add(rule: str, loc: str, msg: str) -> None:
        violations.append(f"{loc}  [{rule}] {msg}")

    def add_key(context: str, source: str, site: _Site) -> None:
        key = context + _KEY_SEP + source
        if key not in exact_keys:
            exact_keys.add(key)
            key_sites[key] = site

    def add_context_problem(site: _Site, source: str, problem: str) -> None:
        nonlocal context_problems
        context_problems += 1
        add("context", site.format(), f'{problem} ("{source}")')

    # 1. QML sources
    for path in index.files_under("qml", suffixes=(".qml",)):
        text = index.read_text(path)
        rel = index.rel(path)
        pragma = _QML_TRANSLATOR_RE.search(text)
        context = _decode_string(pragma.group(1)) if pragma else path.stem
        for call in _QML_CALL_RE.finditer(text):
            source = _decode_literal_sequence(call.group(1))
            if source:
                add_key(context, source, _Site(rel, text, call.start()))

    # 2. C++ sources
    class_contexts: Dict[str, Set[str]] = {}
    class_calls: List[Tuple[_Site, str, str]] = []

    for path in index.files_under("src", suffixes=(".cpp", ".h")):
        rel = index.rel(path)
        if "/third_party/" in f"/{rel}" or rel.lower().startswith("src/terminal/vendor/"):
            continue
        text = index.read_text(path)
        for call in _EXPLICIT_CALL_RE.finditer(text):
            ctx_name = _decode_string(call.group(1))
            src_str = _decode_literal_sequence(call.group(2))
            if ctx_name and src_str:
                add_key(ctx_name, src_str, _Site(rel, text, call.start()))

        if not _TR_RELEVANT_RE.search(text):
            continue
        code = _blank_cpp_non_code(text)

        kinds: List[int] = []
        starts: List[int] = []
        ends: List[int] = []
        names: List[str] = []
        qualified_names: List[str] = []
        open_scopes: List[int] = []
        open_non_namespace = 0
        segment_start = 0
        owner = ""
        file_calls: List[Tuple[_Site, str, str, int, bool, str]] = []

        tokens = list(_SCOPE_TOKEN_RE.finditer(code))
        calls = list(_CPP_CALL_RE.finditer(code))
        definitions = list(_DEFINITION_RE.finditer(code))
        ti = ci = di = 0
        sentinel = len(code) + 1

        while True:
            token_at = tokens[ti].start() if ti < len(tokens) else sentinel
            call_at = calls[ci].start() if ci < len(calls) else sentinel
            def_at = definitions[di].start() if di < len(definitions) else sentinel

            if call_at != sentinel and call_at <= def_at and call_at < token_at:
                m = calls[ci]
                ci += 1
                seq = _LITERAL_AT_RE.match(text, m.end() - 1)
                if not seq:
                    continue
                src_str = _decode_literal_sequence(seq.group(1))
                if not src_str:
                    continue
                class_idx = -1
                for k in range(len(open_scopes) - 1, -1, -1):
                    s_kind = kinds[open_scopes[k]]
                    if s_kind == _SCOPE_CLASS:
                        class_idx = open_scopes[k]
                        break
                    if s_kind == _SCOPE_NAMESPACE:
                        break
                outside = (not open_scopes) or (kinds[open_scopes[-1]] == _SCOPE_NAMESPACE)
                file_calls.append(
                    (_Site(rel, text, m.start()), src_str, m.group(1) or "", class_idx, outside, owner)
                )
            elif def_at != sentinel and def_at < token_at:
                m = definitions[di]
                di += 1
                if open_non_namespace == 0 and _starts_member_definition(code, m.end() - 1):
                    owner = m.group(1)
            elif token_at != sentinel:
                ti += 1
                ch = code[token_at]
                if ch == ";":
                    segment_start = token_at + 1
                elif ch == "}":
                    if open_scopes:
                        closed = open_scopes.pop()
                        ends[closed] = token_at
                        if kinds[closed] != _SCOPE_NAMESPACE:
                            open_non_namespace -= 1
                    segment_start = token_at + 1
                else:
                    header = code[segment_start:token_at]
                    kind = _SCOPE_OTHER
                    name = ""
                    ns_m = _NAMESPACE_HEADER_RE.search(header)
                    if ns_m:
                        kind = _SCOPE_NAMESPACE
                        name = ns_m.group(1)
                    elif _EXTERN_HEADER_RE.search(header):
                        kind = _SCOPE_NAMESPACE
                    elif not _ENUM_HEADER_RE.search(header):
                        cls_m = _CLASS_HEADER_RE.search(header)
                        if cls_m:
                            kind = _SCOPE_CLASS
                            name = cls_m.group(1)
                    qualified = ""
                    if kind == _SCOPE_CLASS:
                        parts = [
                            names[s_idx]
                            for s_idx in open_scopes
                            if kinds[s_idx] != _SCOPE_OTHER and names[s_idx]
                        ]
                        parts.append(name)
                        qualified = "::".join(parts)
                    open_scopes.append(len(kinds))
                    kinds.append(kind)
                    starts.append(token_at)
                    ends.append(-1)
                    names.append(name)
                    qualified_names.append(qualified)
                    if kind != _SCOPE_NAMESPACE:
                        open_non_namespace += 1
                    segment_start = token_at + 1
            else:
                break

        tr_contexts = [""] * len(kinds)
        for s_idx in range(len(kinds)):
            if kinds[s_idx] != _SCOPE_CLASS or ends[s_idx] < 0:
                continue
            body_start, body_end = starts[s_idx], ends[s_idx]
            decl = _DECLARED_TR_RE.search(code, body_start, body_end)
            meta = _META_OBJECT_RE.search(code, body_start, body_end)
            if decl:
                tr_contexts[s_idx] = decl.group(1)
            elif meta:
                tr_contexts[s_idx] = qualified_names[s_idx]
            if tr_contexts[s_idx]:
                class_contexts.setdefault(names[s_idx], set()).add(tr_contexts[s_idx])

        for site, src_str, explicit, class_idx, outside, call_owner in file_calls:
            if explicit:
                class_calls.append((site, src_str, explicit))
            elif class_idx >= 0:
                if tr_contexts[class_idx]:
                    add_key(tr_contexts[class_idx], src_str, site)
                else:
                    add_context_problem(site, src_str, f"class {names[class_idx]} has no tr() context")
            elif outside:
                add_context_problem(site, src_str, "tr() outside any function")
            elif not call_owner:
                add_context_problem(site, src_str, "tr() outside a member function")
            else:
                class_calls.append((site, src_str, call_owner))

    for site, src_str, cls_name in class_calls:
        ctxs = class_contexts.get(cls_name)
        if ctxs is not None:
            if len(ctxs) == 1:
                add_key(next(iter(ctxs)), src_str, site)
            else:
                add_context_problem(site, src_str, f"class name {cls_name} is ambiguous")
        elif cls_name.startswith("Q"):
            add_key(cls_name, src_str, site)
        else:
            add_context_problem(site, src_str, f"class {cls_name} has no tr() context")

    # 3. Parse Qt .ts catalog
    catalog: Dict[str, Tuple[str, bool]] = {}
    ts_path = index.root / _CATALOG_REL
    tree = ET.parse(ts_path)
    root_el = tree.getroot()
    for ctx_el in root_el.findall("context"):
        name_el = ctx_el.find("name")
        ctx_name = "".join(name_el.itertext()) if name_el is not None else ""
        for msg_el in ctx_el.findall("message"):
            src_el = msg_el.find("source")
            src_text = "".join(src_el.itertext()) if src_el is not None else ""
            if not src_text:
                continue
            tr_el = msg_el.find("translation")
            tr_text = "".join(tr_el.itertext()) if tr_el is not None else ""
            unfinished = tr_el is not None and tr_el.get("type") == "unfinished"
            catalog[ctx_name + _KEY_SEP + src_text] = (tr_text, unfinished)

    for key in sorted(exact_keys):
        if key not in catalog:
            add("missing", key_sites[key].format(), f"no entry {_format_key(key)} in {_CATALOG_REL}")

    for key in sorted(catalog.keys()):
        tr_text, unfinished = catalog[key]
        if context_problems == 0 and key not in exact_keys:
            add("stale", _CATALOG_REL, f"entry {_format_key(key)} is used by no source")
        if unfinished:
            add("unfinished", _CATALOG_REL, f"entry {_format_key(key)} is marked unfinished")
        if not tr_text.strip():
            add("unfinished", _CATALOG_REL, f"entry {_format_key(key)} has an empty translation")
        src_ph = _placeholders(key.split(_KEY_SEP, 1)[1])
        if _placeholders(tr_text) != src_ph:
            add(
                "placeholder",
                _CATALOG_REL,
                f"entry {_format_key(key)} translates with other placeholders than [{src_ph}]",
            )

    ok = len(violations) == 0
    summary = (
        f"Translation check passed ({len(catalog)} entries)."
        if ok
        else f"Translation check FAILED: {len(violations)} violation(s)."
    )
    return CheckResult("translations", ok, summary, violations)
