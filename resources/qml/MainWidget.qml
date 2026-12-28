import QtQuick
import QtQuick.Layouts

Item {
    id: root

    readonly property bool isMinimal: deviceManager.minimalMode
    readonly property bool isEmpty: deviceManager.count === 0
    readonly property bool isSingle: deviceManager.count === 1
    readonly property int cardRadius: 26

    readonly property int cardWidth: {
        if (isEmpty) return 236
        if (isMinimal) {
            return isSingle ? 98 : Math.max(176, deviceManager.count * 76 + 24)
        }
        return isSingle ? 264 : Math.max(180, deviceManager.count * 80 + 24)
    }

    readonly property int cardHeight: {
        if (isEmpty) return 86
        if (isMinimal) return 108
        return isSingle ? 106 : 116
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

        // Apple-style Liquid Glass shell: translucent smoked-clear optical body +
        // curved dome specular reflection + directional refractive rim highlights.
        Canvas {
            id: glassCanvas
            anchors.fill: parent
            antialiasing: true
            renderStrategy: Canvas.Cooperative

            onWidthChanged: requestPaint()
            onHeightChanged: requestPaint()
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

                // 1. Clipped optical glass body
                ctx.save()
                roundedRectPath(ctx, 0.5, 0.5, w - 1, h - 1, r)
                ctx.clip()

                // Translucent neutral smoked-glass base (lets KWin blur shine through cleanly)
                var baseGrad = ctx.createLinearGradient(0, 0, 0, h)
                baseGrad.addColorStop(0.00, "rgba(255, 255, 255, 0.16)")
                baseGrad.addColorStop(0.18, "rgba(215, 228, 248, 0.08)")
                baseGrad.addColorStop(0.55, "rgba(18, 22, 32, 0.24)")
                baseGrad.addColorStop(0.88, "rgba(24, 30, 44, 0.28)")
                baseGrad.addColorStop(1.00, "rgba(255, 255, 255, 0.10)")
                ctx.fillStyle = baseGrad
                ctx.fillRect(0, 0, w, h)

                // Soft curved upper-left liquid lens dome highlight
                var sheenR = Math.max(w, h) * 0.78
                var sheen = ctx.createRadialGradient(w * 0.26, -h * 0.18, 2, w * 0.26, -h * 0.18, sheenR)
                sheen.addColorStop(0.00, "rgba(255, 255, 255, 0.20)")
                sheen.addColorStop(0.42, "rgba(255, 255, 255, 0.05)")
                sheen.addColorStop(1.00, "rgba(255, 255, 255, 0.00)")
                ctx.fillStyle = sheen
                ctx.fillRect(0, 0, w, h)

                // Subtle bottom-right internal refraction bounce
                var bounceR = Math.max(w, h) * 0.55
                var bounce = ctx.createRadialGradient(w * 0.85, h * 1.15, 2, w * 0.85, h * 1.15, bounceR)
                bounce.addColorStop(0.00, "rgba(210, 232, 255, 0.12)")
                bounce.addColorStop(0.55, "rgba(210, 232, 255, 0.02)")
                bounce.addColorStop(1.00, "rgba(210, 232, 255, 0.00)")
                ctx.fillStyle = bounce
                ctx.fillRect(0, 0, w, h)

                // Crisp top meniscus highlight line inside glass edge
                var topLine = ctx.createLinearGradient(w * 0.10, 0, w * 0.90, 0)
                topLine.addColorStop(0.0, "rgba(255, 255, 255, 0.00)")
                topLine.addColorStop(0.35, "rgba(255, 255, 255, 0.34)")
                topLine.addColorStop(0.65, "rgba(255, 255, 255, 0.26)")
                topLine.addColorStop(1.0, "rgba(255, 255, 255, 0.00)")
                ctx.fillStyle = topLine
                ctx.fillRect(r * 0.5, 1.5, w - r, 1.2)

                ctx.restore()

                // 2. Subtle inner dark glass thickness inset
                roundedRectPath(ctx, 2.0, 2.0, w - 4.0, h - 4.0, Math.max(2, r - 1.5))
                ctx.lineWidth = 1.0
                ctx.strokeStyle = "rgba(0, 0, 0, 0.18)"
                ctx.stroke()

                // 3. Directional Liquid Glass specular rim (bright top-left + reflected bottom-right)
                roundedRectPath(ctx, 0.75, 0.75, w - 1.5, h - 1.5, r - 0.5)
                var rimGrad = ctx.createLinearGradient(0, 0, w, h)
                rimGrad.addColorStop(0.00, "rgba(255, 255, 255, 0.72)")
                rimGrad.addColorStop(0.24, "rgba(255, 255, 255, 0.28)")
                rimGrad.addColorStop(0.52, "rgba(255, 255, 255, 0.11)")
                rimGrad.addColorStop(0.78, "rgba(255, 255, 255, 0.20)")
                rimGrad.addColorStop(1.00, "rgba(255, 255, 255, 0.44)")
                ctx.lineWidth = 1.35
                ctx.strokeStyle = rimGrad
                ctx.stroke()
            }
        }

        // Background drag + context menu area (left drags, right opens menu even when empty)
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

        // MODE A (Detailed, 1 device): Expanded horizontal Liquid Glass capsule
        Repeater {
            model: (!root.isMinimal && root.isSingle) ? deviceManager : null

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
                            color: Qt.rgba(1, 1, 1, model.isSleeping || model.isDisconnected ? 0.72 : 0.98)
                            font.pixelSize: 14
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
                            font.pixelSize: 14
                            font.weight: Font.DemiBold
                            elide: Text.ElideRight
                        }

                        Row {
                            spacing: 6
                            visible: model.pollingText.length > 0 || model.dpiText.length > 0

                            Rectangle {
                                visible: model.pollingText.length > 0
                                radius: 9
                                color: Qt.rgba(52 / 255, 216 / 255, 89 / 255, 0.16)
                                border.width: 1
                                border.color: Qt.rgba(120 / 255, 250 / 255, 155 / 255, 0.42)
                                width: pollingLbl.implicitWidth + 14
                                height: 21

                                Text {
                                    id: pollingLbl
                                    anchors.centerIn: parent
                                    text: model.pollingText
                                    color: "#C4FFD2"
                                    font.pixelSize: 11
                                    font.weight: Font.DemiBold
                                }
                            }

                            Rectangle {
                                visible: model.dpiText.length > 0
                                radius: 9
                                color: Qt.rgba(1, 1, 1, 0.11)
                                border.width: 1
                                border.color: Qt.rgba(1, 1, 1, 0.28)
                                width: dpiLbl.implicitWidth + 14
                                height: 21

                                Text {
                                    id: dpiLbl
                                    anchors.centerIn: parent
                                    text: model.dpiText
                                    color: "#FFFFFF"
                                    font.pixelSize: 11
                                    font.weight: Font.DemiBold
                                }
                            }
                        }

                        Text {
                            width: parent.width
                            elide: Text.ElideRight
                            color: Qt.rgba(1, 1, 1, 0.84)
                            font.pixelSize: 12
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

        // MODE B (Minimal 1+ devices) OR (Detailed 2+ devices): Ring tile / horizontal ring strip
        Row {
            visible: !root.isEmpty && (root.isMinimal || !root.isSingle)
            anchors.centerIn: parent
            spacing: root.isMinimal ? 8 : 10

            Repeater {
                model: (!root.isEmpty && (root.isMinimal || !root.isSingle)) ? deviceManager : null

                Item {
                    width: root.isMinimal ? (root.isSingle ? 78 : 68) : 70
                    height: root.isMinimal ? 88 : 96

                    Column {
                        anchors.centerIn: parent
                        spacing: root.isMinimal ? 5 : 3

                        DeviceRing {
                            anchors.horizontalCenter: parent.horizontalCenter
                            ringSize: root.isMinimal ? (root.isSingle ? 60 : 54) : 50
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
                            color: Qt.rgba(1, 1, 1, model.isSleeping || model.isDisconnected ? 0.72 : 0.98)
                            font.pixelSize: root.isMinimal ? 15 : 13
                            font.weight: Font.DemiBold
                        }

                        Text {
                            visible: !root.isMinimal
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: 68
                            horizontalAlignment: Text.AlignHCenter
                            elide: Text.ElideRight
                            color: Qt.rgba(1, 1, 1, 0.80)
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
