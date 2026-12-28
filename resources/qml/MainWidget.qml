import QtQuick
import QtQuick.Layouts
import QtQuick.Shapes

Item {
    id: root

    readonly property bool isMinimal: deviceManager.minimalMode
    readonly property bool isEmpty: deviceManager.count === 0
    readonly property bool isSingle: deviceManager.count === 1
    readonly property int cardRadius: 14
    readonly property string uiFont: "JetBrainsMono Nerd Font"

    readonly property bool isLightTheme: themeEngine ? themeEngine.isLight : false

    property color animSurface: themeEngine ? themeEngine.surfaceColor : "#202326"
    Behavior on animSurface {
        ColorAnimation { duration: 280; easing.type: Easing.OutCubic }
    }

    property color animBorder1: themeEngine ? themeEngine.borderColor1 : "#62B87E"
    Behavior on animBorder1 {
        ColorAnimation { duration: 280; easing.type: Easing.OutCubic }
    }

    property color animBorder2: themeEngine ? themeEngine.borderColor2 : "#8AD3A2"
    Behavior on animBorder2 {
        ColorAnimation { duration: 280; easing.type: Easing.OutCubic }
    }

    property color fgPrimary: themeEngine ? themeEngine.fgPrimary : Qt.rgba(0.99, 0.99, 0.99, 0.92)
    Behavior on fgPrimary {
        ColorAnimation { duration: 240; easing.type: Easing.OutCubic }
    }
    property color fgSecondary: themeEngine ? themeEngine.fgSecondary : Qt.rgba(0.99, 0.99, 0.99, 0.56)
    Behavior on fgSecondary {
        ColorAnimation { duration: 240; easing.type: Easing.OutCubic }
    }
    property color fgMuted: themeEngine ? themeEngine.fgMuted : Qt.rgba(0.99, 0.99, 0.99, 0.78)
    Behavior on fgMuted {
        ColorAnimation { duration: 240; easing.type: Easing.OutCubic }
    }
    readonly property color chipBg: themeEngine ? themeEngine.chipBg : Qt.rgba(1, 1, 1, 0.06)
    readonly property color chipBorder: themeEngine ? themeEngine.chipBorder : Qt.rgba(1, 1, 1, 0.09)
    readonly property color chargingTextColor: themeEngine ? themeEngine.chargingTextColor : "#D8F2E0"
    readonly property color chargingDotColor: themeEngine ? themeEngine.chargingColor : "#62B87E"

    readonly property int targetWidth: {
        if (isEmpty) return 224
        if (isMinimal) {
            return isSingle ? 86 : Math.max(164, deviceManager.count * 74 + 18)
        }
        return isSingle ? 246 : Math.max(170, deviceManager.count * 76 + 18)
    }

    readonly property int targetHeight: {
        if (isEmpty) return 78
        if (isMinimal) return isSingle ? 92 : 94
        return isSingle ? 92 : 104
    }

    // Constant Wayland surface envelope across Detailed <-> Minimal mode switches:
    // prevents KWin's 1-frame wl_buffer/viewport squash when resizing a LayerShell surface.
    // The transparent unused portion passes input through via QWindow::setMask().
    readonly property int surfaceWidth: {
        if (isEmpty) return 224
        if (isSingle) return 246
        return Math.max(170, deviceManager.count * 76 + 18)
    }
    readonly property int surfaceHeight: {
        if (isEmpty) return 78
        if (isSingle) return 92
        return 104
    }

    property bool initialized: false
    property bool isPressed: false

    implicitWidth: surfaceWidth
    implicitHeight: surfaceHeight
    width: surfaceWidth
    height: surfaceHeight

    function syncSurfaceEnvelope() {
        if (windowController) {
            windowController.updateSurfaceSize(surfaceWidth, surfaceHeight)
        }
    }

    function morphToTarget() {
        if (!initialized) {
            return
        }
        morphAnim.stop()
        widthAnim.from = card.width
        widthAnim.to = targetWidth
        heightAnim.from = card.height
        heightAnim.to = targetHeight
        morphAnim.start()
    }

    Component.onCompleted: {
        card.width = targetWidth
        card.height = targetHeight
        syncSurfaceEnvelope()
        if (windowController) {
            windowController.updateCardRect(targetWidth, targetHeight)
        }
        initialized = true
        appearAnim.start()
    }

    onSurfaceWidthChanged: if (initialized) syncSurfaceEnvelope()
    onSurfaceHeightChanged: if (initialized) syncSurfaceEnvelope()
    onTargetWidthChanged: Qt.callLater(morphToTarget)
    onTargetHeightChanged: Qt.callLater(morphToTarget)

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
            if (windowController) {
                windowController.updateCardRect(Math.round(card.width), Math.round(card.height))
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
        x: windowController ? windowController.cardOffsetX : 0
        y: windowController ? windowController.cardOffsetY : 0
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
            if (root.initialized && windowController) {
                windowController.updateCardRect(Math.round(width), Math.round(height))
            }
        }
        onHeightChanged: {
            if (root.initialized && windowController) {
                windowController.updateCardRect(Math.round(width), Math.round(height))
            }
        }

        // Adaptive dark/light smoked glass rendered with native GPU SceneGraph layers
        // plus CurveRenderer gradient border (zero Canvas texture reallocation on resize).
        Rectangle {
            id: glassBody
            anchors.fill: parent
            radius: root.cardRadius
            antialiasing: true
            color: Qt.rgba(
                root.animSurface.r,
                root.animSurface.g,
                root.animSurface.b,
                Math.min(0.95, (themeEngine ? themeEngine.glassOpacity : 0.60) + 0.05 * card.hoverLevel)
            )
            clip: true

            // Whisper-subtle vertical glass depth
            Rectangle {
                anchors.fill: parent
                radius: root.cardRadius
                antialiasing: true
                gradient: Gradient {
                    GradientStop {
                        position: 0.00
                        color: root.isLightTheme
                            ? Qt.rgba(1, 1, 1, 0.36 + 0.08 * card.hoverLevel)
                            : Qt.rgba(1, 1, 1, 0.05 + 0.025 * card.hoverLevel)
                    }
                    GradientStop {
                        position: 0.45
                        color: "transparent"
                    }
                    GradientStop {
                        position: 1.00
                        color: root.isLightTheme ? Qt.rgba(0, 0, 0, 0.04) : Qt.rgba(0, 0, 0, 0.11)
                    }
                }
            }

            // Subtle ambient gradient wash matching the chosen border palette
            Rectangle {
                anchors.fill: parent
                radius: root.cardRadius
                antialiasing: true
                opacity: (themeEngine && themeEngine.borderGradientEnabled)
                    ? (themeEngine.ambientTintOpacity * (1.0 + 0.35 * card.hoverLevel))
                    : 0.0
                visible: opacity > 0.002
                Behavior on opacity {
                    NumberAnimation { duration: 240; easing.type: Easing.OutCubic }
                }
                gradient: Gradient {
                    orientation: Gradient.Horizontal
                    GradientStop { position: 0.00; color: root.animBorder1 }
                    GradientStop { position: 0.55; color: Qt.rgba(root.animBorder1.r, root.animBorder1.g, root.animBorder1.b, 0.25) }
                    GradientStop { position: 1.00; color: root.animBorder2 }
                }
            }

            // Quiet neutral hairline border (always present as subtle base; primary when gradient is off)
            Rectangle {
                anchors.fill: parent
                radius: root.cardRadius
                antialiasing: true
                color: "transparent"
                border.width: 1
                border.color: {
                    var base = themeEngine ? themeEngine.neutralBorderColor : Qt.rgba(1, 1, 1, 0.12)
                    var extra = 0.06 * card.hoverLevel
                    return Qt.rgba(base.r, base.g, base.b, Math.min(0.45, base.a + extra))
                }
            }

            // Crisp GPU vector gradient border ring (OddEvenFill outer minus inner rounded rect)
            Shape {
                id: gradientBorderShape
                anchors.fill: parent
                preferredRendererType: Shape.CurveRenderer
                antialiasing: true
                visible: opacity > 0.005
                opacity: (themeEngine && themeEngine.borderGradientEnabled)
                    ? Math.min(1.0, themeEngine.borderOpacity + 0.14 * card.hoverLevel)
                    : 0.0

                Behavior on opacity {
                    NumberAnimation { duration: 240; easing.type: Easing.OutCubic }
                }

                readonly property real bw: themeEngine ? themeEngine.borderWidth : 1.25
                readonly property real outerR: Math.min(root.cardRadius, width / 2, height / 2)
                readonly property real innerR: Math.max(0, outerR - bw)

                ShapePath {
                    strokeWidth: 0
                    strokeColor: "transparent"
                    fillRule: ShapePath.OddEvenFill
                    fillGradient: LinearGradient {
                        x1: 0
                        y1: 0
                        x2: gradientBorderShape.width
                        y2: gradientBorderShape.height
                        GradientStop { position: 0.0; color: root.animBorder1 }
                        GradientStop { position: 1.0; color: root.animBorder2 }
                    }

                    // Outer rounded rectangle (clockwise)
                    startX: gradientBorderShape.outerR
                    startY: 0
                    PathLine { x: gradientBorderShape.width - gradientBorderShape.outerR; y: 0 }
                    PathArc {
                        x: gradientBorderShape.width
                        y: gradientBorderShape.outerR
                        radiusX: gradientBorderShape.outerR
                        radiusY: gradientBorderShape.outerR
                        direction: PathArc.Clockwise
                    }
                    PathLine { x: gradientBorderShape.width; y: gradientBorderShape.height - gradientBorderShape.outerR }
                    PathArc {
                        x: gradientBorderShape.width - gradientBorderShape.outerR
                        y: gradientBorderShape.height
                        radiusX: gradientBorderShape.outerR
                        radiusY: gradientBorderShape.outerR
                        direction: PathArc.Clockwise
                    }
                    PathLine { x: gradientBorderShape.outerR; y: gradientBorderShape.height }
                    PathArc {
                        x: 0
                        y: gradientBorderShape.height - gradientBorderShape.outerR
                        radiusX: gradientBorderShape.outerR
                        radiusY: gradientBorderShape.outerR
                        direction: PathArc.Clockwise
                    }
                    PathLine { x: 0; y: gradientBorderShape.outerR }
                    PathArc {
                        x: gradientBorderShape.outerR
                        y: 0
                        radiusX: gradientBorderShape.outerR
                        radiusY: gradientBorderShape.outerR
                        direction: PathArc.Clockwise
                    }

                    // Inner cutout rounded rectangle (inset by bw)
                    PathMove { x: gradientBorderShape.bw + gradientBorderShape.innerR; y: gradientBorderShape.bw }
                    PathLine { x: gradientBorderShape.width - gradientBorderShape.bw - gradientBorderShape.innerR; y: gradientBorderShape.bw }
                    PathArc {
                        x: gradientBorderShape.width - gradientBorderShape.bw
                        y: gradientBorderShape.bw + gradientBorderShape.innerR
                        radiusX: gradientBorderShape.innerR
                        radiusY: gradientBorderShape.innerR
                        direction: PathArc.Clockwise
                    }
                    PathLine {
                        x: gradientBorderShape.width - gradientBorderShape.bw
                        y: gradientBorderShape.height - gradientBorderShape.bw - gradientBorderShape.innerR
                    }
                    PathArc {
                        x: gradientBorderShape.width - gradientBorderShape.bw - gradientBorderShape.innerR
                        y: gradientBorderShape.height - gradientBorderShape.bw
                        radiusX: gradientBorderShape.innerR
                        radiusY: gradientBorderShape.innerR
                        direction: PathArc.Clockwise
                    }
                    PathLine {
                        x: gradientBorderShape.bw + gradientBorderShape.innerR
                        y: gradientBorderShape.height - gradientBorderShape.bw
                    }
                    PathArc {
                        x: gradientBorderShape.bw
                        y: gradientBorderShape.height - gradientBorderShape.bw - gradientBorderShape.innerR
                        radiusX: gradientBorderShape.innerR
                        radiusY: gradientBorderShape.innerR
                        direction: PathArc.Clockwise
                    }
                    PathLine {
                        x: gradientBorderShape.bw
                        y: gradientBorderShape.bw + gradientBorderShape.innerR
                    }
                    PathArc {
                        x: gradientBorderShape.bw + gradientBorderShape.innerR
                        y: gradientBorderShape.bw
                        radiusX: gradientBorderShape.innerR
                        radiusY: gradientBorderShape.innerR
                        direction: PathArc.Clockwise
                    }
                }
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
                        windowController.showContextMenu("", mouse.x + card.x, mouse.y + card.y)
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
                    font.family: root.uiFont
                    font.pixelSize: 12
                    font.weight: Font.Medium
                }
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: "Додайте через іконку в треї"
                    color: root.fgSecondary
                    font.family: root.uiFont
                    font.pixelSize: 10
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
                            ringSize: 50
                            percent: model.batteryPercent
                            hasBattery: model.hasBattery
                            iconName: model.icon
                            isCharging: model.isCharging
                            isSleeping: model.isSleeping
                            isDisconnected: model.isDisconnected
                            isWiredOnly: model.isWiredOnly
                            hovered: singleSlotArea.containsMouse
                            clickable: model.hasHubUrl
                        }

                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: {
                                if (model.isWiredOnly) {
                                    return model.isDisconnected ? "—" : "USB"
                                }
                                return model.hasBattery ? (model.batteryPercent + "%") : "—"
                            }
                            color: model.isCharging
                                ? root.chargingTextColor
                                : ((model.isSleeping || model.isDisconnected) ? root.fgSecondary : root.fgPrimary)
                            font.family: root.uiFont
                            font.pixelSize: root.isMinimal ? 12 : 11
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
                            font.family: root.uiFont
                            font.pixelSize: 12
                            font.weight: Font.Medium
                            elide: Text.ElideRight
                        }

                        Row {
                            spacing: 5
                            visible: model.isWiredOnly
                                ? true
                                : (model.pollingText.length > 0 || model.dpiText.length > 0)

                            Rectangle {
                                visible: model.isWiredOnly || model.pollingText.length > 0
                                radius: 5
                                color: root.chipBg
                                border.width: 1
                                border.color: root.chipBorder
                                width: pollingLbl.implicitWidth + 11
                                height: 19

                                Text {
                                    id: pollingLbl
                                    anchors.centerIn: parent
                                    text: model.isWiredOnly ? "USB" : model.pollingText
                                    color: root.fgMuted
                                    font.family: root.uiFont
                                    font.pixelSize: 10
                                    font.weight: Font.Medium
                                }
                            }

                            Rectangle {
                                visible: model.isWiredOnly ? (model.hubHost.length > 0) : (model.dpiText.length > 0)
                                radius: 5
                                color: root.chipBg
                                border.width: 1
                                border.color: root.chipBorder
                                width: Math.min(104, dpiLbl.implicitWidth + 11)
                                height: 19

                                Text {
                                    id: dpiLbl
                                    anchors.centerIn: parent
                                    width: Math.min(implicitWidth, 94)
                                    elide: Text.ElideRight
                                    text: model.isWiredOnly ? model.hubHost : model.dpiText
                                    color: root.fgMuted
                                    font.family: root.uiFont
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
                                color: root.chargingDotColor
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
                                color: model.isCharging ? root.chargingTextColor : root.fgSecondary
                                font.family: root.uiFont
                                font.pixelSize: 10
                                text: {
                                    if (model.isWiredOnly) {
                                        if (model.isDisconnected) return "Відключено"
                                        return model.hasHubUrl ? "Підключено · Клік — хаб" : "Підключено"
                                    }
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
                        cursorShape: model.hasHubUrl ? Qt.PointingHandCursor : Qt.ArrowCursor
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        property point pressPos: Qt.point(0, 0)
                        property bool pointerDown: false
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
                                if (windowController) windowController.showContextMenu(model.deviceId, mouse.x + card.x + 2, mouse.y + card.y + 2)
                                return
                            }
                            pressPos = Qt.point(mouse.x, mouse.y)
                            pointerDown = true
                            dragging = false
                            root.isPressed = true
                        }
                        onPositionChanged: function(mouse) {
                            if (!pointerDown || !windowController) {
                                return
                            }
                            const dx = mouse.x - pressPos.x
                            const dy = mouse.y - pressPos.y
                            if (!dragging) {
                                if ((dx * dx + dy * dy) >= 25) {
                                    dragging = true
                                    windowController.beginDrag(pressPos.x, pressPos.y)
                                    windowController.dragBy(dx, dy)
                                }
                            } else {
                                windowController.dragBy(dx, dy)
                            }
                        }
                        onReleased: {
                            const wasDragging = dragging
                            const wasDown = pointerDown
                            dragging = false
                            pointerDown = false
                            root.isPressed = false
                            if (wasDragging && windowController) {
                                windowController.endDrag()
                            } else if (wasDown && model.hasHubUrl && windowController) {
                                windowController.openDeviceHub(model.deviceId)
                            }
                        }
                        onCanceled: {
                            const wasDragging = dragging
                            dragging = false
                            pointerDown = false
                            root.isPressed = false
                            if (wasDragging && windowController) {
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
                        width: 68
                        height: root.isMinimal ? 78 : 88

                        Behavior on height {
                            NumberAnimation { duration: 240; easing.type: Easing.OutCubic }
                        }

                        Rectangle {
                            anchors.fill: parent
                            radius: 10
                            color: Qt.rgba(1, 1, 1, (stripSlotArea.containsMouse && model.hasHubUrl) ? 0.055 : 0.0)
                            Behavior on color {
                                ColorAnimation { duration: 160; easing.type: Easing.OutCubic }
                            }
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
                                isWiredOnly: model.isWiredOnly
                                hovered: stripSlotArea.containsMouse
                                clickable: model.hasHubUrl
                            }

                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                text: {
                                    if (model.isWiredOnly) {
                                        return model.isDisconnected ? "—" : "USB"
                                    }
                                    return model.hasBattery ? (model.batteryPercent + "%") : "—"
                                }
                                color: model.isCharging
                                    ? root.chargingTextColor
                                    : ((model.isSleeping || model.isDisconnected) ? root.fgSecondary : root.fgPrimary)
                                font.family: root.uiFont
                                font.pixelSize: root.isMinimal ? 12 : 11
                                font.weight: Font.Medium

                                Behavior on color {
                                    ColorAnimation { duration: 300; easing.type: Easing.OutCubic }
                                }
                            }

                            Item {
                                anchors.horizontalCenter: parent.horizontalCenter
                                width: 66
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
                                    color: model.isCharging ? root.chargingTextColor : root.fgSecondary
                                    font.family: root.uiFont
                                    font.pixelSize: 10
                                    text: {
                                        if (model.isWiredOnly) {
                                            return model.isDisconnected ? "Офлайн" : model.name
                                        }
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
                            cursorShape: model.hasHubUrl ? Qt.PointingHandCursor : Qt.ArrowCursor
                            acceptedButtons: Qt.LeftButton | Qt.RightButton
                            property point pressPos: Qt.point(0, 0)
                            property bool pointerDown: false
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
                                pointerDown = true
                                dragging = false
                                root.isPressed = true
                            }
                            onPositionChanged: function(mouse) {
                                if (!pointerDown || !windowController) {
                                    return
                                }
                                const dx = mouse.x - pressPos.x
                                const dy = mouse.y - pressPos.y
                                if (!dragging) {
                                    if ((dx * dx + dy * dy) >= 25) {
                                        dragging = true
                                        windowController.beginDrag(pressPos.x, pressPos.y)
                                        windowController.dragBy(dx, dy)
                                    }
                                } else {
                                    windowController.dragBy(dx, dy)
                                }
                            }
                            onReleased: {
                                const wasDragging = dragging
                                const wasDown = pointerDown
                                dragging = false
                                pointerDown = false
                                root.isPressed = false
                                if (wasDragging && windowController) {
                                    windowController.endDrag()
                                } else if (wasDown && model.hasHubUrl && windowController) {
                                    windowController.openDeviceHub(model.deviceId)
                                }
                            }
                            onCanceled: {
                                const wasDragging = dragging
                                dragging = false
                                pointerDown = false
                                root.isPressed = false
                                if (wasDragging && windowController) {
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
