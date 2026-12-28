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

    readonly property int targetWidth: {
        if (isEmpty) return 224
        if (isMinimal) {
            return isSingle ? 86 : Math.max(164, deviceManager.count * 72 + 20)
        }
        return isSingle ? 246 : Math.max(168, deviceManager.count * 74 + 20)
    }

    readonly property int targetHeight: {
        if (isEmpty) return 78
        if (isMinimal) return 94
        return isSingle ? 92 : 104
    }

    // Surface size stays stable during morph animations to eliminate Wayland resize jitter;
    // it expands once before an expansion and trims once after a contraction finishes.
    property int surfaceWidth: targetWidth
    property int surfaceHeight: targetHeight
    property bool initialized: false
    property bool isPressed: false

    implicitWidth: surfaceWidth
    implicitHeight: surfaceHeight
    width: surfaceWidth
    height: surfaceHeight

    function syncSurfaceTo(w, h) {
        surfaceWidth = w
        surfaceHeight = h
        if (windowController) {
            windowController.updateContentSize(w, h)
        }
    }

    function morphToTarget() {
        if (!initialized) {
            return
        }
        morphAnim.stop()
        const maxW = Math.max(Math.ceil(card.width), targetWidth)
        const maxH = Math.max(Math.ceil(card.height), targetHeight)
        syncSurfaceTo(maxW, maxH)

        widthAnim.from = card.width
        widthAnim.to = targetWidth
        heightAnim.from = card.height
        heightAnim.to = targetHeight
        morphAnim.start()
    }

    Component.onCompleted: {
        card.width = targetWidth
        card.height = targetHeight
        syncSurfaceTo(targetWidth, targetHeight)
        if (windowController) {
            windowController.updateBlurRect(targetWidth, targetHeight)
        }
        initialized = true
        appearAnim.start()
    }

    onTargetWidthChanged: morphToTarget()
    onTargetHeightChanged: morphToTarget()

    ParallelAnimation {
        id: morphAnim
        NumberAnimation {
            id: widthAnim
            target: card
            property: "width"
            duration: 260
            easing.type: Easing.OutCubic
        }
        NumberAnimation {
            id: heightAnim
            target: card
            property: "height"
            duration: 260
            easing.type: Easing.OutCubic
        }
        onFinished: {
            if (Math.round(card.width) === root.targetWidth &&
                Math.round(card.height) === root.targetHeight) {
                root.syncSurfaceTo(root.targetWidth, root.targetHeight)
                if (windowController) {
                    windowController.updateBlurRect(root.targetWidth, root.targetHeight)
                }
            }
        }
    }

    ParallelAnimation {
        id: appearAnim
        NumberAnimation {
            target: card
            property: "opacity"
            from: 0.0
            to: 1.0
            duration: 220
            easing.type: Easing.OutCubic
        }
        NumberAnimation {
            target: card
            property: "appearScale"
            from: 0.96
            to: 1.0
            duration: 240
            easing.type: Easing.OutCubic
        }
    }

    Item {
        id: card
        x: 0
        y: 0
        width: root.targetWidth
        height: root.targetHeight
        opacity: 0.0
        transformOrigin: Item.Center

        property real appearScale: 0.96
        property real pressScale: root.isPressed ? 0.985 : 1.0
        Behavior on pressScale {
            NumberAnimation { duration: 130; easing.type: Easing.OutCubic }
        }
        scale: appearScale * pressScale

        property real hoverLevel: cardHover.hovered ? 1.0 : 0.0
        Behavior on hoverLevel {
            NumberAnimation { duration: 180; easing.type: Easing.OutCubic }
        }

        property real chargingLevel: deviceManager.anyCharging ? 1.0 : 0.0
        Behavior on chargingLevel {
            NumberAnimation { duration: 420; easing.type: Easing.OutCubic }
        }

        HoverHandler {
            id: cardHover
        }

        onWidthChanged: {
            glassCanvas.requestPaint()
            if (root.initialized && windowController) {
                windowController.updateBlurRect(Math.round(width), Math.round(height))
            }
        }
        onHeightChanged: {
            glassCanvas.requestPaint()
            if (root.initialized && windowController) {
                windowController.updateBlurRect(Math.round(width), Math.round(height))
            }
        }
        onHoverLevelChanged: glassCanvas.requestPaint()
        onChargingLevelChanged: glassCanvas.requestPaint()

        // Understated KDE Breeze Dark smoked glass: pulls base color from SystemPalette,
        // lets KWin backdrop blur shine softly through without flashy specular glare.
        Canvas {
            id: glassCanvas
            anchors.fill: parent
            antialiasing: true
            renderStrategy: Canvas.Cooperative

            readonly property color baseColor: sysPal.window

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
                var hl = card.hoverLevel
                var cl = card.chargingLevel

                var br = Math.round(baseColor.r * 255)
                var bg = Math.round(baseColor.g * 255)
                var bb = Math.round(baseColor.b * 255)

                // 1. Clipped smoked system-glass body
                ctx.save()
                roundedRectPath(ctx, 0.5, 0.5, w - 1, h - 1, r)
                ctx.clip()

                var fillAlpha = 0.58 + 0.05 * hl
                ctx.fillStyle = "rgba(" + br + "," + bg + "," + bb + "," + fillAlpha.toFixed(3) + ")"
                ctx.fillRect(0, 0, w, h)

                // Whisper-subtle vertical glass depth
                var depthGrad = ctx.createLinearGradient(0, 0, 0, h)
                depthGrad.addColorStop(0.00, "rgba(255, 255, 255, " + (0.045 + 0.025 * hl).toFixed(3) + ")")
                depthGrad.addColorStop(0.45, "rgba(255, 255, 255, 0.00)")
                depthGrad.addColorStop(1.00, "rgba(0, 0, 0, 0.10)")
                ctx.fillStyle = depthGrad
                ctx.fillRect(0, 0, w, h)

                // Restrained ambient sage tint behind the ring while charging
                if (cl > 0.005) {
                    var glowX = root.isMinimal ? (w * 0.5) : Math.min(42, w * 0.5)
                    var glowR = Math.max(w * 0.55, 86)
                    var chargeWash = ctx.createRadialGradient(glowX, h * 0.48, 4, glowX, h * 0.48, glowR)
                    chargeWash.addColorStop(0.00, "rgba(98, 184, 126, " + (0.095 * cl).toFixed(3) + ")")
                    chargeWash.addColorStop(0.60, "rgba(98, 184, 126, " + (0.030 * cl).toFixed(3) + ")")
                    chargeWash.addColorStop(1.00, "rgba(98, 184, 126, 0.00)")
                    ctx.fillStyle = chargeWash
                    ctx.fillRect(0, 0, w, h)
                }

                ctx.restore()

                // 2. Quiet Breeze-style hairline border (gently brightens on hover / warms slightly on charge)
                roundedRectPath(ctx, 0.5, 0.5, w - 1.0, h - 1.0, r)
                var rimGrad = ctx.createLinearGradient(0, 0, 0, h)
                var rTop = Math.round(255 - 125 * cl)
                var gTop = Math.round(255 - 41 * cl)
                var bTop = Math.round(255 - 97 * cl)
                rimGrad.addColorStop(0.00, "rgba(" + rTop + "," + gTop + "," + bTop + "," + (0.14 + 0.08 * hl + 0.08 * cl).toFixed(3) + ")")
                rimGrad.addColorStop(0.35, "rgba(255, 255, 255, " + (0.08 + 0.05 * hl).toFixed(3) + ")")
                rimGrad.addColorStop(1.00, "rgba(255, 255, 255, " + (0.05 + 0.04 * hl).toFixed(3) + ")")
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
                root.isPressed = true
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
                    root.isPressed = false
                    windowController.endDrag()
                }
            }
            onCanceled: {
                if (dragging && windowController) {
                    dragging = false
                    root.isPressed = false
                    windowController.endDrag()
                }
            }
        }

        // Clipped inner content surface so shrinking/expanding morphs never spill past glass edges
        Item {
            id: contentClip
            anchors.fill: parent
            anchors.margins: 2
            clip: true

            // Empty state (0 devices)
            Column {
                anchors.centerIn: parent
                spacing: 3
                opacity: root.isEmpty ? 1.0 : 0.0
                visible: opacity > 0.01

                Behavior on opacity {
                    NumberAnimation { duration: 200; easing.type: Easing.OutCubic }
                }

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

            // SINGLE DEVICE (persistent delegate that smoothly morphs Detailed <-> Minimal)
            Repeater {
                model: root.isSingle ? deviceManager : null

                Item {
                    anchors.fill: parent

                    // Ring + % column stays continuously alive and glides to center in Minimal mode
                    Column {
                        id: ringCol
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: root.isMinimal ? 4 : 3
                        x: root.isMinimal
                            ? Math.round(((root.targetWidth - 4) - width) / 2)
                            : 12

                        Behavior on x {
                            NumberAnimation { duration: 260; easing.type: Easing.OutCubic }
                        }
                        Behavior on spacing {
                            NumberAnimation { duration: 240; easing.type: Easing.OutCubic }
                        }

                        DeviceRing {
                            anchors.horizontalCenter: parent.horizontalCenter
                            ringSize: root.isMinimal ? 52 : 50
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
                            color: model.isCharging
                                ? "#D8F2E0"
                                : ((model.isSleeping || model.isDisconnected) ? root.fgSecondary : root.fgPrimary)
                            font.pixelSize: root.isMinimal ? 13 : 12
                            font.weight: Font.Medium

                            Behavior on color {
                                ColorAnimation { duration: 300; easing.type: Easing.OutCubic }
                            }
                        }
                    }

                    // Detailed telemetry column smoothly glides & fades in/out during morph
                    Column {
                        id: infoCol
                        anchors.verticalCenter: parent.verticalCenter
                        width: 154
                        spacing: 5
                        x: root.isMinimal ? 64 : 76
                        opacity: root.isMinimal ? 0.0 : 1.0
                        visible: opacity > 0.01

                        Behavior on x {
                            NumberAnimation { duration: 240; easing.type: Easing.OutCubic }
                        }
                        Behavior on opacity {
                            NumberAnimation {
                                duration: root.isMinimal ? 130 : 230
                                easing.type: Easing.OutCubic
                            }
                        }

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

                        Row {
                            width: parent.width
                            spacing: 6

                            Rectangle {
                                id: chargeDot
                                anchors.verticalCenter: parent.verticalCenter
                                width: model.isCharging ? 6 : 0
                                height: 6
                                radius: 3
                                color: "#74CE93"
                                visible: width > 0

                                Behavior on width {
                                    NumberAnimation { duration: 220; easing.type: Easing.OutCubic }
                                }

                                SequentialAnimation on opacity {
                                    loops: Animation.Infinite
                                    running: model.isCharging
                                    NumberAnimation { from: 0.42; to: 1.0; duration: 1100; easing.type: Easing.InOutSine }
                                    NumberAnimation { from: 1.0; to: 0.42; duration: 1100; easing.type: Easing.InOutSine }
                                }
                            }

                            Text {
                                width: parent.width - (chargeDot.visible ? (chargeDot.width + parent.spacing) : 0)
                                elide: Text.ElideRight
                                color: model.isCharging ? "#8AD3A2" : root.fgSecondary
                                font.pixelSize: 11
                                text: {
                                    if (model.isCharging) {
                                        return (model.hasBattery && model.batteryPercent >= 100)
                                            ? "Заряджено"
                                            : "Заряджається"
                                    }
                                    if (model.isDisconnected) return "Відключено · " + model.activeTimeCompact
                                    if (model.isSleeping) return "Спить · " + model.activeTimeCompact
                                    return "Активно: " + model.activeTimeCompact
                                }

                                Behavior on color {
                                    ColorAnimation { duration: 280; easing.type: Easing.OutCubic }
                                }
                            }
                        }
                    }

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
                                if (windowController) windowController.showContextMenu(model.deviceId, mouse.x + 2, mouse.y + 2)
                                return
                            }
                            pressPos = Qt.point(mouse.x, mouse.y)
                            dragging = true
                            root.isPressed = true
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
                                root.isPressed = false
                                windowController.endDrag()
                            }
                        }
                        onCanceled: {
                            if (dragging && windowController) {
                                dragging = false
                                root.isPressed = false
                                windowController.endDrag()
                            }
                        }
                    }
                }
            }

            // MULTI-DEVICE (2+ devices): persistent ring strip that smoothly morphs Detailed <-> Minimal
            Row {
                visible: !root.isEmpty && !root.isSingle
                anchors.centerIn: parent
                spacing: root.isMinimal ? 6 : 8

                Behavior on spacing {
                    NumberAnimation { duration: 240; easing.type: Easing.OutCubic }
                }

                Repeater {
                    model: (!root.isEmpty && !root.isSingle) ? deviceManager : null

                    Item {
                        width: 66
                        height: root.isMinimal ? 78 : 88

                        Behavior on height {
                            NumberAnimation { duration: 240; easing.type: Easing.OutCubic }
                        }

                        Column {
                            anchors.centerIn: parent
                            spacing: root.isMinimal ? 4 : 3

                            Behavior on spacing {
                                NumberAnimation { duration: 220; easing.type: Easing.OutCubic }
                            }

                            DeviceRing {
                                anchors.horizontalCenter: parent.horizontalCenter
                                ringSize: root.isMinimal ? 48 : 46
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
                                color: model.isCharging
                                    ? "#D8F2E0"
                                    : ((model.isSleeping || model.isDisconnected) ? root.fgSecondary : root.fgPrimary)
                                font.pixelSize: root.isMinimal ? 13 : 12
                                font.weight: Font.Medium

                                Behavior on color {
                                    ColorAnimation { duration: 300; easing.type: Easing.OutCubic }
                                }
                            }

                            Item {
                                anchors.horizontalCenter: parent.horizontalCenter
                                width: 64
                                height: root.isMinimal ? 0 : captionLbl.implicitHeight
                                opacity: root.isMinimal ? 0.0 : 1.0
                                clip: true

                                Behavior on height {
                                    NumberAnimation { duration: 220; easing.type: Easing.OutCubic }
                                }
                                Behavior on opacity {
                                    NumberAnimation { duration: 160; easing.type: Easing.OutCubic }
                                }

                                Text {
                                    id: captionLbl
                                    width: parent.width
                                    horizontalAlignment: Text.AlignHCenter
                                    elide: Text.ElideRight
                                    color: model.isCharging ? "#8AD3A2" : root.fgSecondary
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

                                    Behavior on color {
                                        ColorAnimation { duration: 280; easing.type: Easing.OutCubic }
                                    }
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
                                root.isPressed = true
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
                                    root.isPressed = false
                                    windowController.endDrag()
                                }
                            }
                            onCanceled: {
                                if (dragging && windowController) {
                                    dragging = false
                                    root.isPressed = false
                                    windowController.endDrag()
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
