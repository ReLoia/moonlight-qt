import QtQuick 2.9
import QtQuick.Controls 2.2
import QtQuick.Window 2.2

import SdlGamepadKeyNavigation 1.0
import StreamingPreferences 1.0

// Bottom-left sidebar listing game controllers as guide-button logos in
// player order, with one lit ring segment per player like the Xbox 360.
// It is only shown on the hosts (PcView) and games (AppView) lists and is
// reachable by navigating left (or with Tab) from those lists. Selecting
// an entry allows the user to move it left or right, which persists the
// desired player order used when starting a stream. Pressing the left
// stick (L3) toggles a mode where the stick moves the logo row itself
// up or down in 1 cm steps.
// Right-clicking an entry (or pressing the Options/Menu key of a focused
// controller) opens a context menu that can disconnect a controller from
// the session, Bluetooth-connect a controller that is switched off, or
// forget it entirely.
Item {
    id: controllerPanel

    // GFE supports at most 4 connected controllers, so cap the list there
    readonly property int maxEntries: 4

    // List of { guid, name, type, connected, saved, disconnected, key }
    // objects, ordered by player slot
    property var entries: []
    property string entriesSignature: ""

    property int focusIndex: 0
    property int moveIndex: -1      // entry currently being moved, or -1
    property bool opened: false     // the panel holds keyboard/controller focus
    property bool internalFocus: false
    property bool positionMode: false

    // True from the moment the context menu is requested until it has
    // finished closing. Qt's Menu still reports opened=false while it grabs
    // focus during its own open() sequence, so that transient value must
    // not be mistaken for focus leaving the panel.
    property bool menuOpen: false

    // Persisted vertical offset of the logo row above the bottom edge
    property int logoOffset: 0
    Component.onCompleted: logoOffset = StreamingPreferences.gamepadLogoOffset

    // 1 cm in pixels, DPI-aware
    readonly property int nudgeStep: Math.max(8, Math.round(Screen.pixelsPerMeter * 0.01))

    readonly property bool eligible:
        stackView.currentItem && stackView.currentItem.sidebarEligible === true
    readonly property bool canOpen: eligible && entries.length > 0

    visible: window.chromeVisible && canOpen

    width: logosRow.width
    height: logosRow.height

    onEligibleChanged: {
        if (!eligible && opened) {
            closePanel()
        }
    }

    onLogoOffsetChanged: {
        // Persist the nudged position shortly after the last change
        if (opened) {
            persistOffsetTimer.restart()
        }
    }

    // Poll for controllers being plugged in or unplugged while the UI is visible
    Timer {
        interval: 1000
        repeat: true
        running: window.visible && window.active && controllerPanel.eligible
        onTriggered: controllerPanel.refresh()
    }

    Timer {
        id: persistOffsetTimer
        interval: 600
        onTriggered: {
            StreamingPreferences.gamepadLogoOffset = controllerPanel.logoOffset
            StreamingPreferences.save()
        }
    }

    // Timer for second switch vibration pulse
    Timer {
        id: switchVibTimer
        interval: 150
        repeat: false
        onTriggered: {
            var v = controllerPanel.vibSwitch
            controllerPanel.triggerRumble(0, v.duration, v.low, v.high)
        }
    }

    // Left stick button (L3) toggles logo row positioning while focused
    Connections {
        target: SdlGamepadKeyNavigation
        function onLeftStickButtonPressed() {
            if (controllerPanel.opened && controllerPanel.moveIndex < 0) {
                controllerPanel.positionMode = !controllerPanel.positionMode
            }
        }
    }

    // Ring segment for each player, like the Xbox 360 ring of light:
    // player 1 top-left, player 2 top-right, and so on.
    function quadrantSource(player) {
        switch (player) {
        case 1: return "qrc:/res/xbox360_guide_q1.svg"
        case 2: return "qrc:/res/xbox360_guide_q2.svg"
        case 3: return "qrc:/res/xbox360_guide_q3.svg"
        default: return "qrc:/res/xbox360_guide_q4.svg"
        }
    }

    // Identity used to recognize a controller across sessions. The per-device
    // identity key is preferred; the GUID is only used as a fallback by older
    // saved data.
    function entryId(e) {
        return e.key ? e.key : e.guid
    }

    function toList(value) {
        var out = []
        for (var i = 0; i < value.length; i++) {
            out.push(String(value[i]))
        }
        return out
    }

    function containsId(list, id) {
        var lower = String(id).toLowerCase()
        for (var i = 0; i < list.length; i++) {
            if (String(list[i]).toLowerCase() === lower) {
                return true
            }
        }
        return false
    }

    // Drops disconnected controllers that are no longer attached at all.
    // Unplugging (or power cycling) a disconnected controller therefore
    // reconnects it, without the user having to remember what they did.
    function pruneDisconnected(connected) {
        var list = toList(StreamingPreferences.gamepadDisconnected)
        if (list.length === 0) {
            return list
        }

        var kept = []
        var changed = false
        for (var i = 0; i < list.length; i++) {
            var present = false
            for (var k = 0; k < connected.length; k++) {
                if (String(connected[k].key).toLowerCase() === list[i].toLowerCase() ||
                        String(connected[k].guid).toLowerCase() === list[i].toLowerCase()) {
                    present = true
                    break
                }
            }

            if (present) {
                kept.push(list[i])
            }
            else {
                changed = true
            }
        }

        if (changed) {
            StreamingPreferences.gamepadDisconnected = kept
            StreamingPreferences.save()
        }

        return kept
    }

    function signatureOf(list) {
        var parts = []
        for (var i = 0; i < list.length; i++) {
            parts.push(list[i].key + "\u001f" + list[i].guid + "\u001f" + list[i].name + "\u001f" +
                       list[i].type + "\u001f" + list[i].connected + "\u001f" +
                       list[i].saved + "\u001f" + list[i].disconnected + "\u001f" +
                       list[i].battery)
        }
        return parts.join("\u001e")
    }

    // Rebuilds the visible entry list from the saved player order and the
    // currently connected controllers. Saved controllers show up even when
    // disconnected (unlit); connected controllers that are not saved yet
    // are appended after the saved ones.
    function refresh() {
        var connected = SdlGamepadKeyNavigation.getConnectedGamepadsDetailed()
        var disconnectedIds = pruneDisconnected(connected)
        var order = StreamingPreferences.gamepadPlayerOrder
        var names = StreamingPreferences.gamepadPlayerOrderNames
        var types = StreamingPreferences.gamepadPlayerOrderTypes

        var used = []
        for (var k = 0; k < connected.length; k++) {
            used.push(false)
        }

        var result = []
        var i
        for (i = 0; i < order.length && result.length < maxEntries; i++) {
            // Saved entries contain the per-device identity key. Older saved
            // data contains GUIDs, which still match (but cannot distinguish
            // two controllers that share the same GUID).
            var savedId = order[i]
            var match = -1
            for (k = 0; k < connected.length; k++) {
                if (used[k]) {
                    continue
                }
                var connectedId = connected[k].key ? connected[k].key : connected[k].guid
                if (connectedId.toLowerCase() === savedId.toLowerCase() ||
                        connected[k].guid.toLowerCase() === savedId.toLowerCase()) {
                    match = k
                    break
                }
            }

            if (match >= 0) {
                used[match] = true
                result.push({
                    key: connected[match].key ? connected[match].key : connected[match].guid,
                    guid: connected[match].guid,
                    name: connected[match].name,
                    type: connected[match].type,
                    battery: connected[match].battery !== undefined ? connected[match].battery : -1,
                    connected: true,
                    saved: true,
                    disconnected: containsId(disconnectedIds, savedId)
                })
            }
            else {
                result.push({
                    key: savedId,
                    guid: savedId,
                    name: (i < names.length && names[i]) ? names[i] : qsTr("Unknown controller"),
                    type: (i < types.length) ? (parseInt(types[i]) || 0) : 0,
                    battery: -1,
                    connected: false,
                    saved: true,
                    disconnected: false
                })
            }
        }

        for (k = 0; k < connected.length && result.length < maxEntries; k++) {
            if (!used[k]) {
                result.push({
                    key: connected[k].key ? connected[k].key : connected[k].guid,
                    guid: connected[k].guid,
                    name: connected[k].name,
                    type: connected[k].type,
                    battery: connected[k].battery !== undefined ? connected[k].battery : -1,
                    connected: true,
                    saved: false,
                    disconnected: containsId(disconnectedIds,
                                             connected[k].key ? connected[k].key : connected[k].guid)
                })
            }
        }

        // Avoid churning the Repeater (and losing focus) when nothing changed
        var signature = signatureOf(result)
        if (signature === entriesSignature) {
            return
        }
        entriesSignature = signature

        internalFocus = true
        entries = result

        if (entries.length === 0) {
            focusIndex = 0
            moveIndex = -1
            if (opened) {
                returnToView()
            }
        }
        else {
            focusIndex = Math.max(0, Math.min(focusIndex, entries.length - 1))
            if (moveIndex >= entries.length) {
                moveIndex = -1
            }
            if (entryMenu.entryIndex >= entries.length) {
                entryMenu.entryIndex = -1
            }
            if (opened && !menuOpen && !entryMenu.opened && !entryMenu.visible) {
                // Never steal focus from an open context menu
                refocus()
                showActiveIndicator()
            }
        }
        internalFocus = false

        // The rebuild destroyed the delegates, including the one that held
        // focus (and the one the closing menu hands focus back to). Repair
        // focus if it ended up on the window itself, where no key handler
        // can reach it anymore.
        Qt.callLater(function() {
            controllerPanel.ensureOperableFocus()
        })
    }

    function refocus() {
        var item = entryRepeater.itemAt(focusIndex)
        if (item) {
            item.forceActiveFocus()
        }
    }

    // True if the given item belongs to this panel (the menu popup itself is
    // not part of it, it lives on the window overlay)
    function itemInsidePanel(item) {
        var it = item
        while (it) {
            if (it === controllerPanel) {
                return true
            }
            it = it.parent
        }
        return false
    }

    // Repairs focus that can no longer reach a key handler. Rebuilding the
    // entry list destroys the delegate that held focus, and the context menu
    // then hands focus back to that same (now destroyed) item, which leaves
    // focus on the window itself. From there neither the keyboard nor a
    // controller reaches any key handler, so the whole UI looks frozen until
    // it is restarted. Focus left on a delegate of a closed panel is just as
    // dead: the keys would be swallowed by a panel the user has left.
    function ensureOperableFocus() {
        var focusItem = window.activeFocusItem
        if (focusItem && focusItem !== window.contentItem &&
                (opened || !itemInsidePanel(focusItem))) {
            // Something that can receive keys already has focus
            return
        }

        if (opened && entries.length > 0) {
            refocus()
            return
        }

        // The panel is not active: give the visible list its focus back so
        // the UI stays operable.
        var current = stackView.currentItem
        if (current && current.focusTarget) {
            current.focusTarget.forceActiveFocus()
        }
        else if (current) {
            current.forceActiveFocus()
        }
    }

    // Trigger a rumble on a specific entry's physical controller, identified
    // by its per-device identity key (stable even for identical-GUID pads)
    function triggerRumble(entryIndex, durationMs, lowFreq, highFreq) {
        if (entryIndex >= 0 && entryIndex < entries.length) {
            // A disconnected controller is not part of the session, so don't
            // pretend otherwise by making it buzz
            if (entries[entryIndex].disconnected) {
                return
            }
            var key = entries[entryIndex].key ? entries[entryIndex].key : entries[entryIndex].guid
            SdlGamepadKeyNavigation.rumble(key, durationMs, lowFreq, highFreq)
        }
    }

    // Vibration patterns
    readonly property var vibHover: ({ duration: 30, low: 8000, high: 12000 })      // Short light buzz
    readonly property var vibSwitch: ({ duration: 200, low: 20000, high: 8000 })      // Medium double pulse (we'll call twice)
    readonly property var vibActive: ({ duration: 100, low: 15000, high: 5000 })      // Active indicator pulse

    // Track hover state to avoid duplicate vibrations
    property int lastHoveredIndex: -1
    property bool inMoveMode: false

    function focusPanel(first) {
        refresh()
        if (entries.length === 0) {
            return
        }
        opened = true
        moveIndex = -1
        positionMode = false
        focusIndex = first ? 0 : Math.max(0, Math.min(focusIndex, entries.length - 1))
        lastHoveredIndex = -1
        internalFocus = true
        refocus()
        internalFocus = false
        // Show active player indicator
        showActiveIndicator()
    }

    function closePanel() {
        moveIndex = -1
        positionMode = false
        opened = false
        lastHoveredIndex = -1
        hideActiveIndicator()
        // Closed after opened=false so the menu's onClosed handler does not
        // try to put focus back onto the (now inactive) panel.
        closeEntryMenu()
    }

    // Closes the context menu. Closing a popup from inside its own open()
    // sequence leaves it stuck on screen: it keeps reporting opened, never
    // fires closed and keeps intercepting input, so the close is always
    // deferred until we are outside of the popup's own open/close code.
    function closeEntryMenu() {
        if (!menuOpen && !entryMenu.visible) {
            return
        }
        menuOpen = false
        Qt.callLater(function() {
            if (entryMenu.visible) {
                entryMenu.close()
            }
        })
    }

    function showActiveIndicator() {
        var item = entryRepeater.itemAt(0)
        if (item && item.activeIndicator) {
            item.activeIndicator.opacity = 1.0
        }
    }

    function hideActiveIndicator() {
        for (var i = 0; i < entryRepeater.count; i++) {
            var item = entryRepeater.itemAt(i)
            if (item && item.activeIndicator) {
                item.activeIndicator.opacity = 0.0
            }
        }
    }

    function returnToView() {
        closePanel()
        var item = stackView.currentItem
        if (item && item.focusTarget) {
            item.focusTarget.forceActiveFocus()
        }
    }

    function canOpenPanel() {
        return canOpen
    }

    function focusEntry(delta) {
        if (entries.length === 0) {
            return
        }
        var next = Math.max(0, Math.min(entries.length - 1, focusIndex + delta))
        if (next === focusIndex) {
            return
        }
        focusIndex = next
        internalFocus = true
        refocus()
        internalFocus = false

        // Small light buzz on the newly focused controller
        if (opened && moveIndex < 0 && !positionMode) {
            var v = controllerPanel.vibHover
            controllerPanel.triggerRumble(focusIndex, v.duration, v.low, v.high)
        }
    }

    // Moves the selected entry left or right, changing the player order
    function moveEntry(delta) {
        var target = moveIndex + delta
        if (target < 0 || target >= entries.length) {
            return
        }

        // Remember whether player 1 (index 0) is involved before reordering
        var firstPlayerChanged = (moveIndex === 0 || target === 0)

        var tmp = entries[moveIndex]
        entries[moveIndex] = entries[target]
        entries[target] = tmp

        internalFocus = true
        entries = entries.slice()
        moveIndex = target
        focusIndex = target
        persistOrder()
        refocus()
        internalFocus = false

        // Update active player indicator (now at index 0)
        showActiveIndicator()

        // If player 1 changed (in either direction), vibrate the new player 1's
        // controller with two medium pulses to indicate it is now player 1
        if (firstPlayerChanged) {
            var v = controllerPanel.vibSwitch
            // First pulse
            controllerPanel.triggerRumble(0, v.duration, v.low, v.high)
            // Second pulse after a short delay
            switchVibTimer.running = true
        }
    }

    // Nudges the whole logo row up or down in 1 cm steps, constrained
    // to the bottom region of the window.
    function nudge(delta) {
        var maxOffset = Math.max(0, Math.min(Math.round(window.height * 0.45),
                                             window.height - logosRow.height - 24))
        var next = Math.max(0, Math.min(maxOffset, logoOffset + delta))
        if (next !== logoOffset) {
            logoOffset = next
        }
    }

    function toggleSelect() {
        if (positionMode) {
            positionMode = false
        }
        else if (moveIndex >= 0) {
            // Finished moving this entry
            moveIndex = -1
            controllerPanel.lastHoveredIndex = -1
        }
        else {
            moveIndex = focusIndex
            controllerPanel.lastHoveredIndex = -1
        }
    }

    function handleUp() {
        if (moveIndex >= 0) {
            moveEntry(-1)
        }
        else if (positionMode) {
            nudge(-nudgeStep)
        }
        else {
            returnToView()
        }
    }

    function handleDown() {
        if (moveIndex >= 0) {
            moveEntry(1)
        }
        else if (positionMode) {
            nudge(nudgeStep)
        }
        else {
            // Down opens the options menu instead of leaving the panel, so
            // a TV remote's down/OK key (hwdb/evdev/CEC -> Qt.Key_Down)
            // reaches the same menu as F15 or the Options button.
            openEntryMenu(focusIndex)
        }
    }

    function handleLeft() {
        if (moveIndex >= 0) {
            moveEntry(-1)
        }
        else {
            if (focusIndex === 0 && !positionMode && stackView.currentItem && stackView.currentItem.focusLastTile) {
                closePanel()
                stackView.currentItem.focusLastTile()
            }
            else {
                focusEntry(-1)
            }
        }
    }

    function handleRight() {
        if (moveIndex >= 0) {
            moveEntry(1)
        }
        else {
            focusEntry(1)
        }
    }

    function handleEscape() {
        if (positionMode) {
            positionMode = false
        }
        else if (moveIndex >= 0) {
            moveIndex = -1
            controllerPanel.lastHoveredIndex = -1
        }
        else {
            returnToView()
        }
    }

    function handleTab() {
        if (moveIndex >= 0 || positionMode) {
            return
        }
        returnToView()
    }

    function persistOrder() {
        var ids = []
        var names = []
        var types = []
        for (var i = 0; i < entries.length; i++) {
            // Persist the per-device identity key (falls back to the GUID
            // when no unique value is available for this controller)
            ids.push(entries[i].key ? entries[i].key : entries[i].guid)
            names.push(entries[i].name)
            types.push(String(entries[i].type))
        }

        StreamingPreferences.gamepadPlayerOrder = ids
        StreamingPreferences.gamepadPlayerOrderNames = names
        StreamingPreferences.gamepadPlayerOrderTypes = types
        StreamingPreferences.save()
    }

    // ---- Controller context menu (Options/Menu key or right click) ----

    // Target used to Bluetooth-connect the given entry: the MAC address
    // when the identity key carries one (the evdev "uniq" attribute of a
    // Bluetooth pad is its MAC address), otherwise the controller name,
    // which the Bluetooth dialog matches against the device list.
    function bluetoothTarget(e) {
        var key = e.key ? String(e.key) : ""
        var match = key.match(/(?:[0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}/)
        if (match) {
            return match[0]
        }
        return e.name ? String(e.name) : ""
    }

    // Returns the entry the context menu was opened for, or null
    function menuEntry() {
        return entryMenu.entryIndex >= 0 && entryMenu.entryIndex < entries.length ?
                    entries[entryMenu.entryIndex] : null
    }

    // Opens the context menu of an entry, focusing it first so navigation
    // resumes on that controller once the menu is dismissed.
    function openEntryMenu(index) {
        refresh()
        if (entries.length === 0) {
            return
        }
        index = Math.max(0, Math.min(index, entries.length - 1))

        focusIndex = index
        moveIndex = -1
        positionMode = false
        opened = true
        // Claim menu state before the popup exists: it grabs focus while it
        // is still reporting opened=false, and the entry must not treat that
        // as focus having left the panel.
        menuOpen = true
        lastHoveredIndex = -1
        internalFocus = true
        refocus()
        showActiveIndicator()
        internalFocus = false

        var item = entryRepeater.itemAt(index)
        entryMenu.entryIndex = index
        entryMenu.initiator = item

        // Anchor the menu to the entry itself (just below it) so it opens in
        // the same place for the mouse and for the controller keys.
        var pos = item ? item.mapToItem(controllerPanel, 0, item.height) : { "x": 0, "y": 0 }
        if (entryMenu.popup) {
            entryMenu.popup(controllerPanel, pos.x, pos.y)
        }
        else {
            entryMenu.x = pos.x
            entryMenu.y = pos.y
            entryMenu.open()
        }
    }

    // Connects or disconnects a controller from the session. A disconnected
    // controller keeps its entry in the sidebar, but it is never given a
    // player slot, so the host is never told that an extra player exists.
    // The setting is dropped again when the physical device disappears, so
    // unplugging or power cycling the controller reconnects it.
    function setEntryDisconnected(index, disconnect) {
        if (index < 0 || index >= entries.length) {
            return
        }

        var id = entryId(entries[index])
        var list = toList(StreamingPreferences.gamepadDisconnected)
        var out = []
        for (var i = 0; i < list.length; i++) {
            if (list[i].toLowerCase() !== id.toLowerCase()) {
                out.push(list[i])
            }
        }
        if (disconnect) {
            out.push(id)
        }

        StreamingPreferences.gamepadDisconnected = out
        StreamingPreferences.save()

        // Rebuild the entry list once this menu action has unwound. Doing it
        // synchronously destroys the delegate that holds focus while the
        // popup is still handing focus back, which strands focus on the
        // window and makes the whole UI unresponsive.
        Qt.callLater(function() {
            controllerPanel.refresh()
            controllerPanel.ensureOperableFocus()
        })
    }

    // Drops everything we remembered about a controller (name, type,
    // player order position and learned slot binding). The controller
    // itself keeps working and is simply treated as an unknown controller
    // from now on.
    function forgetEntry(index) {
        if (index < 0 || index >= entries.length) {
            return
        }

        var entry = entries[index]
        var id = entryId(entry)

        var order = toList(StreamingPreferences.gamepadPlayerOrder)
        var names = toList(StreamingPreferences.gamepadPlayerOrderNames)
        var types = toList(StreamingPreferences.gamepadPlayerOrderTypes)

        var changed = false

        var pos = -1
        for (var i = 0; i < order.length; i++) {
            if (order[i].toLowerCase() === id.toLowerCase() ||
                    order[i].toLowerCase() === String(entry.guid).toLowerCase()) {
                pos = i
                break
            }
        }

        if (pos >= 0) {
            order.splice(pos, 1)
            if (pos < names.length) {
                names.splice(pos, 1)
            }
            if (pos < types.length) {
                types.splice(pos, 1)
            }

            StreamingPreferences.gamepadPlayerOrder = order
            StreamingPreferences.gamepadPlayerOrderNames = names
            StreamingPreferences.gamepadPlayerOrderTypes = types
            changed = true
        }

        // Also drop the learned slot binding so the controller truly starts
        // over as an unknown device (it gets the next free player slot).
        var bindings = toList(StreamingPreferences.gamepadSlotBindings)
        var bindingSep = "\u001f"
        var keptBindings = []
        for (i = 0; i < bindings.length; i++) {
            var bidx = bindings[i].lastIndexOf(bindingSep)
            var bkey = bidx > 0 ? bindings[i].substring(0, bidx) : ""
            if (bkey.toLowerCase() === id.toLowerCase() ||
                    bkey.toLowerCase() === String(entry.guid).toLowerCase()) {
                changed = true
            }
            else {
                keptBindings.push(bindings[i])
            }
        }
        if (keptBindings.length !== bindings.length) {
            StreamingPreferences.gamepadSlotBindings = keptBindings
        }

        if (changed) {
            StreamingPreferences.save()
        }

        refresh()

        // The entry moved position (saved entries keep their slot, unsaved
        // ones are appended), so follow it instead of keeping a stale index.
        Qt.callLater(function() {
            if (!controllerPanel.opened) {
                return
            }
            for (var j = 0; j < controllerPanel.entries.length; j++) {
                if (controllerPanel.entryId(controllerPanel.entries[j]).toLowerCase() === id.toLowerCase()) {
                    controllerPanel.focusIndex = j
                    break
                }
            }
            controllerPanel.refocus()
        })
    }

    // Context menu for an entry, opened with the Options/Menu key of a
    // focused controller or by right-clicking a controller logo. It mirrors
    // the right-click menus used elsewhere in the UI.
    NavigableMenu {
        id: entryMenu
        property int entryIndex: -1

        onClosed: {
            controllerPanel.menuOpen = false
            // Put focus back on the entry the menu was opened from so the
            // sidebar keeps working with the keyboard or a controller.
            if (controllerPanel.opened) {
                controllerPanel.refocus()
            }
            // If the menu closed while the panel was being rebuilt, focus may
            // still be stranded; repair it on the next event loop iteration.
            Qt.callLater(function() {
                controllerPanel.ensureOperableFocus()
            })
        }

        MenuItem {
            text: {
                var e = controllerPanel.menuEntry()
                return e ? qsTr("Player %1: %2").arg(entryMenu.entryIndex + 1).arg(e.name) : ""
            }
            font.bold: true
            enabled: false
        }

        NavigableMenuItem {
            text: qsTr("Disconnect controller")
            visible: {
                var e = controllerPanel.menuEntry()
                return e !== null && e.connected && !e.disconnected
            }
            onTriggered: controllerPanel.setEntryDisconnected(entryMenu.entryIndex, true)
        }

        NavigableMenuItem {
            text: qsTr("Connect controller")
            visible: {
                var e = controllerPanel.menuEntry()
                return e !== null && e.connected && e.disconnected
            }
            onTriggered: controllerPanel.setEntryDisconnected(entryMenu.entryIndex, false)
        }

        // Bluetooth connect for a saved controller that is not present at
        // all (switched off or out of range). This is the UI equivalent of
        // typing "bluetoothctl connect <MAC>" on the command line and
        // opens the device list so the attempt can be watched.
        NavigableMenuItem {
            text: qsTr("Connect")
            visible: {
                var e = controllerPanel.menuEntry()
                return e !== null && !e.connected
            }
            onTriggered: {
                var e = controllerPanel.menuEntry()
                if (e !== null) {
                    window.bluetoothDialog.connectToDevice(controllerPanel.bluetoothTarget(e))
                }
            }
        }

        NavigableMenuItem {
            text: qsTr("Forget controller")
            visible: {
                var e = controllerPanel.menuEntry()
                return e !== null && e.saved
            }
            onTriggered: controllerPanel.forgetEntry(entryMenu.entryIndex)
        }

        MenuSeparator {}

        // Not a per-entry action: it opens the device list for pads that
        // are known to BlueZ but not connected, which never show up as
        // entries at all.
        NavigableMenuItem {
            text: qsTr("Bluetooth devices…")
            onTriggered: window.bluetoothDialog.open()
        }
    }

    // Hint and focused entry name, shown above the row while focused
    Column {
        id: hintColumn
        anchors.bottom: logosRow.top
        anchors.bottomMargin: 8
        width: Math.max(logosRow.width, implicitWidth)
        spacing: 2
        opacity: controllerPanel.opened ? 1.0 : 0.0
        Behavior on opacity { NumberAnimation { duration: 120 } }

        Label {
            width: parent.width
            visible: controllerPanel.opened &&
                     controllerPanel.focusIndex >= 0 &&
                     controllerPanel.focusIndex < controllerPanel.entries.length
            text: {
                var e = controllerPanel.entries[controllerPanel.focusIndex]
                if (!e) {
                    return ""
                }
                return e.disconnected ?
                            qsTr("Player %1: %2 (disconnected)").arg(controllerPanel.focusIndex + 1).arg(e.name) :
                            qsTr("Player %1: %2").arg(controllerPanel.focusIndex + 1).arg(e.name)
            }
            font.pointSize: 9
            color: "#9aa8b5"
            wrapMode: Text.WordWrap
        }

        // Battery warning for the focused controller (SDL power levels:
        // 1 = empty, 2 = low, 3 = medium, 4 = full, 5 = wired). Only the
        // critical states are worth interrupting the user for.
        Label {
            width: parent.width
            visible: {
                var e = controllerPanel.opened &&
                        controllerPanel.focusIndex >= 0 &&
                        controllerPanel.focusIndex < controllerPanel.entries.length ?
                            controllerPanel.entries[controllerPanel.focusIndex] : null
                return e !== null && e.connected && !e.disconnected &&
                       e.battery !== undefined && e.battery >= 1 && e.battery <= 2
            }
            text: {
                var e = controllerPanel.entries[controllerPanel.focusIndex]
                return e && e.battery === 1 ?
                            qsTr("Battery empty — charge this controller!") :
                            qsTr("Battery low — consider charging")
            }
            font.pointSize: 9
            font.bold: true
            color: "#e05050"
            wrapMode: Text.WordWrap
        }

        Label {
            width: parent.width
            text: controllerPanel.positionMode ?
                      qsTr("Up/Down: move the logos — L3 or Enter: finish") :
                  controllerPanel.moveIndex >= 0 ?
                      qsTr("Left/Right: move this controller — Enter: finish") :
                      qsTr("Left/Right: choose — Enter: select — Options: menu — L3: move the logos")
            font.pointSize: 9
            color: "#999999"
            wrapMode: Text.WordWrap
        }

        // Show the identity key of the currently focused controller. For
        // identical-GUID controllers this shows the Bluetooth MAC, which
        // is what tells the physical pads apart.
        Label {
            width: parent.width
            visible: controllerPanel.opened &&
                     controllerPanel.focusIndex >= 0 &&
                     controllerPanel.focusIndex < controllerPanel.entries.length
            text: controllerPanel.entries[controllerPanel.focusIndex] ?
                      qsTr("ID: %1").arg(controllerPanel.entries[controllerPanel.focusIndex].key ?
                                            controllerPanel.entries[controllerPanel.focusIndex].key :
                                            controllerPanel.entries[controllerPanel.focusIndex].guid) :
                      ""
            font.pointSize: 8
            color: "#777777"
            wrapMode: Text.WordWrap
        }
    }

    Row {
        id: logosRow
        spacing: 14

        Repeater {
            id: entryRepeater
            model: controllerPanel.entries

            delegate: Item {
                id: entry
                width: 72
                height: 72

                property bool isConnected: modelData.connected
                property bool isDisconnected: modelData.disconnected
                property string controllerName: modelData.name
                // SDL_GameControllerType values for PS3, PS4 and PS5, including saved pads.
                readonly property bool playStation: [3, 4, 7].indexOf(modelData.type) >= 0 ||
                    /dualsense|dualshock|playstation|\bps[345]\b/i.test(controllerName) ||
                    /^.{8}4c05/i.test(modelData.guid)
                property bool selected: controllerPanel.moveIndex === index

                opacity: isDisconnected ? 0.4 : (isConnected ? 1.0 : 0.65)

                // Focus/selection ring around the logo. Disconnected
                // controllers keep a red ring so they can be told apart from
                // controllers that simply are not present right now.
                Rectangle {
                    anchors.fill: parent
                    radius: width / 2
                    color: "transparent"
                    border.width: entry.selected ? 3 : 2
                    border.color: entry.isDisconnected ? "#b05050" :
                                     (entry.selected ? "#e0b44c" :
                                        (entry.activeFocus ? "#7fb8ff" :
                                           (mouseArea.containsMouse ? "#888888" : "transparent")))
                    Behavior on border.color { ColorAnimation { duration: 120 } }
                }

                // Unlit guide-button base
                Image {
                    anchors.centerIn: parent
                    width: 58
                    height: 58
                    source: entry.playStation ? "qrc:/res/ps_pad.svg" : "qrc:/res/xbox360_guide_base.svg"
                    sourceSize.width: 58
                    sourceSize.height: 58
                }

                // Lit ring segment for this player's slot. Disconnected
                // controllers hold no player slot, so they stay unlit.
                Image {
                    anchors.centerIn: parent
                    width: 58
                    height: 58
                    visible: !entry.playStation && entry.isConnected && !entry.isDisconnected
                    source: controllerPanel.quadrantSource(index + 1)
                    sourceSize.width: 58
                    sourceSize.height: 58
                }

                Label {
                    visible: entry.playStation && entry.isConnected && !entry.isDisconnected
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: 6
                    font.pixelSize: 11
                    font.bold: true
                    color: "#91cfff"
                    text: "P" + (index + 1)
                }

                // Active player indicator (player 1) - shows which controller is controlling the UI
                Rectangle {
                    id: activeIndicator
                    width: 12
                    height: 4
                    radius: 2
                    anchors.top: parent.bottom
                    anchors.topMargin: 4
                    anchors.horizontalCenter: parent.horizontalCenter
                    color: "#7fb8ff"
                    visible: entry.isConnected && !entry.isDisconnected &&
                             index === 0 && controllerPanel.opened
                    opacity: 0.0
                    Behavior on opacity { NumberAnimation { duration: 200 } }
                }

                onActiveFocusChanged: {
                    // If focus left the panel without us asking (mouse click
                    // elsewhere, window navigation), close the panel state.
                    // Focus moving to the context menu is intentional, so the
                    // panel must stay open in that case.
                    if (!activeFocus && !controllerPanel.internalFocus &&
                            controllerPanel.opened && !controllerPanel.menuOpen &&
                            !entryMenu.opened && !entryMenu.visible) {
                        controllerPanel.closePanel()
                    }
                }

                Keys.onUpPressed: controllerPanel.handleUp()
                Keys.onDownPressed: controllerPanel.handleDown()
                Keys.onLeftPressed: controllerPanel.handleLeft()
                Keys.onRightPressed: controllerPanel.handleRight()
                Keys.onReturnPressed: controllerPanel.toggleSelect()
                Keys.onEnterPressed: controllerPanel.toggleSelect()
                Keys.onSpacePressed: controllerPanel.toggleSelect()
                Keys.onEscapePressed: controllerPanel.handleEscape()
                Keys.onTabPressed: controllerPanel.handleTab()
                Keys.onBacktabPressed: controllerPanel.handleTab()
                // Options (Start/Menu) and the Menu key (X button) open the
                // same context menu as right-clicking this controller
                Keys.onHangupPressed: controllerPanel.openEntryMenu(index)
                Keys.onMenuPressed: controllerPanel.openEntryMenu(index)
                // TV remotes often report their Options/Menu button as F15
                Keys.onPressed: {
                    if (event.key === Qt.Key_F15) {
                        controllerPanel.openEntryMenu(index)
                        event.accepted = true
                    }
                }

                MouseArea {
                    id: mouseArea
                    anchors.fill: parent
                    hoverEnabled: true
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    cursorShape: Qt.PointingHandCursor

                    onEntered: {
                        // Only vibrate on hover when not in move mode and not positioning
                        if (controllerPanel.moveIndex < 0 && !controllerPanel.positionMode && controllerPanel.opened) {
                            // Avoid repeated vibrations on the same controller
                            if (controllerPanel.lastHoveredIndex !== index) {
                                controllerPanel.lastHoveredIndex = index
                                var v = controllerPanel.vibHover
                                controllerPanel.triggerRumble(index, v.duration, v.low, v.high)
                            }
                        }
                    }

                    onExited: {
                        if (controllerPanel.lastHoveredIndex === index) {
                            controllerPanel.lastHoveredIndex = -1
                        }
                    }

                    onClicked: {
                        if (mouse.button === Qt.RightButton) {
                            controllerPanel.openEntryMenu(index)
                            return
                        }

                        if (!entry.activeFocus) {
                            controllerPanel.moveIndex = -1
                            controllerPanel.positionMode = false
                            controllerPanel.focusIndex = index
                            controllerPanel.opened = true
                            controllerPanel.internalFocus = true
                            controllerPanel.refocus()
                            controllerPanel.internalFocus = false
                        }
                        else {
                            controllerPanel.focusIndex = index
                            controllerPanel.toggleSelect()
                        }
                    }
                }
            }
        }
    }
}
