import QtQuick 2.9
import QtQuick.Controls 2.2
import QtQuick.Layouts 1.3
import QtQuick.Controls.Material 2.2

import BluetoothControllers 1.0

// Lists the Bluetooth devices BlueZ has paired and connects or disconnects
// them. This is the UI equivalent of typing
//   bluetoothctl connect AA:BB:CC:DD:EE:FF
// which is what a controller that does not connect on its own needs.
NavigableDialog {
    id: dialog
    title: qsTr("Bluetooth devices")
    width: 460
    standardButtons: Dialog.Close

    // MAC of the row that last held focus, so focus can be put back after
    // the list has been rebuilt
    property string focusMac: ""

    // NavigableDialog hands focus back to the StackView from inside
    // onClosed, but the popup is still tearing down at that point and the
    // focus lands on the window root instead. Repair it once the popup is
    // really gone so arrow keys work right after the dialog closes.
    Timer {
        id: focusRepairTimer
        interval: 150
        onTriggered: {
            if (!dialog.opened &&
                    (window.activeFocusItem === null ||
                     window.activeFocusItem === window.contentItem)) {
                stackView.forceActiveFocus()
            }
        }
    }

    onOpened: {
        BluetoothControllers.refresh()
        Qt.callLater(restoreFocus)
    }

    onClosed: focusRepairTimer.start()

    function deviceIndex(mac) {
        var devices = BluetoothControllers.devices
        for (var i = 0; i < devices.length; i++) {
            if (devices[i].mac === mac) {
                return i
            }
        }
        return -1
    }

    // Puts focus back on the row that had it, or on the first row when that
    // one is gone. Without this, rebuilding the list leaves focus on an
    // item that no longer exists and the dialog stops responding to keys.
    function restoreFocus() {
        if (!opened) {
            return
        }

        var index = deviceIndex(focusMac)
        if (index < 0 && deviceList.count > 0) {
            index = 0
        }

        if (index >= 0) {
            deviceList.positionViewAtIndex(index, ListView.Contain)
            var row = deviceList.itemAtIndex(index)
            if (row && row.actionButton) {
                row.actionButton.forceActiveFocus()
                return
            }
        }

        // No device rows at all: keep the dialog operable by focusing a
        // button that is always there.
        refreshButton.forceActiveFocus()
    }

    // Moves focus between the device rows with the Up/Down keys
    function moveRowFocus(step) {
        var current = -1
        for (var i = 0; i < deviceList.count; i++) {
            var row = deviceList.itemAtIndex(i)
            if (row && row.actionButton && row.actionButton.activeFocus) {
                current = i
                break
            }
        }

        var target = Math.max(0, Math.min(deviceList.count - 1, current + step))
        if (target !== current && target >= 0) {
            deviceList.positionViewAtIndex(target, ListView.Contain)
            var targetRow = deviceList.itemAtIndex(target)
            if (targetRow && targetRow.actionButton) {
                targetRow.actionButton.forceActiveFocus()
            }
        }
    }

    Connections {
        target: BluetoothControllers

        // The list was rebuilt, so every delegate is new. Focus has to be
        // handed to one of them before the next key press arrives.
        function onDevicesChanged() {
            Qt.callLater(dialog.restoreFocus)
        }
    }

    ColumnLayout {
        spacing: 8

        Label {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            font.pointSize: 9
            color: "#999999"
            text: qsTr("Devices paired with this computer. Choose Connect for a controller that does not connect by itself.")
        }

        Label {
            Layout.fillWidth: true
            visible: text.length > 0
            wrapMode: Text.WordWrap
            font.pointSize: 9
            color: "#e05050"
            text: BluetoothControllers.statusText
        }

        ListView {
            id: deviceList
            Layout.fillWidth: true
            Layout.preferredHeight: 240
            clip: true
            spacing: 4
            model: BluetoothControllers.devices

            ScrollBar.vertical: ScrollBar {}

            delegate: Rectangle {
                id: row
                property var device: modelData
                property string mac: modelData.mac
                // Exposed for the dialog's focus handling, which cannot
                // reach an id declared inside a delegate
                property var actionButton: rowButton

                width: deviceList.width
                height: rowLayout.implicitHeight + 12
                radius: 4
                color: rowButton.activeFocus ? "#3d3d3d" : "transparent"

                RowLayout {
                    id: rowLayout
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.margins: 6
                    spacing: 8

                    ColumnLayout {
                        spacing: 0
                        Layout.fillWidth: true

                        Label {
                            Layout.fillWidth: true
                            text: row.device.name
                            font.bold: true
                            elide: Text.ElideRight
                        }

                        Label {
                            Layout.fillWidth: true
                            text: row.device.mac + " · " +
                                  (row.device.connected ? qsTr("connected") : qsTr("not connected"))
                            font.pointSize: 8
                            color: row.device.connected ? "#7fb8ff" : "#999999"
                            elide: Text.ElideRight
                        }
                    }

                    // Deliberately never disabled: disabling the focused
                    // button would drop focus and stop the dialog from
                    // reacting to keys while an operation runs. The busy
                    // state is checked on click instead.
                    Button {
                        id: rowButton
                        activeFocusOnTab: true
                        text: BluetoothControllers.pendingMac === row.mac ?
                                  qsTr("Working…") :
                                  (row.device.connected ? qsTr("Disconnect") : qsTr("Connect"))

                        onClicked: {
                            if (BluetoothControllers.busy) {
                                return
                            }

                            dialog.focusMac = row.mac
                            if (row.device.connected) {
                                BluetoothControllers.disconnectDevice(row.mac)
                            }
                            else {
                                BluetoothControllers.connectDevice(row.mac)
                            }
                        }

                        onActiveFocusChanged: {
                            if (activeFocus) {
                                dialog.focusMac = row.mac
                            }
                        }

                        Keys.onReturnPressed: clicked()
                        Keys.onEnterPressed: clicked()
                        Keys.onDownPressed: dialog.moveRowFocus(1)
                        Keys.onUpPressed: dialog.moveRowFocus(-1)
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            visible: BluetoothControllers.busy
            spacing: 8

            BusyIndicator {
                running: visible
                Layout.preferredWidth: 24
                Layout.preferredHeight: 24
            }

            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                font.pointSize: 9
                color: "#999999"
                text: BluetoothControllers.pendingMac.length > 0 ?
                          qsTr("Talking to the device. This can take a moment.") :
                          qsTr("Reading the Bluetooth device list…")
            }
        }
    }

    footer: DialogButtonBox {
        id: buttonBox
        standardButtons: dialog.standardButtons

        delegate: Button {
            flat: true

            Keys.onReturnPressed: clicked()
            Keys.onEnterPressed: clicked()
            Keys.onRightPressed: nextItemInFocusChain(true).forceActiveFocus(Qt.TabFocus)
            Keys.onLeftPressed: nextItemInFocusChain(false).forceActiveFocus(Qt.TabFocus)
        }

        Button {
            id: refreshButton
            text: qsTr("Refresh")

            onClicked: {
                if (!BluetoothControllers.busy) {
                    BluetoothControllers.refresh()
                }
            }
        }
    }
}
