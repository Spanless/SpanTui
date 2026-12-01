pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SpanTui

RowLayout {
    id: root

    property string title: ""
    property bool running: false
    property bool busy: false
    property bool focused: false
    property bool branchAvailable: false
    property string branchName: ""
    property int diffAdditions: 0
    property int diffDeletions: 0
    property bool branchMenuOpen: false
    property string sessionId: ""
    property RemoteSystemMonitor remoteMonitor: null

    signal branchClicked(Item anchor)
    signal resourceDetailOpening()

    function dismissResources(): void {
        resourceStrip.dismiss()
    }

    readonly property color statusColor: !root.running ? Theme.muted
                                         : root.busy ? Theme.success : Theme.text
    spacing: Theme.spaceSm

    // Budget from natural widths only (and ResourceStrip.fitWidth ratchet) so collapsing
    // never shrinks its own measurement and loops.
    readonly property real titleFloor: Math.min(titleText.implicitWidth, Theme.dialogSm / 4)
    readonly property real dividerSpan: spacing + Theme.spaceSm * 2 + statusDivider.implicitWidth
    readonly property real baseNeed: statusIcon.implicitWidth + spacing + titleFloor
    readonly property string branchLabel: root.branchName.length > 0 ? root.branchName : qsTr("HEAD")
    readonly property real branchNeed: branchAvailable ? spacing + branchButton.naturalWidth + dividerSpan : 0
    readonly property bool diffOn: branchAvailable && (diffAdditions > 0 || diffDeletions > 0)
    readonly property real diffNeed: diffOn ? spacing + diffStat.implicitWidth : 0
    readonly property real resourceNeed: resourceStrip.active
                                         ? spacing + resourceStrip.fitWidth + dividerSpan : 0
    readonly property bool resourcesFit: baseNeed + branchNeed + diffNeed + resourceNeed <= width
    readonly property bool diffShown: diffOn && baseNeed + branchNeed + diffNeed <= width
    readonly property real branchRoom: width - baseNeed - dividerSpan - spacing
                                       - (diffShown ? diffNeed : 0)
                                       - (resourceStrip.shown ? resourceNeed : 0)
    readonly property bool branchShown: branchAvailable && branchRoom >= branchButton.controlSize
    readonly property bool branchTruncated: branchRoom < branchButton.naturalWidth

    Icon {
        id: statusIcon
        name: "terminal"
        size: Theme.iconSm
        color: root.statusColor
    }
    UiText {
        id: titleText
        Layout.fillWidth: true
        size: "md"
        color: root.statusColor
        shimmer: root.busy
        text: root.title
        elide: Text.ElideRight
        verticalAlignment: Text.AlignVCenter
    }
    ChromeButton {
        id: branchButton
        size: "sm"
        kind: root.branchMenuOpen ? "selected" : "ghost"
        iconName: "git-branch"
        visible: root.branchShown
        text: root.branchLabel
        maxWidth: Math.max(controlSize, root.branchRoom)
        tip: root.branchTruncated ? root.branchLabel : ""
        onClicked: root.branchClicked(this)
    }
    DiffStat {
        id: diffStat
        Layout.alignment: Qt.AlignVCenter
        visible: root.diffShown
        additions: root.diffAdditions
        deletions: root.diffDeletions
    }
    PixelLine {
        vertical: true
        Layout.alignment: Qt.AlignVCenter
        Layout.leftMargin: Theme.spaceSm
        Layout.rightMargin: Theme.spaceSm
        Layout.preferredWidth: implicitWidth
        Layout.preferredHeight: Theme.iconSm
        visible: root.branchShown && resourceStrip.shown
    }
    Item {
        id: metricsSlot
        clip: true
        visible: Layout.preferredWidth > 0
        Layout.fillHeight: true
        Layout.preferredWidth: resourceStrip.shown ? resourceStrip.implicitWidth : 0
        Behavior on Layout.preferredWidth {
            NumberAnimation {
                duration: Theme.durFast
                easing.type: Easing.OutCubic
            }
        }
        ResourceStrip {
            id: resourceStrip
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            server: root.remoteMonitor
            sessionId: root.sessionId
            running: root.running
            focused: root.focused
            collapsed: active && !root.resourcesFit
            onDetailOpening: root.resourceDetailOpening()
            opacity: shown ? 1 : 0
            visible: opacity > 0.01
            Behavior on opacity {
                NumberAnimation { duration: Theme.durFast }
            }
        }
    }
    PixelLine {
        id: statusDivider
        vertical: true
        Layout.alignment: Qt.AlignVCenter
        Layout.leftMargin: Theme.spaceSm
        Layout.rightMargin: Theme.spaceSm
        Layout.preferredWidth: implicitWidth
        Layout.preferredHeight: Theme.iconSm
        visible: root.branchShown || resourceStrip.shown
    }
}
