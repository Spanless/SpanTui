import QtQuick
import QtQuick.Controls
import SpanTui

ItemDelegate {
    id: row

    required property int index
    required property var modelData
    required property Item combo
    property real trailingWidth: 0
    default property alias trailing: trailingCell.data

    readonly property bool current: combo.currentIndex >= 0
                                    && combo.filteredSourceIndex[index] === combo.currentIndex
    readonly property bool onFill: down || highlighted
    property real fillMix: onFill ? 1 : 0
    Behavior on fillMix { NumberAnimation { duration: Theme.durHover } }

    width: combo.listWidth
    height: Theme.sizeMd
    highlighted: combo.highlightedIndex === index
    hoverEnabled: true
    onHoveredChanged: if (hovered && combo.highlightedIndex !== index)
                          combo.highlightedIndex = index
    // Zero padding: Basic ItemDelegate padding clips glyph ascenders.
    padding: 0
    onClicked: combo.pickIndex(index)

    contentItem: Item {
        clip: true

        Icon {
            id: checkMark
            anchors.left: parent.left
            anchors.leftMargin: Theme.spaceSm
            anchors.verticalCenter: parent.verticalCenter
            name: "check"
            size: Theme.iconSm
            color: Theme.text
            opacity: row.current ? 1 : 0
        }

        ProgramIcon {
            id: programIcon
            visible: path.length > 0
            anchors.left: checkMark.right
            anchors.leftMargin: Theme.spaceSm
            anchors.verticalCenter: parent.verticalCenter
            path: row.combo.itemProgramIconForIndex
                  ? row.combo.itemProgramIconForIndex(row.index, row.modelData) || ""
                  : ""
            size: Theme.iconSm
        }

        FadeText {
            anchors.left: parent.left
            anchors.right: trailingCell.visible ? trailingCell.left : parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.leftMargin: Theme.spaceSm * 2 + Theme.iconSm
                                + (programIcon.visible ? Theme.iconSm + Theme.spaceSm : 0)
            anchors.rightMargin: Theme.spaceMd
            text: row.combo.itemTextForIndex(row.index, row.modelData)
            size: "md"
            color: Theme.text
            fadeColor: row.down ? Theme.accentOnOverlayPressed
                       : Theme.mix(Theme.overlaySurface, Theme.accentOnOverlay, row.fillMix)
        }

        Item {
            id: trailingCell
            visible: row.trailingWidth > 0
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.rightMargin: Theme.spaceMd
            width: row.trailingWidth
            clip: true
        }
    }

    background: CrispSurface {
        devicePixelRatio: row.combo.renderDpr
        radius: Theme.radiusSm
        fillEnabled: row.onFill
        fillTopColor: row.down ? Theme.accentOnOverlayPressed : Theme.accentOnOverlay
        fillMiddleColor: fillTopColor
        fillBottomColor: fillTopColor
        strokeEnabled: false
        shadowEnabled: false
    }
}
