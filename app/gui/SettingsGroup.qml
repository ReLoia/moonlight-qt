import QtQuick 2.9
import QtQuick.Controls 2.2

GroupBox {
    id: group
    padding: 20
    topPadding: 58
    background: Rectangle {
        color: "#162334"
        radius: 16
        border.color: group.activeFocus ? "#365e7d" : "#25364a"
    }
    label: Label {
        x: group.leftPadding
        y: 17
        width: group.availableWidth
        color: "#85d5ff"
        font.pixelSize: 19
        font.weight: Font.DemiBold
        elide: Text.ElideRight
        text: group.title
    }
}
