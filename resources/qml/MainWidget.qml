import QtQuick
import QtQuick.Layouts

Item {
    id: root

    SystemPalette {
        id: sysPal
        colorGroup: SystemPalette.Active
    }

    readonly property bool isMinimal: deviceManager.minimalMode
    readonly property bool isEmpty: deviceManager.count === 0
    readonly property bool isSingle: deviceManager.count === 1
    readonly property int cardRadius: 14

    readonly property color fgPrimary: Qt.rgba(sysPal.windowText.r, sysPal.windowText.g, sysPal.windowText.b, 0.92)
    readonly property color fgSecondary: Qt.rgba(sysPal.windowText.r, sysPal.windowText.g, sysPal.windowText.b, 0.56)
    readonly property color fgMuted: Qt.rgba(sysPal.windowText.r, sysPal.windowText.g, sysPal.windowText.b, 0.78)

    readonly property int cardWidth: {
        if (isEmpty) return 224
        if (isMinimal) {
            return isSingle ? 86 : Math.max(164, deviceManager.count * 72 + 20)
        }
        return isSingle ? 246 : Math.max(168, deviceManager.count * 74 + 20)
    }

    readonly property int cardHeight: {
        if (isEmpty) return 78
        if (isMinimal) return 94
        return isSingle ? 92 : 104
    }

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

    Item {
        id: card
        anchors.fill: parent

        // Understated KDE Breeze Dark smoked glass: pulls base color from SystemPalette,
        // lets KWin backdrop blur shine softly through without flashy specular glare.
        Canvas {
            id: glassCanvas
            anchors.fill: parent
            antialiasing: true
            renderStrategy: Canvas.Cooperative

            readonly property color baseColor: sysPal.window

            onWidthChanged: requestPaint()
            onHeightChanged: requestPaint()
            onBaseColorChanged: requestPaint()
            Component.onCompleted: requestPaint()

            function roundedRectPath(ctx, x, y, w, h, r) {
                var rr = Math.min(r, w / 2, h / 2)
                ctx.beginPath()
                ctx.moveTo(x + rr, y)
                ctx.arcTo(x + w, y, x + w, y + h, rr)
                ctx.arcTo(x + w, y + h, x, y + h, rr)
                ctx.arcTo(x, y + h, x, y, rr)
                ctx.arcTo(x, y, x + w, y, rr)
                ctx.closePath()
            }

            onPaint: {
                var ctx = getContext("2d")
                ctx.reset()
                var w = width
                var h = height
                if (w <= 2 || h <= 2) return
                var r = root.cardRadius

                var br = Math.round(baseColor.r * 255)
                var bg = Math.round(baseColor.g * 255)
                var bb = Math.round(baseColor.b * 255)

                // 1. Clipped smoked system-glass body
                ctx.save()
                roundedRectPath(ctx, 0.5, 0.5, w - 1, h - 1, r)
                ctx.clip()

                ctx.fillStyle = "rgba(" + br + "," + bg + "," + bb + ",0.58)"
                ctx.fillRect(0, 0, w, h)

                // Whisper-subtle vertical glass depth (no bright glare spots)
                var depthGrad = ctx.createLinearGradient(0, 0, 0, h)
                depthGrad.addColorStop(0.00, "rgba(255, 255, 255, 0.045)")
                depthGrad.addColorStop(0.45, "rgba(255, 255, 255, 0.00)")
                depthGrad.addColorStop(1.00, "rgba(0, 0, 0, 0.10)")
                ctx.fillStyle = depthGrad
                ctx.fillRect(0, 0, w, h)

                ctx.restore()

                // 2. Quiet Breeze-style hairline border (subtly lighter on top edge)
                roundedRectPath(ctx, 0.5, 0.5, w - 1.0, h - 1.0, r)
                var rimGrad = ctx.createLinearGradient(0, 0, 0, h)
                rimGrad.addColorStop(0.00, "rgba(255, 255, 255, 0.14)")
                rimGrad.addColorStop(0.35, "rgba(255, 255, 255, 0.08)")
                rimGrad.addColorStop(1.00, "rgba(255, 255, 255, 0.05)")
                ctx.lineWidth = 1.0
                ctx.strokeStyle = rimGrad
                ctx.stroke()
            }
        }

        // Background drag + context menu area
        MouseArea {
            id: dragArea
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton | Qt.RightButton
            property point pressPos: Qt.point(0, 0)
            property bool dragging: false

            onPressed: function(mouse) {
                if (windowController) {
                    windowController.hideHoverTooltip()
                }
                if (mouse.button === Qt.RightButton) {
                    if (windowController) {
                        windowController.showContextMenu("", mouse.x, mouse.y)
                    }
                    return
                }
                pressPos = Qt.point(mouse.x, mouse.y)
                dragging = true
                if (windowController) {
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
            visible: root.isEmpty
            anchors.centerIn: parent
            spacing: 3

            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: "Немає девайсів"
                color: root.fgPrimary
                font.pixelSize: 13
                font.weight: Font.Medium
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: "Додайте через іконку в треї"
                color: root.fgSecondary
                font.pixelSize: 11
            }
        }

        // MODE A (Detailed, 1 device): Compact Breeze Dark horizontal card
        Repeater {
            model: (!root.isMinimal && root.isSingle) ? deviceManager : null

            Item {
                anchors.fill: parent
                anchors.leftMargin: 14
                anchors.rightMargin: 14
                anchors.topMargin: 9
                anchors.bottomMargin: 9

                RowLayout {
                    anchors.fill: parent
                    spacing: 13

                    Column {
                        Layout.alignment: Qt.AlignVCenter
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
                            color: (model.isSleeping || model.isDisconnected) ? root.fgSecondary : root.fgPrimary
                            font.pixelSize: 12
                            font.weight: Font.Medium
                        }
                    }

                    Column {
                        Layout.fillWidth: true
                        Layout.alignment: Qt.AlignVCenter
                        spacing: 5

                        Text {
                            width: parent.width
                            text: model.name
                            color: root.fgPrimary
                            font.pixelSize: 13
                            font.weight: Font.Medium
                            elide: Text.ElideRight
                        }

                        Row {
                            spacing: 5
                            visible: model.pollingText.length > 0 || model.dpiText.length > 0

                            Rectangle {
                                visible: model.pollingText.length > 0
                                radius: 5
                                color: Qt.rgba(1, 1, 1, 0.06)
                                border.width: 1
                                border.color: Qt.rgba(1, 1, 1, 0.09)
                                width: pollingLbl.implicitWidth + 11
                                height: 19

                                Text {
                                    id: pollingLbl
                                    anchors.centerIn: parent
                                    text: model.pollingText
                                    color: root.fgMuted
                                    font.pixelSize: 10
                                    font.weight: Font.Medium
                                }
                            }

                            Rectangle {
                                visible: model.dpiText.length > 0
                                radius: 5
                                color: Qt.rgba(1, 1, 1, 0.06)
                                border.width: 1
                                border.color: Qt.rgba(1, 1, 1, 0.09)
                                width: dpiLbl.implicitWidth + 11
                                height: 19

                                Text {
                                    id: dpiLbl
                                    anchors.centerIn: parent
                                    text: model.dpiText
                                    color: root.fgMuted
                                    font.pixelSize: 10
                                    font.weight: Font.Medium
                                }
                            }
                        }

                        Text {
                            width: parent.width
                            elide: Text.ElideRight
                            color: root.fgSecondary
                            font.pixelSize: 11
                            text: {
                                if (model.isCharging) return "Заряджається…"
                                if (model.isDisconnected) return "Відключено · " + model.activeTimeCompact
                                if (model.isSleeping) return "Спить · " + model.activeTimeCompact
                                return "Активно: " + model.activeTimeCompact
                            }
                        }
                    }
                }

                MouseArea {
                    id: detailedSingleArea
                    anchors.fill: parent
                    hoverEnabled: true
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    property point pressPos: Qt.point(0, 0)
                    property bool dragging: false

                    Timer {
                        id: detailedHoverTimer
                        interval: 300
                        onTriggered: {
                            if (detailedSingleArea.containsMouse && !detailedSingleArea.dragging && windowController) {
                                windowController.showHoverTooltip(index, detailedSingleArea.mouseX, detailedSingleArea.mouseY)
                            }
                        }
                    }

                    onEntered: detailedHoverTimer.restart()
                    onExited: {
                        detailedHoverTimer.stop()
                        if (windowController) windowController.hideHoverTooltip()
                    }
                    onPressed: function(mouse) {
                        detailedHoverTimer.stop()
                        if (windowController) windowController.hideHoverTooltip()
                        if (mouse.button === Qt.RightButton) {
                            if (windowController) windowController.showContextMenu(model.deviceId, mouse.x + 14, mouse.y + 9)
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

        // MODE B (Minimal 1+ devices) OR (Detailed 2+ devices): Clean ring tile / strip
        Row {
            visible: !root.isEmpty && (root.isMinimal || !root.isSingle)
            anchors.centerIn: parent
            spacing: root.isMinimal ? 6 : 8

            Repeater {
                model: (!root.isEmpty && (root.isMinimal || !root.isSingle)) ? deviceManager : null

                Item {
                    width: root.isMinimal ? (root.isSingle ? 70 : 66) : 66
                    height: root.isMinimal ? 78 : 88

                    Column {
                        anchors.centerIn: parent
                        spacing: root.isMinimal ? 4 : 3

                        DeviceRing {
                            anchors.horizontalCenter: parent.horizontalCenter
                            ringSize: root.isMinimal ? (root.isSingle ? 52 : 48) : 46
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
                            color: (model.isSleeping || model.isDisconnected) ? root.fgSecondary : root.fgPrimary
                            font.pixelSize: root.isMinimal ? 13 : 12
                            font.weight: Font.Medium
                        }

                        Text {
                            visible: !root.isMinimal
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: 64
                            horizontalAlignment: Text.AlignHCenter
                            elide: Text.ElideRight
                            color: root.fgSecondary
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
