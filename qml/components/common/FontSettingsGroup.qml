import QtQuick
import QtQuick.Layouts
import SpanTui

ColumnLayout {
    id: root

    property string title: ""
    property bool showTitle: true
    property bool showFaces: true
    property string primaryTitle: ""
    property string primaryDescription: ""
    property string fallbackTitle: ""
    property string fallbackDescription: ""
    property string sizeTitle: ""
    property string sizeDescription: ""
    property string weightTitle: ""
    property string weightDescription: ""

    property var fontModel: []
    property var primaryFontModel: fontModel
    property string primaryFamily: ""
    property string fallbackFamily: ""

    property int fontSize: 0
    property int minimumSize: 0
    property int maximumSize: 100

    property var weightModel: []
    property int fontWeight: 400

    property var fixedPitchCheck: null

    signal primaryFamilyPicked(string family)
    signal fallbackFamilyPicked(string family)
    signal fontSizeEdited(int size)
    signal fontWeightPicked(int weight)

    spacing: 0
    Layout.fillWidth: true

    function nonFixedPitch(family) {
        return root.fixedPitchCheck !== null && !root.fixedPitchCheck(family)
    }

    SectionLabel {
        visible: root.showTitle
        text: root.title
    }

    SettingRow {
        visible: root.showFaces
        title: root.primaryTitle
        description: root.primaryDescription
        hint: root.nonFixedPitch(root.primaryFamily) ? qsTr("Non-monospace font") : ""
        hintTone: "warning"

        FontPicker {
            Layout.preferredWidth: Theme.fieldMd
            Layout.alignment: Qt.AlignVCenter
            model: root.primaryFontModel
            selectedFamily: root.primaryFamily
            warning: root.nonFixedPitch(root.primaryFamily)
            onFamilySelected: family => root.primaryFamilyPicked(family)
        }
    }

    SettingRow {
        visible: root.showFaces
        title: root.fallbackTitle
        description: root.fallbackDescription
        hint: root.nonFixedPitch(root.fallbackFamily) ? qsTr("Non-monospace font") : ""
        hintTone: "warning"

        FontPicker {
            Layout.preferredWidth: Theme.fieldMd
            Layout.alignment: Qt.AlignVCenter
            model: root.fontModel
            selectedFamily: root.fallbackFamily
            warning: root.nonFixedPitch(root.fallbackFamily)
            onFamilySelected: family => root.fallbackFamilyPicked(family)
        }
    }

    SettingRow {
        title: root.sizeTitle
        description: root.sizeDescription

        Stepper {
            Layout.preferredWidth: Theme.fieldMd
            Layout.alignment: Qt.AlignVCenter
            value: root.fontSize
            minimumValue: root.minimumSize
            maximumValue: root.maximumSize
            onValueEdited: v => root.fontSizeEdited(v)
        }
    }

    SettingRow {
        visible: root.showFaces
        title: root.weightTitle
        description: root.weightDescription

        FontWeightPicker {
            Layout.preferredWidth: Theme.fieldMd
            Layout.alignment: Qt.AlignVCenter
            model: root.weightModel
            selectedWeight: root.fontWeight
            onWeightSelected: weight => root.fontWeightPicked(weight)
        }
    }
}
