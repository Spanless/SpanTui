"""Trim what macdeployqt copied into SpanTui.app down to what it loads.

macdeployqt copies an imported module's directory recursively, and a Qt with
every add-on in one qml/ tree (Homebrew's) makes `import QtQuick` bring
Virtual Keyboard (GPL only, never shipped), Pdf, Scene2D and the rest along.
tools/package-macos.sh runs it after macdeployqt, before signing:

    prune_macos_bundle.py <SpanTui.app> <qmlimportscanner output.json>

1. Resources/qml drops the modules the scanner did not report.
2. PlugIns/quick keeps the dylibs a kept module links to.
3. platforminputcontexts goes (Qt Virtual Keyboard; Windows skips it too).
4. Any other plugin stays only if every Qt framework it needs is already
   needed by the app, the QML plugins or the platform plugins.
5. Frameworks and dylibs nothing references go.
Finally every Mach-O left must resolve its bundle-relative dependencies.
"""

import json
import os
import re
import shutil
import subprocess
import sys

DROPPED_PLUGIN_TYPES = ("platforminputcontexts", "qmltooling")
ROOT_PLUGIN_TYPES = ("platforms", "quick")
BUNDLE_PREFIXES = ("@rpath/", "@executable_path/", "@loader_path/")


def is_macho(path):
    with open(path, "rb") as file:
        magic = file.read(4)
    return magic in (b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe", b"\xfe\xed\xfa\xcf")


def dependencies(path):
    """Bundle-relative dependency names: 'QtCore.framework' or 'libfoo.dylib'."""
    out = subprocess.run(["otool", "-L", path], capture_output=True, text=True, check=True).stdout
    names = set()
    for line in out.splitlines()[1:]:
        dep = line.strip().split(" (", 1)[0]
        if not dep.startswith(BUNDLE_PREFIXES):
            continue
        match = re.search(r"([^/]+\.framework)/", dep)
        names.add(match.group(1) if match else os.path.basename(dep))
    return names


def walk_files(root):
    for directory, _, files in os.walk(root):
        for name in files:
            yield os.path.join(directory, name)


def prune_qml(qml_root, modules):
    """Removes folders holding a module (a qmldir) the scanner did not report."""

    def wanted(relative):
        return relative in modules or any(m.startswith(relative + "/") for m in modules)

    def holds_module(path):
        return any("qmldir" in files for _, _, files in os.walk(path))

    for directory, subdirs, _ in os.walk(qml_root, topdown=True):
        relative = os.path.relpath(directory, qml_root)
        for sub in list(subdirs):
            path = os.path.join(directory, sub)
            sub_relative = sub if relative == "." else relative + "/" + sub
            if not wanted(sub_relative) and holds_module(path):
                subdirs.remove(sub)
                shutil.rmtree(path)
                print(f"pruned qml/{sub_relative}")


def prune_quick_plugins(qml_root, plugins):
    quick = os.path.join(plugins, "quick")
    if not os.path.isdir(quick):
        return
    linked = set()
    for directory, _, files in os.walk(qml_root):
        for name in files:
            path = os.path.join(directory, name)
            if os.path.islink(path):
                linked.add(os.path.realpath(path))
    for name in os.listdir(quick):
        path = os.path.join(quick, name)
        if os.path.realpath(path) not in linked:
            os.unlink(path)
            print(f"pruned PlugIns/quick/{name}")


def bundle_item(frameworks, name):
    path = os.path.join(frameworks, name)
    if name.endswith(".framework"):
        binary = os.path.join(path, name[: -len(".framework")])
        return binary if os.path.exists(binary) else None
    return path if os.path.exists(path) else None


def closure(frameworks, roots):
    needed, pending = set(), [r for r in roots]
    while pending:
        for name in dependencies(pending.pop()):
            if name in needed:
                continue
            needed.add(name)
            item = bundle_item(frameworks, name)
            if item:
                pending.append(item)
    return needed


def main(app, scan_json):
    contents = os.path.join(app, "Contents")
    qml_root = os.path.join(contents, "Resources", "qml")
    plugins = os.path.join(contents, "PlugIns")
    frameworks = os.path.join(contents, "Frameworks")
    executable = os.path.join(contents, "MacOS", "SpanTui")

    with open(scan_json, encoding="utf-8") as file:
        modules = {m["relativePath"] for m in json.load(file) if m.get("type") == "module" and m.get("relativePath")}
    prune_qml(qml_root, modules)
    prune_quick_plugins(qml_root, plugins)
    for kind in DROPPED_PLUGIN_TYPES:
        path = os.path.join(plugins, kind)
        if os.path.isdir(path):
            shutil.rmtree(path)
            print(f"pruned PlugIns/{kind}")

    roots = [executable]
    optional = []
    for kind in sorted(os.listdir(plugins)):
        for path in walk_files(os.path.join(plugins, kind)):
            if is_macho(path):
                (roots if kind in ROOT_PLUGIN_TYPES else optional).append(path)
    needed = closure(frameworks, roots)
    for path in optional:
        qt = {n for n in dependencies(path) if n.startswith("Qt") and n.endswith(".framework")}
        if qt <= needed:
            roots.append(path)
        else:
            os.unlink(path)
            print(f"pruned {os.path.relpath(path, contents)} (needs {', '.join(sorted(qt - needed))})")
    for directory, subdirs, files in os.walk(plugins, topdown=False):
        if not os.listdir(directory) and directory != plugins:
            os.rmdir(directory)

    needed = closure(frameworks, roots)
    for name in sorted(os.listdir(frameworks)):
        if name not in needed:
            path = os.path.join(frameworks, name)
            shutil.rmtree(path) if os.path.isdir(path) and not os.path.islink(path) else os.unlink(path)
            print(f"pruned Frameworks/{name}")

    missing = []
    for path in walk_files(contents):
        if os.path.islink(path) or not is_macho(path):
            continue
        for name in dependencies(path):
            if not bundle_item(frameworks, name):
                missing.append(f"{os.path.relpath(path, contents)} -> {name}")
    if missing:
        sys.exit("unresolved dependencies:\n  " + "\n  ".join(missing))


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
