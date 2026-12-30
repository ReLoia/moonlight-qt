import QtQuick 2.9
import QtQuick.Controls 2.2

GroupBox {
    id: group
    padding: 20
    topPadding: 58
    background: Rectangle {
        color: "#303030"
        radius: 16
        border.color: group.activeFocus ? "#666666" : "#414141"
    }
    label: Label {
        x: group.leftPadding
        y: 17
        width: group.availableWidth
        color: "#f2f2f2"
        font.pixelSize: 19
        font.weight: Font.DemiBold
        elide: Text.ElideRight
        text: group.title
    }
}
