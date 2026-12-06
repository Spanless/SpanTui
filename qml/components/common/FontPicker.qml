pragma ComponentBehavior: Bound

import QtQuick
import SpanTui

AppComboBox {
    id: root

    property string selectedFamily: ""
    displayText: model && currentIndex >= 0 && currentIndex < model.length
                 ? itemTextForIndex(currentIndex, model[currentIndex])
                 : selectedFamily
    signal familySelected(string family)

    function syncCurrentIndex() {
        const index = model ? model.indexOf(selectedFamily) : -1
        if (currentIndex !== index)
            currentIndex = index
    }

    onSelectedFamilyChanged: syncCurrentIndex()
    onModelChanged: syncCurrentIndex()
    Component.onCompleted: syncCurrentIndex()
    onActivated: index => {
        if (model && index >= 0 && index < model.length)
            familySelected(model[index])
    }

    delegate: ComboOptionRow {
        id: fontRow
        combo: root
        trailingWidth: 52 // style-ok: 'Aa' glyph sample cell

        RenderText {
            anchors.fill: parent
            text: qsTr("Aa")
            color: Theme.mix(Theme.muted, Theme.text, fontRow.fillMix)
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            maximumLineCount: 1
            font.family: fontRow.modelData
            font.pixelSize: Theme.uiMd
        }
    }
}
