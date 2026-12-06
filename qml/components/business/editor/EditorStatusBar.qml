import QtQuick
import SpanTui

Item {
    id: root

    property string displayPath: ""
    property int cursorLine: 1
    property int cursorColumn: 1
    property int selectionLength: 0
    property int tabWidth: 4
    property string encoding: "UTF-8"
    property string lineEnding: "LF"
    property int gitAdditions: 0
    property int gitDeletions: 0

    signal goToLineRequested()
    signal cycleTabWidthRequested()

    readonly property real renderDpr: PixelGrid.safeDpr(Screen.devicePixelRatio)
    readonly property real edgeMargin: PixelGrid.snapSize(Theme.spaceMd + Theme.spaceSm, renderDpr)
    readonly property real itemPadX: PixelGrid.snapSize(Theme.spaceSm + Theme.thumbInset, renderDpr)
    readonly property real pillHeight: PixelGrid.snapSize(Theme.sizeSm, renderDpr)
    readonly property real dividerHeight: PixelGrid.snapSize(12, renderDpr) // style-ok: status bar vertical divider height

    readonly property rect latinCapInk: auxMetrics.tightBoundingRect("UTF8")
    readonly property rect posSampleInk: auxMetrics.tightBoundingRect(qsTr("Ln %1, Col %2").arg(8).arg(8))
    readonly property rect tabSampleInk: auxMetrics.tightBoundingRect(qsTr("Spaces: %1").arg(4))
    readonly property rect selSampleInk: auxMetrics.tightBoundingRect(qsTr("%1 selected").arg(8))

    height: PixelGrid.snapSize(Theme.sizeMd, renderDpr)

    FontMetrics {
        id: auxMetrics
        font: Appearance.uiAuxFont(Theme.uiSm, Appearance.fontRevision)
    }

    function inkY(inkRect: rect, textBaselineOffset: real): real {
        return PixelGrid.snap(
            root.height / 2 - textBaselineOffset - inkRect.y - inkRect.height / 2,
            root.renderDpr)
    }

    Rectangle {
        anchors.fill: parent
        color: Theme.surfaceRaised
        z: Theme.zBelow
    }

    PixelLine {
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        devicePixelRatio: root.renderDpr
        lineColor: Theme.separator
        opacity: Theme.fadeSm
    }

    UiText {
        id: pathLabel
        anchors.left: parent.left
        anchors.leftMargin: root.edgeMargin
        anchors.right: diffStat.visible ? diffStat.left : rightCluster.left
        anchors.rightMargin: Theme.spaceMd
        y: root.inkY(root.latinCapInk, baselineOffset)
        text: root.displayPath
        size: "sm"
        tone: "muted"
        elide: Text.ElideMiddle
    }

    DiffStat {
        id: diffStat
        visible: root.gitAdditions > 0 || root.gitDeletions > 0
        anchors.right: rightCluster.left
        anchors.rightMargin: visible ? Theme.spaceMd : 0
        anchors.verticalCenter: parent.verticalCenter
        additions: root.gitAdditions
        deletions: root.gitDeletions
        px: Theme.uiSm
    }

    Row {
        id: rightCluster
        anchors.right: parent.right
        anchors.rightMargin: root.edgeMargin
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        spacing: Theme.spaceSm

        Item {
            visible: root.selectionLength > 0
            width: selLabel.implicitWidth + root.itemPadX * 2
            height: root.height

            UiText {
                id: selLabel
                x: root.itemPadX
                y: root.inkY(root.selSampleInk, baselineOffset)
                text: qsTr("%1 selected").arg(root.selectionLength)
                size: "sm"
                tone: "muted"
            }
        }

        PixelLine {
            visible: root.selectionLength > 0
            vertical: true
            anchors.verticalCenter: parent.verticalCenter
            height: root.dividerHeight
            devicePixelRatio: root.renderDpr
            lineColor: Theme.border
            opacity: Theme.fadeMd
        }

        Item {
            width: posLabel.implicitWidth + root.itemPadX * 2
            height: root.height

            HoverHandler {
                id: posHover
                cursorShape: Qt.PointingHandCursor
            }
            TapHandler {
                onTapped: root.goToLineRequested()
            }
            CrispSurface {
                anchors.centerIn: parent
                width: parent.width
                height: root.pillHeight
                visible: posHover.hovered
                devicePixelRatio: root.renderDpr
                radius: Theme.radiusXs
                elevation: "none"
                strokeEnabled: false
                fillTopColor: Theme.hover
                fillMiddleColor: fillTopColor
                fillBottomColor: fillTopColor
            }
            UiText {
                id: posLabel
                x: root.itemPadX
                y: root.inkY(root.posSampleInk, baselineOffset)
                text: qsTr("Ln %1, Col %2").arg(root.cursorLine).arg(root.cursorColumn)
                size: "sm"
                color: posHover.hovered ? Theme.text : Theme.muted
            }
            HoverTip {
                shown: posHover.hovered
                text: qsTr("Go to line")
            }
        }

        PixelLine {
            vertical: true
            anchors.verticalCenter: parent.verticalCenter
            height: root.dividerHeight
            devicePixelRatio: root.renderDpr
            lineColor: Theme.border
            opacity: Theme.fadeMd
        }

        Item {
            width: tabLabel.implicitWidth + root.itemPadX * 2
            height: root.height

            HoverHandler {
                id: tabHover
                cursorShape: Qt.PointingHandCursor
            }
            TapHandler {
                onTapped: root.cycleTabWidthRequested()
            }
            CrispSurface {
                anchors.centerIn: parent
                width: parent.width
                height: root.pillHeight
                visible: tabHover.hovered
                devicePixelRatio: root.renderDpr
                radius: Theme.radiusXs
                elevation: "none"
                strokeEnabled: false
                fillTopColor: Theme.hover
                fillMiddleColor: fillTopColor
                fillBottomColor: fillTopColor
            }
            UiText {
                id: tabLabel
                x: root.itemPadX
                y: root.inkY(root.tabSampleInk, baselineOffset)
                text: qsTr("Spaces: %1").arg(root.tabWidth)
                size: "sm"
                color: tabHover.hovered ? Theme.text : Theme.muted
            }
            HoverTip {
                shown: tabHover.hovered
                text: qsTr("Toggle tab width")
            }
        }

        PixelLine {
            vertical: true
            anchors.verticalCenter: parent.verticalCenter
            height: root.dividerHeight
            devicePixelRatio: root.renderDpr
            lineColor: Theme.border
            opacity: Theme.fadeMd
        }

        Item {
            width: encLabel.implicitWidth + root.itemPadX * 2
            height: root.height

            UiText {
                id: encLabel
                x: root.itemPadX
                y: root.inkY(root.latinCapInk, baselineOffset)
                text: root.encoding
                size: "sm"
                tone: "muted"
            }
        }

        PixelLine {
            vertical: true
            anchors.verticalCenter: parent.verticalCenter
            height: root.dividerHeight
            devicePixelRatio: root.renderDpr
            lineColor: Theme.border
            opacity: Theme.fadeMd
        }

        Item {
            width: eolLabel.implicitWidth + root.itemPadX
            height: root.height

            UiText {
                id: eolLabel
                x: root.itemPadX
                y: root.inkY(root.latinCapInk, baselineOffset)
                text: root.lineEnding
                size: "sm"
                tone: "muted"
            }
        }
    }
}
