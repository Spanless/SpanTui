pragma Singleton

import QtQuick
import SpanTui

QtObject {
    id: theme

    function composite(top, bottom) {
        top = slotColor(top)
        bottom = slotColor(bottom)
        const alpha = top.a + bottom.a * (1.0 - top.a)
        if (alpha <= 0.0)
            return Qt.rgba(0, 0, 0, 0)
        return Qt.rgba((top.r * top.a + bottom.r * bottom.a * (1.0 - top.a)) / alpha,
                       (top.g * top.a + bottom.g * bottom.a * (1.0 - top.a)) / alpha,
                       (top.b * top.a + bottom.b * bottom.a * (1.0 - top.a)) / alpha,
                       alpha)
    }

    function mix(a, b, t) {
        a = slotColor(a)
        b = slotColor(b)
        return Qt.rgba(a.r + (b.r - a.r) * t,
                       a.g + (b.g - a.g) * t,
                       a.b + (b.b - a.b) * t,
                       a.a + (b.a - a.a) * t)
    }

    // Never coerce hex strings via a mutable property: write+read inside a binding loops.
    function slotColor(c) {
        if (typeof c === "string" && c.length >= 7 && c[0] === "#")
            return Qt.rgba(parseInt(c.substr(1, 2), 16) / 255,
                           parseInt(c.substr(3, 2), 16) / 255,
                           parseInt(c.substr(5, 2), 16) / 255,
                           c.length >= 9 ? parseInt(c.substr(7, 2), 16) / 255
                                         : 1.0)
        if (c !== undefined && c !== null && typeof c.r === "number")
            return c
        return Qt.rgba(0, 0, 0, 0)
    }

    function hexOf(c) {
        const h = v => ("0" + Math.round(Math.max(0, Math.min(1, v)) * 255)
                        .toString(16)).slice(-2)
        return "#" + h(c.r) + h(c.g) + h(c.b)
    }

    // Use withAlpha(target, 0) instead of "transparent" for color fades to avoid passing through black.
    function withAlpha(c, alpha) {
        c = slotColor(c)
        return Qt.rgba(c.r, c.g, c.b, alpha)
    }

    function _lin(c) {
        return c <= 0.04045 ? c / 12.92 : Math.pow((c + 0.055) / 1.055, 2.4)
    }

    function luminance(c) {
        c = slotColor(c)
        return 0.2126 * _lin(c.r) + 0.7152 * _lin(c.g) + 0.0722 * _lin(c.b)
    }

    function contrastRatio(a, b) {
        const la = luminance(a)
        const lb = luminance(b)
        return (Math.max(la, lb) + 0.05) / (Math.min(la, lb) + 0.05)
    }

    // Keep in sync with ensureMinimumContrast() in terminal_color.cpp.
    function readable(fg, bg, minimumRatio) {
        fg = slotColor(fg)
        bg = slotColor(bg)
        if (fg.a <= 0 || bg.a <= 0 || minimumRatio <= 1.0)
            return fg
        if (contrastRatio(fg, bg) >= minimumRatio)
            return fg
        const black = Qt.rgba(0, 0, 0, 1)
        const white = Qt.rgba(1, 1, 1, 1)
        const target = contrastRatio(black, bg) >= contrastRatio(white, bg)
                       ? black : white
        if (contrastRatio(target, bg) < minimumRatio)
            return target
        let low = 0.0, high = 1.0, best = target
        for (let step = 0; step < 14; ++step) {
            const mid = (low + high) * 0.5
            const candidate = mix(fg, target, mid)
            if (contrastRatio(candidate, bg) >= minimumRatio) {
                best = candidate
                high = mid
            } else {
                low = mid
            }
        }
        return best
    }

    property bool dark: Appearance ? Appearance.effectiveDark : true
    // Off until Main arms color animations after cold start.
    property bool animateColors: false

    readonly property int durFast: 140
    readonly property int durMid: 260
    readonly property int durTheme: 320
    readonly property int durSlow: 420
    readonly property int durHover: durFast / 2
    readonly property int colorAnimMs: animateColors ? durTheme : 0
    readonly property int durStagger: 28
    readonly property var easeEmphasized: [0.23, 1, 0.32, 1, 1, 1]
    readonly property real pressScale: 0.97
    readonly property int tipDelay: 550
    readonly property int tipDelayQuick: 250
    readonly property int tipTimeout: 6000

    readonly property real fadeSm: 0.30
    readonly property real fadeMd: 0.55
    readonly property real fadeLg: 0.85
    readonly property real opacityDisabled: 0.4
    readonly property real focusRingBlurPx: 1.5
    readonly property real focusRingStrength: fadeMd

    readonly property int zBelow: -1
    readonly property int zRaised: 2
    readonly property int zWorkspace: 1
    readonly property int zChrome: 100
    readonly property int zToast: 1000
    readonly property int zModal: 1100

    readonly property int radiusXs: 4
    readonly property int radiusSm: 6
    readonly property int radiusMd: 8
    readonly property int radiusLg: 10
    readonly property int radiusXl: 14
    readonly property int thumbInset: radiusMd - radiusSm

    readonly property int spaceSm: 4
    readonly property int spaceMd: 8
    readonly property int spaceLg: 16
    readonly property int sizeSm: Math.max(20, uiFontSize + 8)
    readonly property int sizeMd: Math.max(28, uiFontSize + 16)
    readonly property int sizeLg: Math.max(36, uiFontSize + 24)
    function fitText(rung, lineHeight) {
        return Math.max(rung, Math.ceil(lineHeight) + spaceSm)
    }
    readonly property int titlebarH: sizeMd + spaceSm * 2
    readonly property int paneHeaderH: sizeSm + spaceMd * 2
    readonly property int tabbarH: paneHeaderH
    readonly property int handleW: 10
    readonly property int handleHoverPx: 3
    readonly property int scrollPad: 2
    readonly property int scrollEdgeGap: 1

    readonly property int dialogSm: 320
    readonly property int dialogMd: 420
    readonly property int dialogLg: 640

    readonly property int fieldMd: 250
    readonly property int formLabelW: 200

    readonly property int emptyContentW: 240

    readonly property int iconSm: 16
    readonly property int iconMd: 18
    readonly property int iconLg: 24

    readonly property int treeDepthStep: 14

    property int uiFontSize: Appearance ? Appearance.uiFontSize : 14
    property int uiAuxFontSize: Appearance ? Appearance.uiAuxFontSize : 12
    property int formHintFontSize: Appearance ? Appearance.formHintFontSize : 10
    property int editorFontSize: Appearance ? Appearance.editorFontSize : 13

    readonly property int uiSm: uiAuxFontSize
    readonly property int uiMd: uiFontSize
    readonly property int uiHint: formHintFontSize

    readonly property bool _appearanceMatchesDark:
        !Appearance || dark === Appearance.effectiveDark
    readonly property var _boundScheme: (TerminalSettings && _appearanceMatchesDark)
        ? _resolveScheme(TerminalSettings.surfaceColors, dark)
        : null
    property var _overrideScheme: null
    readonly property var _activeScheme:
        (_overrideScheme && _overrideScheme.dark === dark) ? _overrideScheme
        : (_boundScheme && _boundScheme.dark === dark ? _boundScheme : null)

    property color paper: _activeScheme ? _activeScheme.paper
                                        : (dark ? "#131211" : "#f5f3ef")
    property color plate: _activeScheme ? _activeScheme.plate
                                        : (dark ? "#1b1a18" : "#fbfaf8")
    property color ink: _activeScheme ? _activeScheme.ink
                                      : (dark ? "#ebe7df" : "#26231e")
    property color accent: _activeScheme ? _activeScheme.accent
                                         : (dark ? "#93a5d8" : "#4661b3")
    property color stateHover: _activeScheme ? _activeScheme.stateHover
                                             : (dark ? "#1aebe7df" : "#0f26231e")
    property color stateSelected: _activeScheme ? _activeScheme.stateSelected
                                                : (dark ? "#3d93a5d8" : "#244661b3")
    property color statePressed: _activeScheme ? _activeScheme.statePressed
                                               : (dark ? "#29ebe7df" : "#1c26231e")

    property color terminalForeground: _activeScheme ? _activeScheme.terminalForeground
                                                     : (dark ? "#ebe7df" : "#26231e")
    property color terminalBackdrop: _activeScheme ? _activeScheme.terminalBackdrop
                                                   : (dark ? "#131211" : "#f5f3ef")
    property color terminalCursor: _activeScheme ? _activeScheme.terminalCursor
                                                 : "#d86575"
    property color terminalSelection: _activeScheme ? _activeScheme.terminalSelection
                                                    : (dark ? "#3d93a5d8" : "#2e4661b3")
    property var terminalAnsi: _activeScheme && _activeScheme.terminalAnsi
                               ? _activeScheme.terminalAnsi
                               : (dark ? [
        "#2b2926", "#f06b7a", "#5ed4a0", "#f4c36a",
        "#75a7ff", "#c596ff", "#58cbd4", "#e4e0d9",
        "#76716a", "#ff8d99", "#78e2b4", "#ffd37d",
        "#95bbff", "#d0b1ff", "#7de1e8", "#ffffff"
    ] : [
        "#34312c", "#b4233c", "#147a52", "#8a5a00",
        "#285eab", "#6d3fa3", "#0f6f7a", "#625d55",
        "#56514a", "#d03a4c", "#168a5b", "#8a5a00",
        "#1e5fc0", "#7b45ba", "#0c7d89", "#211e1a"
    ])

    readonly property color surfaceBase: paper
    readonly property color surfaceRaised: plate
    readonly property color surfaceInset: mix(plate, ink, 0.09)
    readonly property color switchTrackOff: mix(surfaceInset, ink, dark ? 0.10 : 0.06)
    readonly property color overlaySurface: dark ? mix(plate, ink, 0.18)
                                                 : mix(plate, "#ffffff", 0.5)

    // Keep aligned with defaultSurfaceForeground() in terminal_color.cpp.
    property color text: _activeScheme ? _activeScheme.text
                                       : (dark ? "#ebe7df" : "#26231e")
    property color muted: _activeScheme ? _activeScheme.muted
                                        : (dark ? "#a29d94" : "#716b62")

    readonly property color border: withAlpha(ink, dark ? 0.22 : 0.17)
    readonly property color separator: withAlpha(ink, dark ? 0.24 : 0.18)

    function stateLayer(layer, tone) {
        if (!tone || tone === "neutral")
            return layer
        const hue = tone === "danger" ? danger
                  : tone === "warning" ? warning
                  : tone === "success" ? success
                  : accent
        return withAlpha(hue, slotColor(layer).a)
    }
    function stateFill(surface, state, tone) {
        const selected = state === "selected" || state === "selectedHover"
                         || state === "selectedPressed"
        let fill = selected ? composite(stateLayer(stateSelected, tone), surface)
                            : slotColor(surface)
        if (state === "hover" || state === "selectedHover")
            fill = composite(stateLayer(stateHover, tone), fill)
        else if (state === "pressed" || state === "selectedPressed")
            fill = composite(stateLayer(statePressed, tone), fill)
        return fill
    }
    readonly property color hover: stateFill(plate, "hover")
    readonly property color hoverOnOverlay: stateFill(overlaySurface, "hover")
    readonly property color pressed: stateFill(plate, "pressed")
    readonly property color pressedOnInset: stateFill(surfaceInset, "pressed")
    readonly property color accentSoft: mix(plate, accent, dark ? 0.26 : 0.20)
    readonly property color dropTargetFill: withAlpha(accent, dark ? 0.14 : 0.11)
    readonly property color dropTargetStroke: withAlpha(accent, 0.75)
    readonly property color dragPlaceholderStroke: withAlpha(accent, dark ? 0.35 : 0.42)
    readonly property color dragOriginFill: withAlpha(accent, dark ? 0.06 : 0.05)
    readonly property real liftedTileOpacity: 0.36
    readonly property color accentOnOverlay: mix(overlaySurface, accent, dark ? 0.26 : 0.20)
    readonly property color accentOnOverlayPressed: mix(overlaySurface, accent, dark ? 0.38 : 0.30)
    readonly property color dangerOnOverlay: mix(overlaySurface, danger, dark ? 0.26 : 0.20)
    readonly property color dangerOnOverlayPressed: mix(overlaySurface, danger, dark ? 0.38 : 0.30)
    readonly property color textSelection: accentSoft
    readonly property color accentText: (0.2126 * accent.r + 0.7152 * accent.g + 0.0722 * accent.b) > 0.55
                                        ? "#10131a" : "#ffffff"
    function solidFill(fill, state) {
        if (state === "hover")
            return mix(fill, "#ffffff", 0.10)
        if (state === "pressed")
            return mix(fill, "#000000", 0.14)
        return slotColor(fill)
    }
    readonly property color accentHover: solidFill(accent, "hover")
    readonly property color accentPressed: solidFill(accent, "pressed")
    readonly property color accentTop: mix(accent, "#ffffff", dark ? 0.08 : 0.12)
    readonly property color selection: stateFill(plate, "selected")
    readonly property color selectionHover: stateFill(plate, "selectedHover")
    readonly property color selectionPressed: stateFill(plate, "selectedPressed")

    property color danger: _activeScheme ? _activeScheme.danger
                                         : (dark ? "#f0808e" : "#b52d43")
    readonly property color dangerSoft: mix(plate, danger, dark ? 0.26 : 0.20)
    readonly property color dangerPressed: solidFill(danger, "pressed")
    readonly property color warningSoft: mix(plate, warning, dark ? 0.26 : 0.20)
    readonly property color terminalSearchMatch: withAlpha(warning, dark ? 0.30 : 0.22)
    readonly property color terminalSearchCurrent: withAlpha(warning, dark ? 0.62 : 0.48)
    property color dangerText: _activeScheme ? _activeScheme.dangerText : "#fffafb"
    property color success: _activeScheme ? _activeScheme.success
                                          : (dark ? "#69c798" : "#247650")
    property color warning: _activeScheme ? _activeScheme.warning
                                          : (dark ? "#dca45e" : "#8a581f")
    readonly property color statusSuccess: "#67c23a"
    readonly property color statusError: "#f56c6c"
    readonly property color statusWarning: "#e6a23c"
    readonly property color statusInfo: dark ? "#a6a9ad" : "#909399"
    property color gitAdded: _activeScheme ? _activeScheme.gitAdded
                                           : (dark ? "#70c79a" : "#1f7a50")
    property color gitModified: _activeScheme ? _activeScheme.gitModified
                                              : (dark ? "#78a9e6" : "#2867a8")
    property color gitDeleted: _activeScheme ? _activeScheme.gitDeleted
                                             : (dark ? "#f0838f" : "#b3263e")
    property color gitRenamed: _activeScheme ? _activeScheme.gitRenamed
                                             : (dark ? "#b79ae8" : "#7050a0")
    readonly property color gitIgnored: muted
    function gitStatusColor(status) {
        if (!status) return text
        if (status === "ignored") return gitIgnored
        if (status === "conflict" || status === "deleted") return gitDeleted
        if (status === "added") return gitAdded
        if (status === "renamed" || status === "copied") return gitRenamed
        return gitModified
    }
    property var gitGraph: _activeScheme ? _activeScheme.gitGraph : (dark ? [
        "#78a9e6", "#70c79a", "#f0838f", "#b79ae8",
        "#58cbd4", "#e892c0", "#4cc3a8", "#93a5c4"
    ] : [
        "#2867a8", "#1f7a50", "#b3263e", "#7050a0",
        "#0f6f7a", "#8a2f6e", "#177a64", "#5a6b8c"
    ])

    readonly property color editorGutterText: mix(ink, surfaceBase, 0.52)
    readonly property color editorCurrentLine: mix(surfaceBase, ink, dark ? 0.08 : 0.05)
    readonly property color editorSearchMatch: mix(surfaceBase, accent, dark ? 0.34 : 0.26)
    function diffTint(underlay, kind) {
        const hue = kind === "delete" ? gitDeleted
                  : (kind === "add" || kind === "change") ? gitAdded
                  : null
        return hue ? mix(underlay, hue, dark ? 0.18 : 0.12) : slotColor(underlay)
    }

    readonly property color syntaxKeyword: Qt.tint(
        text, withAlpha(accent, 0.72))
    readonly property color syntaxType: Qt.tint(
        text, withAlpha(gitRenamed, 0.68))
    readonly property color syntaxString: Qt.tint(
        text, withAlpha(success, 0.70))
    readonly property color syntaxNumber: Qt.tint(
        text, withAlpha(gitDeleted, 0.68))
    readonly property color syntaxComment: muted
    readonly property color syntaxFunction: Qt.tint(
        text, withAlpha(gitModified, 0.68))
    readonly property color syntaxProperty: Qt.tint(
        text, withAlpha(slotColor(gitGraph[4]), 0.66))

    readonly property color categoryBuild: dark ? "#24344a" : "#e2ebf6"
    readonly property color categoryTest: dark ? "#243d34" : "#e2f1e9"
    readonly property color categoryDependency: dark ? "#353139" : "#eee9f1"
    readonly property color categoryDocs: dark ? "#3a3428" : "#f3eee1"
    readonly property color categoryAssets: dark ? "#293a3d" : "#e3f0f1"
    readonly property color categoryConfig: dark ? "#343434" : "#ecece8"

    readonly property color raisedFill: dark ? mix(plate, ink, 0.20)
                                             : mix(plate, "#ffffff", 0.85)
    readonly property color raisedFillTop: dark ? mix(raisedFill, ink, 0.06) : raisedFill
    readonly property color raisedFillHover: stateFill(raisedFill, "hover")
    readonly property color raisedFillPressed: stateFill(raisedFill, "pressed")
    readonly property color raisedRim: withAlpha(ink, dark ? 0.08 : 0.035)
    readonly property color buttonRim: withAlpha(ink, dark ? 0.16 : 0.10)
    readonly property color shadowRaised: dark ? "#59000000" : "#26000000"
    readonly property real raisedShadowBlur: 1
    readonly property real raisedShadowOffsetY: 1
    readonly property color floatingRim: withAlpha(ink, dark ? 0.24 : 0.18)
    readonly property color shadowFloating: dark ? "#c00a0812" : "#463b4659"
    readonly property real floatingShadowBlur: 6
    readonly property real floatingShadowOffsetY: 2
    readonly property color scrim: dark ? "#a0000000" : "#281f1a2a"

    function _resolveScheme(colors, isDark) {
        if (!colors || !colors.foreground)
            return null
        // Derive from target colors: reading animated palette properties mid-flight bakes the old scheme.
        const targetInk = slotColor(colors.foreground)
        const targetPaper = colors.uiBackground
                            ? slotColor(colors.uiBackground)
                            : slotColor(isDark ? "#131211" : "#f5f3ef")
        const targetRaised = colors.uiPlate
                             ? slotColor(colors.uiPlate)
                             : slotColor(isDark ? "#1b1a18" : "#fbfaf8")
        const targetAccent = colors.uiAccent
                             ? slotColor(colors.uiAccent)
                             : slotColor(isDark ? "#93a5d8" : "#4661b3")
        const targetHover = colors.uiHover
                            ? slotColor(colors.uiHover)
                            : slotColor(isDark ? "#1aebe7df" : "#0f26231e")
        const targetSelected = colors.uiSelection
                               ? slotColor(colors.uiSelection)
                               : slotColor(isDark ? "#3d93a5d8" : "#244661b3")
        const targetPressed = colors.uiPressed
                              ? slotColor(colors.uiPressed)
                              : slotColor(isDark ? "#29ebe7df" : "#1c26231e")
        const ansi = colors.ansi
        const pick = (index, fallback) =>
            (ansi && ansi.length === 16 && ansi[index])
            ? slotColor(ansi[index]) : slotColor(fallback)
        const lo = isDark ? 0 : 8
        const guard = c => readable(c, targetRaised, 2.5)

        const newText = readable(targetInk, targetRaised, 4.5)
        const newMuted = readable(pick(8, mix(targetInk, targetRaised, 0.5)),
                                  targetRaised, 4.5)
        const newDanger = guard(pick(9 - lo, isDark ? "#f0808e" : "#b52d43"))
        const newSuccess = guard(pick(10 - lo, isDark ? "#69c798" : "#247650"))
        const newWarning = guard(pick(11 - lo, isDark ? "#dca45e" : "#8a581f"))
        const newGitModified = guard(pick(12 - lo, isDark ? "#78a9e6" : "#2867a8"))
        const newGitRenamed = guard(pick(13 - lo, isDark ? "#b79ae8" : "#7050a0"))
        const newAccentLane = guard(pick(14 - lo, targetAccent))
        const newTextLane = guard(pick(15 - lo, newText))

        return {
            dark: isDark,
            terminalForeground: colors.foreground,
            terminalBackdrop: colors.background,
            terminalCursor: colors.cursor,
            terminalSelection: colors.selection,
            terminalAnsi: ansi,
            paper: targetPaper,
            plate: targetRaised,
            ink: targetInk,
            accent: targetAccent,
            stateHover: targetHover,
            stateSelected: targetSelected,
            statePressed: targetPressed,
            text: newText,
            muted: newMuted,
            danger: newDanger,
            success: newSuccess,
            warning: newWarning,
            gitAdded: newSuccess,
            gitModified: newGitModified,
            gitDeleted: newDanger,
            gitRenamed: newGitRenamed,
            // CSS hex strings: Canvas/graph items consume these directly.
            gitGraph: [
                hexOf(newGitModified), hexOf(newSuccess), hexOf(newDanger),
                hexOf(newGitRenamed), hexOf(newAccentLane),
                hexOf(newWarning), hexOf(newTextLane), hexOf(newMuted)
            ],
            dangerText: contrastRatio("#10131a", newDanger)
                        >= contrastRatio("#ffffff", newDanger) ? "#10131a" : "#ffffff"
        }
    }

    function applyScheme(colors) {
        if (!colors) {
            _overrideScheme = null
            return
        }
        const next = _resolveScheme(colors, dark)
        if (next)
            _overrideScheme = next
    }

    Behavior on paper { ColorAnimation { duration: theme.colorAnimMs } }
    Behavior on plate { ColorAnimation { duration: theme.colorAnimMs } }
    Behavior on ink { ColorAnimation { duration: theme.colorAnimMs } }
    Behavior on accent { ColorAnimation { duration: theme.colorAnimMs } }
    Behavior on stateHover { ColorAnimation { duration: theme.colorAnimMs } }
    Behavior on stateSelected { ColorAnimation { duration: theme.colorAnimMs } }
    Behavior on statePressed { ColorAnimation { duration: theme.colorAnimMs } }
    Behavior on terminalBackdrop { ColorAnimation { duration: theme.colorAnimMs } }
    Behavior on terminalForeground { ColorAnimation { duration: theme.colorAnimMs } }
    Behavior on terminalCursor { ColorAnimation { duration: theme.colorAnimMs } }
    Behavior on terminalSelection { ColorAnimation { duration: theme.colorAnimMs } }
    Behavior on text { ColorAnimation { duration: theme.colorAnimMs } }
    Behavior on muted { ColorAnimation { duration: theme.colorAnimMs } }
    Behavior on danger { ColorAnimation { duration: theme.colorAnimMs } }
    Behavior on dangerText { ColorAnimation { duration: theme.colorAnimMs } }
    Behavior on success { ColorAnimation { duration: theme.colorAnimMs } }
    Behavior on warning { ColorAnimation { duration: theme.colorAnimMs } }
    Behavior on gitAdded { ColorAnimation { duration: theme.colorAnimMs } }
    Behavior on gitModified { ColorAnimation { duration: theme.colorAnimMs } }
    Behavior on gitDeleted { ColorAnimation { duration: theme.colorAnimMs } }
    Behavior on gitRenamed { ColorAnimation { duration: theme.colorAnimMs } }
}
