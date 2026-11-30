import QtQuick
import SpanTui

// No remove Transition: keeping dying delegates alive queues rapid re-expands
// behind pending removes and stalls the chevron for 1-2s.
DesktopListView {
    id: root

    property int itemHeight: Theme.sizeMd
    property int itemPadX: Theme.spaceMd

    clip: true
    spacing: 0
    cacheBuffer: Math.max(Theme.sizeSm * 16, 320)
    boundsBehavior: Flickable.StopAtBounds
}
