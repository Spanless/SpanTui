import QtQuick
import SpanTui

AppComboBox {
    id: root

    property int selectedWeight: 400
    signal weightSelected(int weight)

    function optionText(option) {
        if (!option)
            return ""
        return String(option.style) + " · " + String(option.weight)
    }

    function syncCurrentIndex() {
        const items = model || []
        var best = -1
        var bestDistance = Infinity
        for (let i = 0; i < items.length; ++i) {
            const entry = items[i]
            if (!entry)
                continue
            const w = Number(entry.weight)
            if (w === selectedWeight) {
                best = i
                break
            }
            const distance = Math.abs(w - selectedWeight)
            if (distance < bestDistance) {
                bestDistance = distance
                best = i
            }
        }
        if (currentIndex !== best)
            currentIndex = best
    }

    displayText: model && currentIndex >= 0 && currentIndex < model.length
                 ? optionText(model[currentIndex]) : ""
    itemTextForIndex: function(index, modelData) {
        return root.optionText(modelData)
    }
    onSelectedWeightChanged: syncCurrentIndex()
    onModelChanged: syncCurrentIndex()
    Component.onCompleted: syncCurrentIndex()
    onActivated: index => {
        if (!model || index < 0 || index >= model.length || !model[index])
            return
        currentIndex = index
        weightSelected(Number(model[index].weight))
    }
}
