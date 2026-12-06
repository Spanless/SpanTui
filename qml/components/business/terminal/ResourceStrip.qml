pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SpanTui

Item {
    id: root

    property RemoteSystemMonitor server: null
    property string sessionId: ""
    property bool running: false
    property bool focused: false
    property bool pinned: false
    property bool collapsed: false

    // Window.window is an Item attached property: read on root, not inside Connections.
    readonly property Window hostWindow: Window.window
    readonly property bool windowVisible: hostWindow !== null
                                          && hostWindow.visible
                                          && hostWindow.visibility !== Window.Minimized
                                          && hostWindow.visibility !== Window.Hidden
    readonly property bool remote: server !== null
    readonly property bool active: running && (focused || pinned)
    readonly property bool wanted: active && !collapsed
    readonly property bool consuming: wanted && windowVisible
    readonly property bool localConsuming: consuming && !remote && sessionId.length > 0
    readonly property bool sampled: perf.memoryBytes !== undefined
    readonly property bool shown: wanted && (remote ? server.available : sampled)

    signal detailOpening()

    implicitWidth: pill.implicitWidth
    implicitHeight: pill.implicitHeight

    function formatMemory(bytes) {
        const value = Number(bytes || 0)
        if (value < 1024)
            return qsTr("%1 B").arg(Math.round(value))
        if (value < 1048576)
            return qsTr("%1 KB").arg((value / 1024).toFixed(value < 10240 ? 1 : 0))
        if (value < 1073741824)
            return qsTr("%1 MB").arg((value / 1048576).toFixed(value < 10485760 ? 1 : 0))
        return qsTr("%1 GB").arg((value / 1073741824).toFixed(2))
    }
    function formatRate(bytesPerSecond) {
        return qsTr("%1/s").arg(formatMemory(bytesPerSecond))
    }
    function formatPercent(value) {
        return qsTr("%1%").arg(Math.round(Math.max(0, value)))
    }
    function levelOf(percent) {
        return percent >= 85 ? 2 : percent >= 60 ? 1 : 0
    }
    function levelColor(level) {
        return level >= 2 ? Theme.danger : level === 1 ? Theme.warning : Theme.success
    }
    function toneOf(level) {
        return level >= 2 ? "danger" : level === 1 ? "warning" : "default"
    }
    function figureTone(level) {
        return level >= 2 ? "danger" : level === 1 ? "warning" : "success"
    }

    component LoadBar: Rectangle {
        property real percent: 0
        readonly property color fillColor: root.levelColor(root.levelOf(percent))
        Layout.alignment: Qt.AlignVCenter
        Layout.preferredWidth: Theme.sizeMd * 2
        Layout.preferredHeight: Theme.spaceSm + 2
        radius: height / 2
        color: Theme.withAlpha(fillColor, Theme.fadeSm)
        Rectangle {
            readonly property real share: Math.max(0, Math.min(1, parent.percent / 100))
            width: share > 0 ? Math.max(parent.height, parent.width * share) : 0
            height: parent.height
            radius: parent.radius
            color: parent.fillColor
        }
    }

    component Metric: Row {
        id: metric
        property alias label: labelText.text
        property alias labelColor: labelText.color
        property alias value: valueText.text
        property alias valueTone: valueText.tone
        property real widest: 0
        spacing: Theme.spaceSm
        UiText {
            id: labelText
            size: "sm"
            anchors.verticalCenter: parent.verticalCenter
        }
        UiText {
            id: valueText
            size: "sm"
            anchors.verticalCenter: parent.verticalCenter
            width: Math.max(implicitWidth, metric.widest)
            onImplicitWidthChanged: metric.widest = Math.max(metric.widest, implicitWidth)
        }
    }

    property RemoteSystemMonitor consumedServer: null
    function syncConsumers(): void {
        const want = active && !collapsed && windowVisible
        const wantLocal = want && server === null && sessionId.length > 0
        ResourceMonitor.setConsumerVisible(root, wantLocal, wantLocal ? sessionId : "")
        if (consumedServer && consumedServer !== server)
            consumedServer.setConsumerVisible(root, false)
        consumedServer = server
        if (server)
            server.setConsumerVisible(root, want)
    }
    function dismiss(): void {
        pinned = false
        detail.close()
    }
    onConsumingChanged: {
        syncConsumers()
        refreshPerf()
    }
    onLocalConsumingChanged: syncConsumers()
    onWantedChanged: refreshPerf()
    // Hold last shownWidth so collapsing does not shrink fitWidth and flip-flop the header;
    // Qt.callLater breaks the synchronous shown -> collapsed -> fitWidth binding loop.
    property real shownWidth: 0
    readonly property real fitWidth: shownWidth > 0 ? shownWidth : implicitWidth
    function noteFitWidth() {
        if (shown)
            shownWidth = implicitWidth
    }
    onImplicitWidthChanged: Qt.callLater(noteFitWidth)
    onShownChanged: {
        if (shown) {
            Qt.callLater(noteFitWidth)
        } else {
            cpuMetric.widest = 0
            memoryMetric.widest = 0
        }
    }
    onServerChanged: {
        syncConsumers()
        refreshPerf()
    }
    onRunningChanged: if (!running)
                          dismiss()
    onCollapsedChanged: if (collapsed)
                            dismiss()
    Component.onCompleted: {
        syncConsumers()
        refreshPerf()
    }
    Component.onDestruction: {
        ResourceMonitor.setConsumerVisible(root, false)
        if (consumedServer)
            consumedServer.setConsumerVisible(root, false)
    }

    // Refreshed imperatively per sample: qmlcachegen drops unused-local dependency reads in bindings.
    readonly property var emptyPerf: ({})
    property var perf: emptyPerf
    function refreshPerf(): void {
        if (!wanted || server || sessionId.length === 0) {
            if (perf !== emptyPerf)
                perf = emptyPerf
            return
        }
        const next = ResourceMonitor.sessionMetrics(sessionId)
        if (next.memoryBytes === undefined) {
            if (perf !== emptyPerf)
                perf = emptyPerf
            return
        }
        perf = next
    }
    onSessionIdChanged: {
        syncConsumers()
        refreshPerf()
    }
    readonly property real cpuPercent: remote ? server.cpuPercent : Number(perf.cpuPercent || 0)
    readonly property real memoryBytes: remote ? Math.max(0, server.memoryUsedBytes)
                                               : Number(perf.memoryBytes || 0)
    readonly property real memoryTotal: remote ? server.memoryTotalBytes : ResourceMonitor.physicalMemoryBytes
    readonly property real memoryPercent: memoryTotal > 0 ? 100 * memoryBytes / memoryTotal : 0
    readonly property real diskPercent: remote && server.diskTotalBytes > 0
                                        ? 100 * Math.max(0, server.diskUsedBytes) / server.diskTotalBytes : 0
    readonly property int cpuLevel: levelOf(cpuPercent)
    readonly property int memoryLevel: levelOf(memoryPercent)
    readonly property int level: Math.max(cpuLevel, memoryLevel)
    readonly property string memoryText: remote ? formatPercent(memoryPercent) : formatMemory(memoryBytes)

    ChromeButton {
        id: pill
        size: "sm"
        kind: detail.opened ? "selected" : "ghost"
        tip: root.remote ? qsTr("Server resources") : qsTr("Terminal resources")
        implicitWidth: readout.implicitWidth + labelPad * 2
        onClicked: {
            if (!detail.opened)
                root.detailOpening()
            detail.openBelow(this)
        }

        Row {
            id: readout
            anchors.centerIn: parent
            spacing: Theme.spaceMd

            Rectangle {
                readonly property real dotSize: Theme.spaceSm + 2
                anchors.verticalCenter: parent.verticalCenter
                width: dotSize
                height: dotSize
                radius: dotSize / 2
                color: root.levelColor(root.level)
            }
            Metric {
                id: cpuMetric
                anchors.verticalCenter: parent.verticalCenter
                label: qsTr("CPU")
                labelColor: pill.fg
                value: root.formatPercent(root.cpuPercent)
                valueTone: root.toneOf(root.cpuLevel)
            }
            Metric {
                id: memoryMetric
                anchors.verticalCenter: parent.verticalCenter
                label: qsTr("Mem")
                labelColor: pill.fg
                value: root.memoryText
                valueTone: root.toneOf(root.memoryLevel)
            }
            Icon {
                anchors.verticalCenter: parent.verticalCenter
                name: detail.opened ? "chevron-up" : "chevron-down"
                size: pill.iconSize
                color: pill.fg
                hovered: pill.hovered
                pressed: pill.down
                active: detail.opened
            }
        }
    }

    readonly property string widestPercent: formatPercent(100)
    readonly property string widestMemory: qsTr("%1 GB").arg("88.88")
    readonly property string widestRate: formatRate(888.8 * 1024)

    AnchorPopup {
        id: detail
        property real widest: 0
        property bool preparing: false
        readonly property real contentImplicitWidth: detailLoader.item ? detailLoader.item.implicitWidth : 0
        popupWidth: Math.max(widest, Math.ceil(contentImplicitWidth))
        heading: root.remote ? qsTr("Server resources") : qsTr("Terminal resources")
        alignRight: true
        autoSizeToContent: false
        width: implicitWidth
        height: implicitHeight
        // focus: false avoids stealing focus back when an outside click activates another pane.
        focus: false
        closeOnEscape: false
        closeOnOutside: !root.pinned
        followAnchor: !root.pinned
        z: root.pinned ? Theme.zBelow : 0
        onOpening: {
            preparing = true
            widest = Math.ceil(contentImplicitWidth)
        }
        onOpened: preparing = false
        onVisibleChanged: if (!visible)
                              preparing = false
        onPopupClosed: {
            preparing = false
            root.pinned = false
        }

        contentItem: Loader {
            id: detailLoader
            active: detail.visible || detail.preparing
            sourceComponent: detailContent
        }
    }

    Component {
        id: detailContent
        ColumnLayout {
            id: table
            readonly property bool showNetwork: root.remote && root.server.networkAvailable
            readonly property bool showDisk: root.remote && root.server.diskTotalBytes > 0
            spacing: Theme.spaceSm
            onImplicitWidthChanged: if (detail.visible)
                                        detail.widest = Math.max(detail.widest, Math.ceil(implicitWidth))

            UiText {
                id: valueProbe
                visible: false
                emphasis: true
                text: root.remote ? root.widestPercent : root.widestMemory
            }
            UiText { id: rateProbe; visible: false; text: "↓ " + root.widestRate }

            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: Theme.spaceLg
                Layout.rightMargin: Theme.spaceMd
                Layout.topMargin: Theme.spaceSm
                spacing: Theme.spaceSm
                Icon {
                    name: root.remote ? "server" : "terminal"
                    size: Theme.iconSm
                    color: Theme.accent
                }
                UiText {
                    Layout.fillWidth: true
                    text: detail.heading
                    emphasis: true
                    elide: Text.ElideRight
                }
                ChromeButton {
                    size: "sm"
                    kind: root.pinned ? "selected" : "ghost"
                    iconName: "pin"
                    text: root.pinned ? qsTr("Pinned") : qsTr("Pin")
                    tip: root.pinned ? qsTr("Unpin resource panel") : qsTr("Pin resource panel")
                    onClicked: root.pinned = !root.pinned
                }
            }

            PixelLine {
                Layout.fillWidth: true
                lineColor: Theme.separator
                opacity: Theme.fadeSm
            }

            GridLayout {
                Layout.fillWidth: true
                Layout.leftMargin: Theme.spaceLg
                Layout.rightMargin: Theme.spaceLg
                Layout.bottomMargin: Theme.spaceMd
                columns: 4
                columnSpacing: Theme.spaceMd
                rowSpacing: Theme.spaceSm

                UiText { tone: "muted"; text: qsTr("CPU") }
                UiText {
                    Layout.minimumWidth: valueProbe.implicitWidth
                    horizontalAlignment: Text.AlignRight
                    emphasis: true
                    tone: root.figureTone(root.cpuLevel)
                    text: root.formatPercent(root.cpuPercent)
                }
                LoadBar { percent: root.cpuPercent }
                UiText {
                    tone: "muted"
                    text: root.remote
                          ? (root.server.loadAverage.length > 0 ? qsTr("Load %1").arg(root.server.loadAverage) : "")
                          : qsTr("Shell and its child processes")
                }
                UiText { tone: "muted"; text: qsTr("Memory") }
                UiText {
                    Layout.minimumWidth: valueProbe.implicitWidth
                    horizontalAlignment: Text.AlignRight
                    emphasis: true
                    tone: root.figureTone(root.memoryLevel)
                    text: root.remote ? root.formatPercent(root.memoryPercent) : root.formatMemory(root.memoryBytes)
                }
                LoadBar { percent: root.memoryPercent }
                UiText {
                    tone: "muted"
                    text: root.memoryTotal > 0
                          ? qsTr("%1 / %2").arg(root.formatMemory(root.memoryBytes)).arg(root.formatMemory(root.memoryTotal))
                          : ""
                }
                UiText { visible: table.showNetwork; tone: "muted"; text: qsTr("Network") }
                Item { visible: table.showNetwork }
                Item { visible: table.showNetwork }
                Row {
                    visible: table.showNetwork
                    spacing: Theme.spaceMd
                    UiText {
                        width: Math.max(implicitWidth, rateProbe.implicitWidth)
                        tone: "success"
                        text: root.remote ? "↓ " + root.formatRate(root.server.rxBytesPerSecond) : ""
                    }
                    UiText {
                        width: Math.max(implicitWidth, rateProbe.implicitWidth)
                        tone: "accent"
                        text: root.remote ? "↑ " + root.formatRate(root.server.txBytesPerSecond) : ""
                    }
                }
                UiText { visible: table.showDisk; tone: "muted"; text: qsTr("Disk /") }
                UiText {
                    visible: table.showDisk
                    Layout.minimumWidth: valueProbe.implicitWidth
                    horizontalAlignment: Text.AlignRight
                    emphasis: true
                    tone: root.figureTone(root.levelOf(root.diskPercent))
                    text: root.formatPercent(root.diskPercent)
                }
                LoadBar {
                    visible: table.showDisk
                    percent: root.diskPercent
                }
                UiText {
                    visible: table.showDisk
                    tone: "muted"
                    text: root.remote
                          ? qsTr("%1 / %2").arg(root.formatMemory(Math.max(0, root.server.diskUsedBytes)))
                                           .arg(root.formatMemory(root.server.diskTotalBytes))
                          : ""
                }
            }
        }
    }

    function placePinned(): void {
        if (pinned && detail.opened)
            detail.reposition()
    }
    Connections {
        target: root.server
        enabled: root.remote && root.consuming && root.pinned && detail.opened
        function onSampleChanged(): void { root.placePinned() }
    }
    Connections {
        target: ResourceMonitor
        enabled: !root.remote && root.wanted && root.windowVisible
        function onMetricsChanged(): void {
            root.refreshPerf()
            root.placePinned()
        }
    }
    Connections {
        target: root.hostWindow
        enabled: root.pinned && detail.opened
        function onWidthChanged(): void { root.placePinned() }
        function onHeightChanged(): void { root.placePinned() }
    }
}
