import QtQuick 2.9

Item {
    id: mark
    width: 120
    height: 120
    Rectangle {
        anchors.fill: parent
        color: "#173d55"
        radius: 60
        border.color: "#529dc3"
        Image {
            anchors.centerIn: parent
            source: "qrc:/res/moonlight.svg"
            sourceSize: Qt.size(76, 76)
        }
    }
    // A single short transition. Never wait for it before starting a stream.
    ParallelAnimation {
        running: mark.visible
        NumberAnimation { target: mark; property: "opacity"; from: 0; to: 1; duration: 180 }
        NumberAnimation { target: mark; property: "scale"; from: 0.72; to: 1; duration: 320; easing.type: Easing.OutCubic }
    }
}
