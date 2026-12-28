import QtQuick
import QtQuick.Layouts

Item {
    id: root

    readonly property bool isSingleMode: deviceManager.count <= 1
    readonly property int cardWidth: isSingleMode
        ? 258
        : Math.max(168, deviceManager.count * 78 + 24)
    readonly property int cardHeight: isSingleMode ? 102 : 114

    implicitWidth: cardWidth
    implicitHeight: cardHeight
    width: cardWidth
    height: cardHeight

    function notifySize() {
        if (windowController) {
            windowController.updateContentSize(cardWidth, cardHeight)
        }
    }

    Component.onCompleted: notifySize()
    onCardWidthChanged: notifySize()
    onCardHeightChanged: notifySize()

    Rectangle {
        id: card
        anchors.fill: parent
        radius: 22
        color: Qt.rgba(185 / 255, 195 / 255, 210 / 255, 0.24)
        border.width: 1
        border.color: Qt.rgba(1, 1, 1, 0.22)
        antialiasing: true

        // Subtle top-edge macOS glass highlight
        Rectangle {
            anchors.fill: parent
            anchors.margins: 1
            radius: 21
            color: "transparent"
            gradient: Gradient {
                GradientStop { position: 0.0; color: Qt.rgba(1, 1, 1, 0.14) }
                GradientStop { position: 0.38; color: Qt.rgba(1, 1, 1, 0.02) }
                GradientStop { position: 1.0; color: Qt.rgba(0, 0, 0, 0.10) }
            }
        }

        // Background drag area (left button drags widget anywhere on desktop)
        MouseArea {
            id: dragArea
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton
            property point pressPos: Qt.point(0, 0)
            property bool dragging: false

            onPressed: function(mouse) {
                pressPos = Qt.point(mouse.x, mouse.y)
                dragging = true
                if (windowController) {
                    windowController.hideHoverTooltip()
                    windowController.beginDrag(mouse.x, mouse.y)
                }
            }
            onPositionChanged: function(mouse) {
                if (dragging && windowController) {
                    windowController.dragBy(mouse.x - pressPos.x, mouse.y - pressPos.y)
                }
            }
            onReleased: {
                if (dragging && windowController) {
                    dragging = false
                    windowController.endDrag()
                }
            }
            onCanceled: {
                if (dragging && windowController) {
                    dragging = false
                    windowController.endDrag()
                }
            }
        }

        // Empty state (0 devices)
        Column {
            visible: deviceManager.count === 0
            anchors.centerIn: parent
            spacing: 4

            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: "Немає девайсів"
                color: "#FFFFFF"
                font.pixelSize: 13
                font.weight: Font.DemiBold
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: "Додайте девайс через іконку в треї"
                color: Qt.rgba(1, 1, 1, 0.78)
                font.pixelSize: 11
            }
        }

        // Mode 1: Single device expanded horizontal capsule (Layout A)
        Repeater {
            model: root.isSingleMode && deviceManager.count === 1 ? deviceManager : null

            Item {
                anchors.fill: parent
                anchors.leftMargin: 16
                anchors.rightMargin: 16
                anchors.topMargin: 10
                anchors.bottomMargin: 10

                RowLayout {
                    anchors.fill: parent
                    spacing: 14

                    Column {
                        Layout.alignment: Qt.AlignVCenter
                        spacing: 3

                        DeviceRing {
                            anchors.horizontalCenter: parent.horizontalCenter
                            ringSize: 58
                            percent: model.batteryPercent
                            hasBattery: model.hasBattery
                            iconName: model.icon
                            isCharging: model.isCharging
                            isSleeping: model.isSleeping
                            isDisconnected: model.isDisconnected
                        }

                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: model.hasBattery ? (model.batteryPercent + "%") : "—"
                            color: Qt.rgba(1, 1, 1, model.isSleeping || model.isDisconnected ? 0.72 : 0.96)
                            font.pixelSize: 13.5
                            font.weight: Font.DemiBold
                        }
                    }

                    Column {
                        Layout.fillWidth: true
                        Layout.alignment: Qt.AlignVCenter
                        spacing: 6

                        Text {
                            width: parent.width
                            text: model.name
                            color: "#FFFFFF"
                            font.pixelSize: 13.5
                            font.weight: Font.DemiBold
                            elide: Text.ElideRight
                        }

                        Row {
                            spacing: 6
                            visible: model.pollingText.length > 0 || model.dpiText.length > 0

                            Rectangle {
                                visible: model.pollingText.length > 0
                                radius: 7
                                color: Qt.rgba(52 / 255, 216 / 255, 89 / 255, 0.22)
                                border.width: 1
                                border.color: Qt.rgba(52 / 255, 216 / 255, 89 / 255, 0.45)
                                width: pollingLbl.implicitWidth + 12
                                height: 20

                                Text {
                                    id: pollingLbl
                                    anchors.centerIn: parent
                                    text: model.pollingText
                                    color: "#B4FFC4"
                                    font.pixelSize: 10.5
                                    font.weight: Font.DemiBold
                                }
                            }

                            Rectangle {
                                visible: model.dpiText.length > 0
                                radius: 7
                                color: Qt.rgba(1, 1, 1, 0.16)
                                border.width: 1
                                border.color: Qt.rgba(1, 1, 1, 0.15)
                                width: dpiLbl.implicitWidth + 12
                                height: 20

                                Text {
                                    id: dpiLbl
                                    anchors.centerIn: parent
                                    text: model.dpiText
                                    color: "#FFFFFF"
                                    font.pixelSize: 10.5
                                    font.weight: Font.DemiBold
                                }
                            }
                        }

                        Text {
                            width: parent.width
                            elide: Text.ElideRight
                            color: Qt.rgba(1, 1, 1, 0.86)
                            font.pixelSize: 11.5
                            text: {
                                if (model.isCharging) return "Заряджається…"
                                if (model.isDisconnected) return "Відключено · " + model.activeTimeCompact
                                if (model.isSleeping) return "Спить · " + model.activeTimeCompact
                                return "Активно: " + model.activeTimeCompact
                            }
                        }
                    }
                }

                // Hover tooltip + right-click context menu overlay (passes left-drag through to dragArea)
                MouseArea {
                    id: singleSlotArea
                    anchors.fill: parent
                    hoverEnabled: true
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    property point pressPos: Qt.point(0, 0)
                    property bool dragging: false

                    Timer {
                        id: singleHoverTimer
                        interval: 300
                        onTriggered: {
                            if (singleSlotArea.containsMouse && !singleSlotArea.dragging && windowController) {
                                windowController.showHoverTooltip(index, singleSlotArea.mouseX, singleSlotArea.mouseY)
                            }
                        }
                    }

                    onEntered: singleHoverTimer.restart()
                    onExited: {
                        singleHoverTimer.stop()
                        if (windowController) windowController.hideHoverTooltip()
                    }
                    onPressed: function(mouse) {
                        singleHoverTimer.stop()
                        if (windowController) windowController.hideHoverTooltip()
                        if (mouse.button === Qt.RightButton) {
                            if (windowController) windowController.showContextMenu(model.deviceId, mouse.x + 16, mouse.y + 10)
                            return
                        }
                        pressPos = Qt.point(mouse.x, mouse.y)
                        dragging = true
                        if (windowController) windowController.beginDrag(mouse.x, mouse.y)
                    }
                    onPositionChanged: function(mouse) {
                        if (dragging && windowController) {
                            windowController.dragBy(mouse.x - pressPos.x, mouse.y - pressPos.y)
                        }
                    }
                    onReleased: {
                        if (dragging && windowController) {
                            dragging = false
                            windowController.endDrag()
                        }
                    }
                    onCanceled: {
                        if (dragging && windowController) {
                            dragging = false
                            windowController.endDrag()
                        }
                    }
                }
            }
        }

        // Mode 2: Multi-device macOS horizontal ring strip (2+ devices)
        Row {
            visible: !root.isSingleMode
            anchors.centerIn: parent
            spacing: 10

            Repeater {
                model: !root.isSingleMode ? deviceManager : null

                Item {
                    width: 68
                    height: 92

                    Column {
                        anchors.centerIn: parent
                        spacing: 3

                        DeviceRing {
                            anchors.horizontalCenter: parent.horizontalCenter
                            ringSize: 50
                            percent: model.batteryPercent
                            hasBattery: model.hasBattery
                            iconName: model.icon
                            isCharging: model.isCharging
                            isSleeping: model.isSleeping
                            isDisconnected: model.isDisconnected
                        }

                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: model.hasBattery ? (model.batteryPercent + "%") : "—"
                            color: Qt.rgba(1, 1, 1, model.isSleeping || model.isDisconnected ? 0.72 : 0.96)
                            font.pixelSize: 12.5
                            font.weight: Font.DemiBold
                        }

                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: 66
                            horizontalAlignment: Text.AlignHCenter
                            elide: Text.ElideRight
                            color: Qt.rgba(1, 1, 1, 0.78)
                            font.pixelSize: 10
                            text: {
                                if (model.isCharging) return "Заряд"
                                if (model.isDisconnected) return "Офлайн"
                                if (model.isSleeping) return "Спить"
                                if (model.pollingText.length > 0) {
                                    const shortHz = model.pollingText.replace(" Hz", "")
                                    return shortHz + " · " + model.activeTimeCompact
                                }
                                return model.activeTimeCompact
                            }
                        }
                    }

                    MouseArea {
                        id: stripSlotArea
                        anchors.fill: parent
                        hoverEnabled: true
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        property point pressPos: Qt.point(0, 0)
                        property bool dragging: false

                        Timer {
                            id: stripHoverTimer
                            interval: 300
                            onTriggered: {
                                if (stripSlotArea.containsMouse && !stripSlotArea.dragging && windowController) {
                                    const p = stripSlotArea.mapToItem(root, stripSlotArea.mouseX, stripSlotArea.mouseY)
                                    windowController.showHoverTooltip(index, p.x, p.y)
                                }
                            }
                        }

                        onEntered: stripHoverTimer.restart()
                        onExited: {
                            stripHoverTimer.stop()
                            if (windowController) windowController.hideHoverTooltip()
                        }
                        onPressed: function(mouse) {
                            stripHoverTimer.stop()
                            if (windowController) windowController.hideHoverTooltip()
                            if (mouse.button === Qt.RightButton) {
                                const p = stripSlotArea.mapToItem(root, mouse.x, mouse.y)
                                if (windowController) windowController.showContextMenu(model.deviceId, p.x, p.y)
                                return
                            }
                            pressPos = Qt.point(mouse.x, mouse.y)
                            dragging = true
                            if (windowController) windowController.beginDrag(mouse.x, mouse.y)
                        }
                        onPositionChanged: function(mouse) {
                            if (dragging && windowController) {
                                windowController.dragBy(mouse.x - pressPos.x, mouse.y - pressPos.y)
                            }
                        }
                        onReleased: {
                            if (dragging && windowController) {
                                dragging = false
                                windowController.endDrag()
                            }
                        }
                        onCanceled: {
                            if (dragging && windowController) {
                                dragging = false
                                windowController.endDrag()
                            }
                        }
                    }
                }
            }
        }
    }
}
