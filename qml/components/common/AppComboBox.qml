pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import SpanTui

Item {
    id: root

    property var model: []
    property int currentIndex: -1
    property bool filterable: true
    property bool editable: false
    property var currentValue: undefined
    property var valueText: function(value) { return String(value) }
    property var parseInput: null
    property string suffixText: ""
    property string displayText: editable && currentValue !== undefined
                                 ? valueText(currentValue)
                                 : (model && currentIndex >= 0 && currentIndex < model.length
                                    ? itemTextForIndex(currentIndex,
                                                       model[currentIndex])
                                    : "")
    property string placeholderText: ""
    property string leadingIcon: ""
    property string leadingProgramIcon: ""
    property bool warning: false
    property int maximumVisibleRows: 10
    property int highlightedIndex: -1
    property var itemTextForIndex: function(index, modelData) {
        return String(modelData)
    }
    property var itemProgramIconForIndex: null
    property Component delegate: defaultRow

    readonly property int count: model ? model.length : 0
    readonly property alias popup: comboPopup
    readonly property real listWidth: Math.max(
        0, comboPopup.availableWidth - Theme.spaceSm)

    signal activated(int index)
    signal submitted(var value)

    readonly property real renderDpr: PixelGrid.safeDpr(Screen.devicePixelRatio)

    implicitWidth: Theme.fieldMd
    implicitHeight: Theme.sizeMd
    opacity: enabled ? 1 : Theme.opacityDisabled

    Accessible.role: Accessible.ComboBox
    Accessible.name: root.displayText

    property string filterText: ""
    property bool _popupLoaded: false
    readonly property int _popupRowCount: popupListLoader.item ? popupListLoader.item.rowCount : 0
    readonly property var _filtered: {
        if (!root._popupLoaded)
            return { "items": [], "source": [] }
        const items = root.model || []
        var out = []
        var src = []
        var needle = root.filterText.toLowerCase()
        for (var i = 0; i < items.length; ++i) {
            if (needle.length === 0
                || root.itemTextForIndex(i, items[i])
                          .toLowerCase().indexOf(needle) >= 0) {
                out.push(items[i])
                src.push(i)
            }
        }
        return { "items": out, "source": src }
    }
    readonly property var filteredModel: _filtered.items
    readonly property var filteredSourceIndex: _filtered.source

    function sourceIndexFor(viewIndex) {
        return viewIndex >= 0 && viewIndex < filteredSourceIndex.length
               ? filteredSourceIndex[viewIndex] : -1
    }

    property bool _suppressCloseCommit: false

    function commitText(text) {
        const parsed = root.parseInput ? root.parseInput(text) : text
        if (parsed === undefined || parsed === null) {
            edit.text = root.displayText
            return false
        }
        root.submitted(parsed)
        return true
    }

    function pickIndex(viewIndex) {
        var src = sourceIndexFor(viewIndex)
        if (src < 0 || !root.model || src >= root.model.length)
            return
        root._suppressCloseCommit = true
        root.activated(src)
        if (root.editable)
            edit.text = root.valueText(root.model[src])
        comboPopup.close()
    }

    function openPopup() {
        comboPopup.openBelow(face)
    }

    Item {
        id: face
        anchors.fill: parent
        readonly property bool down: faceMouse.pressed

        CrispSurface {
            anchors.fill: parent
            devicePixelRatio: root.renderDpr
            radius: Theme.radiusSm
            elevation: root.editable ? "none" : "raised"
            focusRing: edit.activeFocus && !root.warning
            fillTopColor: root.editable
                          ? (edit.activeFocus ? Theme.raisedFill : Theme.surfaceInset)
                          : (faceMouse.pressed ? Theme.raisedFillPressed
                             : faceMouse.containsMouse ? Theme.raisedFillHover
                             : Theme.raisedFillTop)
            Behavior on fillTopColor { ColorAnimation { duration: Theme.durHover } }
            fillMiddleColor: root.editable
                             ? fillTopColor
                             : (faceMouse.pressed ? Theme.raisedFillPressed
                                : faceMouse.containsMouse ? Theme.raisedFillHover
                                : Theme.raisedFill)
            Behavior on fillMiddleColor { ColorAnimation { duration: Theme.durHover } }
            strokeEnabled: focusRing || root.warning || !root.editable
            strokeWidthPx: root.warning ? 1.5 : 1
            strokeColor: root.warning ? Theme.warning
                         : focusRing ? Theme.accent : Theme.buttonRim
        }

        Icon {
            id: leadIcon
            visible: root.leadingIcon.length > 0
            anchors.left: parent.left
            anchors.leftMargin: Theme.spaceMd
            anchors.verticalCenter: parent.verticalCenter
            name: root.leadingIcon
            size: Theme.iconSm
            color: Theme.muted
        }

        ProgramIcon {
            id: leadProgram
            visible: root.leadingIcon.length === 0 && root.leadingProgramIcon.length > 0
            anchors.left: parent.left
            anchors.leftMargin: Theme.spaceMd
            anchors.verticalCenter: parent.verticalCenter
            path: root.leadingProgramIcon
            size: Theme.iconSm
        }

        TextInput {
            id: edit
            anchors.left: leadIcon.visible ? leadIcon.right
                          : (leadProgram.visible ? leadProgram.right : parent.left)
            anchors.leftMargin: Theme.spaceMd
            anchors.right: suffix.visible ? suffixDivider.left
                          : (chevron.visible ? chevron.left : parent.right)
            anchors.rightMargin: Theme.spaceMd
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            readOnly: root.editable ? false
                      : (!comboPopup.opened || !root.filterable)
            clip: true
            selectByMouse: root.filterable || root.editable
            renderType: Text.QtRendering
            verticalAlignment: TextInput.AlignVCenter
            // Read-only face uses Text: TextInput centers CJK fallback ~2px higher than Text.
            color: readOnly ? "transparent" : Theme.text
            selectionColor: Theme.textSelection
            selectedTextColor: Theme.text
            font: Appearance.uiFont(Theme.uiMd, Appearance.fontRevision)

            HoverHandler {
                enabled: !edit.readOnly
                cursorShape: Qt.IBeamCursor
            }

            // Standalone Binding: `on text` triggers the raw-text style rule.
            Binding {
                target: edit
                property: "text"
                value: root.displayText
                when: root.editable ? !edit.activeFocus
                                    : (!comboPopup.opened || !root.filterable)
                restoreMode: Binding.RestoreNone
            }

            onActiveFocusChanged: {
                if (!root.editable)
                    return
                if (activeFocus) {
                    if (!comboPopup.opened)
                        root.openPopup()
                } else if (comboPopup.opened) {
                    comboPopup.close()
                } else if (text !== root.displayText) {
                    root.commitText(text)
                }
            }

            property bool highlightPicked: false

            function commit() {
                if (highlightPicked && root.highlightedIndex >= 0
                        && root._popupRowCount > 0) {
                    root.pickIndex(root.highlightedIndex)
                    return
                }
                if (!root.editable) {
                    if (root._popupRowCount > 0 && root.highlightedIndex >= 0)
                        root.pickIndex(root.highlightedIndex)
                    return
                }
                if (root.commitText(text)) {
                    root._suppressCloseCommit = true
                    comboPopup.close()
                }
            }

            onTextChanged: {
                if (comboPopup.opened && (root.filterable || root.editable)) {
                    root.filterText = text
                    root.highlightedIndex = root._popupRowCount > 0 ? 0 : -1
                    highlightPicked = false
                } else {
                    const self = edit
                    Qt.callLater(function() {
                        if (!comboPopup.opened)
                            self.cursorPosition = 0
                    })
                }
            }
            Keys.onUpPressed: {
                root.highlightedIndex = Math.max(0, root.highlightedIndex - 1)
                highlightPicked = true
            }
            Keys.onDownPressed: {
                root.highlightedIndex = Math.min(root._popupRowCount - 1,
                                                 root.highlightedIndex + 1)
                highlightPicked = true
            }
            Keys.onReturnPressed: edit.commit()
            Keys.onEnterPressed: edit.commit()
            Keys.onEscapePressed: {
                root._suppressCloseCommit = true
                edit.text = root.displayText
                comboPopup.close()
            }
        }

        PixelLine {
            id: suffixDivider
            visible: root.editable && root.suffixText.length > 0
            anchors.right: suffix.left
            anchors.rightMargin: Theme.spaceSm
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.topMargin: Theme.spaceSm
            anchors.bottomMargin: Theme.spaceSm
            vertical: true
            lineColor: Theme.border
        }

        UiText {
            id: suffix
            visible: root.editable && root.suffixText.length > 0
            anchors.right: chevron.visible ? chevron.left : parent.right
            anchors.rightMargin: Theme.spaceMd
            anchors.verticalCenter: parent.verticalCenter
            text: root.suffixText
            tone: "muted"
            size: "md"
        }

        UiText {
            id: faceLabel
            anchors.fill: edit
            verticalAlignment: Text.AlignVCenter
            visible: edit.readOnly && edit.text.length > 0
            text: edit.text
            size: "md"
            elide: Text.ElideRight
        }

        UiText {
            anchors.fill: edit
            verticalAlignment: Text.AlignVCenter
            visible: edit.text.length === 0 && !edit.inputMethodComposing
            // Gate on visible, not opened: opened flips only after the enter transition.
            text: comboPopup.visible && (root.filterable || root.editable)
                  ? root.displayText : root.placeholderText
            tone: "muted"
            size: "md"
            elide: Text.ElideRight
        }

        Icon {
            id: chevron
            visible: !root.editable
            anchors.right: parent.right
            anchors.rightMargin: Theme.spaceMd
            anchors.verticalCenter: parent.verticalCenter
            name: "chevrons-up-down"
            size: Theme.iconSm
            color: root.warning ? Theme.warning
                   : (edit.activeFocus || faceMouse.containsMouse
                      ? Theme.text : Theme.muted)
        }

        MouseArea {
            id: faceMouse
            anchors.fill: parent
            enabled: root.enabled && !comboPopup.opened && !root.editable
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: root.openPopup()
        }
    }

    AppPopup {
        id: comboPopup
        autoSizeToContent: false
        width: root.width
        padding: Theme.spaceSm
        rightPadding: 0
        edgeMargin: Theme.spaceSm
        height: (popupListLoader.item ? popupListLoader.item.implicitHeight : 0)
                + topPadding + bottomPadding

        // Load synchronously on opening before AppPopup positions below the anchor.
        onOpening: {
            root.filterText = ""
            root._popupLoaded = true
            root.highlightedIndex = root.filteredSourceIndex.indexOf(
                                        root.currentIndex)
            if (root.editable)
                edit.text = root.displayText
            else if (root.filterable)
                edit.text = ""
        }

        onAboutToShow: root._popupLoaded = true

        // Defer focus: AppPopup takes focus on open, which would hide the caret.
        onOpened: {
            if (root.filterable || root.editable) {
                edit.forceActiveFocus()
                if (root.editable)
                    edit.selectAll()
            }
        }

        onAboutToHide: {
            if (root.editable && !root._suppressCloseCommit
                    && edit.text !== root.displayText)
                root.commitText(edit.text)
            root._suppressCloseCommit = false
        }

        onPopupClosed: {
            edit.focus = false
            if (!comboPopup.visible)
                root._popupLoaded = false
        }

        contentItem: Loader {
            id: popupListLoader
            active: root._popupLoaded
            sourceComponent: Component {
                ComboPopupList {
                    combo: root
                }
            }
        }
    }

    Component {
        id: defaultRow
        ComboOptionRow { combo: root }
    }
}
