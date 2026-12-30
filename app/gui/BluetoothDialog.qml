import QtQuick 2.9
import QtQuick.Controls 2.5
import QtQuick.Layouts 1.3
import QtQuick.Controls.Material 2.2

import BluetoothControllers 1.0

// Lists the Bluetooth devices BlueZ knows about and connects or
// disconnects them. This is the UI equivalent of typing
//   bluetoothctl connect AA:BB:CC:DD:EE:FF
// which is what a controller that does not connect on its own needs.
NavigableDialog {
    id: dialog
    title: qsTr("Bluetooth devices")
    width: 460

    // MAC of the row that last held focus, so focus can be put back after
    // the list has been rebuilt
    property string focusMac: ""

    // Error of the manual MAC address entry, shown below the input
    property string macError: ""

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

    // Connects to a device given by MAC address or by name (as the
    // controller sidebar does). The dialog is opened so the user sees the
    // progress and the result of the attempt.
    function connectToDevice(target) {
        if (target.length === 0) {
            return
        }

        // Start the operation first: connectByName() reads the device list
        // when it is given a name, and opening the dialog afterwards would
        // otherwise start a second refresh that connectByName() skips.
        BluetoothControllers.connectByName(target)
        if (!opened) {
            open()
        }
    }

    // Runs "bluetoothctl connect <MAC>" or "bluetoothctl disconnect <MAC>"
    // for the address typed into the manual entry, so any known device can
    // be controlled without it showing up in the list.
    function runManualCommand(doConnect) {
        macError = ""
        var mac = macField.text.trim().toUpperCase()
        if (!/^([0-9A-F]{2}:){5}[0-9A-F]{2}$/.test(mac)) {
            macError = qsTr("Enter a MAC address like AA:BB:CC:DD:EE:FF.")
            return
        }

        // Deliberately not disabled while busy: see the device rows above
        if (BluetoothControllers.busy) {
            return
        }

        if (doConnect) {
            BluetoothControllers.connectDevice(mac)
        }
        else {
            BluetoothControllers.disconnectDevice(mac)
        }
    }

    function deviceIndex(mac) {
        var devices = BluetoothControllers.devices
        for (var i = 0; i < devices.length; i++) {
            if (devices[i].mac === mac) {
                return i
            }
        }
        return -1
    }

    function focusDeviceRow(index) {
        if (index < 0 || index >= deviceList.count) {
            return false
        }
        deviceList.currentIndex = index
        deviceList.positionViewAtIndex(index, ListView.Contain)
        if (deviceList.currentItem) {
            deviceList.currentItem.actionButton.forceActiveFocus()
            return true
        }
        return false
    }

    function restoreFocus() {
        if (!opened || macKeypad.visible || macField.activeFocus ||
                connectButton.activeFocus || disconnectButton.activeFocus ||
                refreshButton.activeFocus || closeButton.activeFocus) {
            return
        }
        if (!focusDeviceRow(Math.max(0, deviceIndex(focusMac)))) {
            refreshButton.forceActiveFocus()
        }
    }

    function moveRowFocus(index) {
        if (index < 0) {
            refreshButton.forceActiveFocus()
        }
        else if (!focusDeviceRow(index)) {
            macField.forceActiveFocus()
        }
    }

    Connections {
        target: BluetoothControllers

        function onDevicesChanged() {
            Qt.callLater(dialog.restoreFocus)
        }
    }

    ColumnLayout {
        // Anchored to the dialog width: without this the column lays out at
        // its own implicit width — which is the width of the unwrapped
        // header text — so the device list and its Connect buttons end up
        // wider than the popup and spill out of it.
        anchors.left: parent.left
        anchors.right: parent.right
        spacing: 8

        Label {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            font.pointSize: 9
            color: "#999999"
            // The count comes straight from what bluetoothctl returned, so
            // a missing device is immediately visible as a wrong number
            text: qsTr("Bluetooth devices known to this computer (%1). Choose Connect for a controller that does not connect by itself, or type a MAC address below.").arg(deviceList.count)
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
                        // Rows must be able to shrink below the width of
                        // their text, or long device names push the
                        // Connect button out of the dialog
                        Layout.minimumWidth: 0

                        Label {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            text: row.device.name
                            font.bold: true
                            elide: Text.ElideRight
                        }

                        Label {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            text: row.device.mac + " · " +
                                  (row.device.connected ? qsTr("connected") :
                                     (row.device.paired ? qsTr("paired, not connected") :
                                        qsTr("not connected")))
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
                        Keys.onDownPressed: dialog.moveRowFocus(index + 1)
                        Keys.onUpPressed: dialog.moveRowFocus(index - 1)
                    }
                }
            }
        }

        // Manual entry for "bluetoothctl connect <MAC>" and
        // "bluetoothctl disconnect <MAC>", for devices that do not show up
        // in the list above (or whose name is unknown).
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 4

            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                font.pointSize: 9
                color: "#999999"
                text: qsTr("Enter a MAC address, or press OK to open the keypad.")
            }

            TextField {
                id: macField
                Layout.fillWidth: true
                placeholderText: "AA:BB:CC:DD:EE:FF"
                selectByMouse: true
                onTextChanged: dialog.macError = ""

                Keys.onUpPressed: {
                    if (!dialog.focusDeviceRow(deviceList.count - 1)) {
                        refreshButton.forceActiveFocus()
                    }
                }
                Keys.onDownPressed: connectButton.forceActiveFocus()
                Keys.onReturnPressed: macKeypad.edit(text)
                Keys.onEnterPressed: macKeypad.edit(text)
                Keys.onSpacePressed: macKeypad.edit(text)
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Item { Layout.fillWidth: true }

                Button {
                    id: connectButton
                    text: qsTr("Connect")
                    onClicked: dialog.runManualCommand(true)

                    Keys.onReturnPressed: clicked()
                    Keys.onEnterPressed: clicked()
                    KeyNavigation.up: macField
                    KeyNavigation.down: refreshButton
                    KeyNavigation.right: disconnectButton
                }

                Button {
                    id: disconnectButton
                    text: qsTr("Disconnect")
                    onClicked: dialog.runManualCommand(false)

                    Keys.onReturnPressed: clicked()
                    Keys.onEnterPressed: clicked()
                    KeyNavigation.up: macField
                    KeyNavigation.down: closeButton
                    KeyNavigation.left: connectButton
                }
            }

            Label {
                Layout.fillWidth: true
                visible: text.length > 0
                wrapMode: Text.WordWrap
                font.pointSize: 9
                color: "#e05050"
                text: dialog.macError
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
        Button {
            id: refreshButton
            text: qsTr("Refresh")
            DialogButtonBox.buttonRole: DialogButtonBox.ActionRole

            onClicked: {
                if (!BluetoothControllers.busy) {
                    BluetoothControllers.refresh()
                }
            }

            Keys.onReturnPressed: clicked()
            Keys.onEnterPressed: clicked()
            Keys.onDownPressed: {
                if (!dialog.focusDeviceRow(0)) {
                    macField.forceActiveFocus()
                }
            }
            KeyNavigation.up: connectButton
            KeyNavigation.right: closeButton
        }

        Button {
            id: closeButton
            text: qsTr("Close")
            DialogButtonBox.buttonRole: DialogButtonBox.RejectRole

            Keys.onReturnPressed: clicked()
            Keys.onEnterPressed: clicked()
            Keys.onDownPressed: refreshButton.forceActiveFocus()
            KeyNavigation.up: disconnectButton
            KeyNavigation.left: refreshButton
        }
    }

    Dialog {
        id: macKeypad
        title: qsTr("MAC address")
        modal: true
        anchors.centerIn: Overlay.overlay
        width: Math.min(dialog.width, 380)
        standardButtons: Dialog.NoButton

        property string digits: ""
        property bool applied: false

        function edit(address) {
            digits = address.toUpperCase().replace(/[^0-9A-F]/g, "").slice(0, 12)
            applied = false
            open()
        }

        function formattedAddress() {
            return (digits.match(/.{1,2}/g) || []).join(":")
        }

        onOpened: hexKeys.itemAt(0).forceActiveFocus()
        onClosed: Qt.callLater(function() {
            if (dialog.opened) {
                (macKeypad.applied ? connectButton : macField).forceActiveFocus()
            }
        })

        ColumnLayout {
            anchors.left: parent.left
            anchors.right: parent.right
            spacing: 8

            Label {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                font.pixelSize: 23
                text: macKeypad.formattedAddress() || "AA:BB:CC:DD:EE:FF"
            }

            GridLayout {
                Layout.fillWidth: true
                columns: 4

                Repeater {
                    id: hexKeys
                    model: "0123456789ABCDEF".split("")

                    Button {
                        Layout.fillWidth: true
                        text: modelData
                        onClicked: {
                            if (macKeypad.digits.length < 12) {
                                macKeypad.digits += modelData
                            }
                        }

                        Keys.onReturnPressed: clicked()
                        Keys.onEnterPressed: clicked()
                        KeyNavigation.left: index % 4 > 0 ? hexKeys.itemAt(index - 1) : null
                        KeyNavigation.right: index % 4 < 3 ? hexKeys.itemAt(index + 1) : null
                        KeyNavigation.up: index >= 4 ? hexKeys.itemAt(index - 4) : null
                        KeyNavigation.down: index < 12 ? hexKeys.itemAt(index + 4) :
                                                (index < 14 ? deleteDigitButton : useAddressButton)
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true

                Button {
                    id: deleteDigitButton
                    Layout.fillWidth: true
                    text: qsTr("Delete digit")
                    onClicked: macKeypad.digits = macKeypad.digits.slice(0, -1)

                    Keys.onReturnPressed: clicked()
                    Keys.onEnterPressed: clicked()
                    KeyNavigation.up: hexKeys.itemAt(12)
                    KeyNavigation.right: useAddressButton
                    KeyNavigation.down: cancelAddressButton
                }

                Button {
                    id: useAddressButton
                    Layout.fillWidth: true
                    text: qsTr("Use address")
                    highlighted: macKeypad.digits.length === 12

                    onClicked: {
                        if (macKeypad.digits.length === 12) {
                            macField.text = macKeypad.formattedAddress()
                            macKeypad.applied = true
                            macKeypad.close()
                        }
                    }

                    Keys.onReturnPressed: clicked()
                    Keys.onEnterPressed: clicked()
                    KeyNavigation.up: hexKeys.itemAt(15)
                    KeyNavigation.left: deleteDigitButton
                    KeyNavigation.down: cancelAddressButton
                }
            }

            Button {
                id: cancelAddressButton
                Layout.fillWidth: true
                text: qsTr("Cancel")
                onClicked: macKeypad.close()

                Keys.onReturnPressed: clicked()
                Keys.onEnterPressed: clicked()
                KeyNavigation.up: deleteDigitButton
            }
        }
    }
}
