pragma ComponentBehavior: Bound

import QtQuick
import SpanTui

Item {
    id: root

    property real devicePixelRatio: PixelGrid.safeDpr(Screen.devicePixelRatio)
    property real radius: 0
    property real topLeftRadius: radius
    property real topRightRadius: radius
    property real bottomRightRadius: radius
    property real bottomLeftRadius: radius

    property string elevation: "none"
    readonly property bool _sunken: elevation === "sunken"
    readonly property bool _raised: elevation === "raised"
    readonly property bool _floating: elevation === "floating"
    property bool focusRing: false

    property bool fillEnabled: true
    property bool strokeEnabled: focusRing || _raised || _floating
    property bool shadowEnabled: focusRing || _raised || _floating
    property real shapeInsetPx: 0
    property real strokeWidthPx: 1
    property real strokeStrength: 1

    property color fillTopColor: _sunken ? Theme.surfaceInset
                                 : _raised ? Theme.raisedFillTop
                                 : _floating ? Theme.overlaySurface
                                 : "transparent"
    property color fillMiddleColor: _raised ? Theme.raisedFill : fillTopColor
    property color fillBottomColor: fillMiddleColor
    property color strokeColor: focusRing ? Theme.accent
                                : _raised ? Theme.raisedRim
                                : _floating ? Theme.floatingRim
                                : "transparent"
    property color shadowColor: focusRing ? Theme.accent
                                : _raised ? Theme.shadowRaised
                                : _floating ? Theme.shadowFloating
                                : "transparent"
    // Gaussian sigma in physical px (~3x visible falloff, not CSS blur radius).
    property real shadowBlurPx: focusRing ? Theme.focusRingBlurPx
                                : _raised ? Theme.raisedShadowBlur * devicePixelRatio
                                : _floating ? Theme.floatingShadowBlur * devicePixelRatio
                                : 4
    property real shadowOffsetYPx: focusRing ? 0
                                   : _raised ? Theme.raisedShadowOffsetY * devicePixelRatio
                                   : _floating ? Theme.floatingShadowOffsetY * devicePixelRatio
                                   : 2
    property real shadowStrength: focusRing ? Theme.focusRingStrength : 1

    readonly property real hairline: PixelGrid.hairline(devicePixelRatio)
    readonly property real shadowPaddingPx: shadowEnabled
                                                 ? Math.ceil(shadowBlurPx * 3 + Math.abs(shadowOffsetYPx))
                                                 : 0
    // +1 physical px pad: half-pixel far edges (e.g. 150% DPR) round outward past
    // an unpadded quad, clipping the bottom/right rim.
    readonly property real quadPaddingPx: shadowPaddingPx + 1
    property bool _shaderError: false
    property string _shaderLog: ""
    function markShaderError(text: string): void {
        _shaderLog = text
        _shaderError = true
    }
    readonly property bool softwareRenderer: GraphicsInfo.api === GraphicsInfo.Software
    readonly property bool fallbackActive: softwareRenderer || _shaderError
    readonly property string shaderLog: _shaderLog

    readonly property bool _hasPaint: root.visible && root.opacity > 0
                                      && (root.fillEnabled || root.strokeEnabled
                                          || root.shadowEnabled)
    readonly property bool _flatSolidRect: root._hasPaint
                                           && root.fillEnabled
                                           && !root.strokeEnabled
                                           && !root.shadowEnabled
                                           && root.shapeInsetPx <= 0
                                           && root.topLeftRadius <= 0
                                           && root.topRightRadius <= 0
                                           && root.bottomRightRadius <= 0
                                           && root.bottomLeftRadius <= 0
                                           && root.fillTopColor.a >= 1.0
                                           && Qt.colorEqual(root.fillTopColor, root.fillMiddleColor)
                                           && Qt.colorEqual(root.fillMiddleColor, root.fillBottomColor)

    readonly property bool gpuActive: root._hasPaint && !root.fallbackActive
                                      && !root._flatSolidRect

    Loader {
        id: gpuSurfaceLoader
        anchors.fill: parent
        anchors.margins: -root.quadPaddingPx / root.devicePixelRatio
        active: root.gpuActive
        sourceComponent: gpuSurfaceComponent
    }

    Loader {
        anchors.fill: parent
        active: root._flatSolidRect
                || (root.fallbackActive && root._hasPaint
                    && (root.fillEnabled || root.strokeEnabled))
        sourceComponent: root._flatSolidRect ? flatRectComponent : fallbackRectComponent
    }

    Component {
        id: gpuSurfaceComponent
        ShaderEffect {
            blending: true

            property vector2d quadSizePx: Qt.vector2d(width * root.devicePixelRatio,
                                                      height * root.devicePixelRatio)
            property vector2d shapeSizePx: Qt.vector2d(root.width * root.devicePixelRatio,
                                                       root.height * root.devicePixelRatio)
            property vector4d cornerRadiiPx: Qt.vector4d(
                root.topLeftRadius * root.devicePixelRatio,
                root.topRightRadius * root.devicePixelRatio,
                root.bottomRightRadius * root.devicePixelRatio,
                root.bottomLeftRadius * root.devicePixelRatio)
            property real shapeInsetPx: root.shapeInsetPx
            property real strokeWidthPx: root.strokeWidthPx
            property real fillEnabledValue: root.fillEnabled ? 1 : 0
            property real strokeEnabledValue: root.strokeEnabled ? 1 : 0
            property real strokeStrengthValue: root.strokeStrength
            property real shadowEnabledValue: root.shadowEnabled ? 1 : 0
            property real shadowBlurPx: root.shadowBlurPx
            property real shadowOffsetYPx: root.shadowOffsetYPx
            property real shadowStrengthValue: root.shadowStrength
            property color fillTopColor: root.fillTopColor
            property color fillMiddleColor: root.fillMiddleColor
            property color fillBottomColor: root.fillBottomColor
            property color strokeColor: root.strokeColor
            property color shadowColor: root.shadowColor

            vertexShader: "qrc:/shaders/crisp_surface.vert.qsb"
            fragmentShader: "qrc:/shaders/crisp_surface.frag.qsb"

            function syncStatus(): void {
                if (status === ShaderEffect.Error) {
                    Qt.callLater(root.markShaderError, log)
                } else if (log.length > 0) {
                    root._shaderLog = log
                }
            }
            onStatusChanged: syncStatus()
            Component.onCompleted: syncStatus()
        }
    }

    Component {
        id: flatRectComponent
        Rectangle {
            color: root.fillMiddleColor
        }
    }

    Component {
        id: fallbackRectComponent
        Rectangle {
            color: root.fillEnabled ? root.fillMiddleColor : "transparent"
            topLeftRadius: root.topLeftRadius
            topRightRadius: root.topRightRadius
            bottomRightRadius: root.bottomRightRadius
            bottomLeftRadius: root.bottomLeftRadius
            border.width: root.strokeEnabled ? root.hairline : 0
            border.color: Qt.rgba(root.strokeColor.r,
                                  root.strokeColor.g,
                                  root.strokeColor.b,
                                  root.strokeColor.a * Math.max(0, Math.min(1, root.strokeStrength)))
            antialiasing: true
            gradient: root.fillEnabled ? fallbackGradient : null

            Gradient {
                id: fallbackGradient
                GradientStop { position: 0.0; color: root.fillTopColor }
                GradientStop { position: 0.54; color: root.fillMiddleColor }
                GradientStop { position: 1.0; color: root.fillBottomColor }
            }
        }
    }
}
