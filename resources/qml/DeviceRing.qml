import QtQuick

Item {
    id: root

    property real ringSize: 52
    property int percent: 0
    property bool hasBattery: false
    property string iconName: "mouse"
    property bool isCharging: false
    property bool isSleeping: false
    property bool isDisconnected: false

    property real animatedSize: ringSize
    Behavior on animatedSize {
        NumberAnimation {
            duration: 260
            easing.type: Easing.OutCubic
        }
    }

    property real animatedPercent: hasBattery ? Math.max(0, Math.min(100, percent)) : 0
    Behavior on animatedPercent {
        NumberAnimation {
            duration: 380
            easing.type: Easing.OutCubic
        }
    }

    // Restrained, KDE Breeze Dark-harmonized tones: monochrome silver normally,
    // calm muted tints only for charging or low battery.
    readonly property color targetRingColor: {
        if (!hasBattery) return Qt.rgba(1, 1, 1, 0.24)
        if (isCharging) return "#62B87E"
        if (percent > 30) return "#D9DDE3"
        if (percent > 15) return "#C99F45"
        return "#CC5A54"
    }

    property color animatedRingColor: targetRingColor
    Behavior on animatedRingColor {
        ColorAnimation {
            duration: 320
            easing.type: Easing.OutCubic
        }
    }

    width: Math.round(animatedSize)
    height: Math.round(animatedSize)
    opacity: (isSleeping || isDisconnected) ? 0.50 : 1.0

    Behavior on opacity {
        NumberAnimation {
            duration: 240
            easing.type: Easing.OutCubic
        }
    }

    onAnimatedPercentChanged: canvas.requestPaint()
    onAnimatedRingColorChanged: canvas.requestPaint()
    onAnimatedSizeChanged: canvas.requestPaint()

    Canvas {
        id: canvas
        anchors.fill: parent
        antialiasing: true
        renderStrategy: Canvas.Cooperative

        onPaint: {
            var ctx = getContext("2d")
            ctx.reset()
            var cx = width / 2
            var cy = height / 2
            var strokeW = Math.max(3.5, width * 0.074)
            var r = (Math.min(width, height) - strokeW) / 2 - 1.5

            // Quiet neutral glass track
            ctx.beginPath()
            ctx.arc(cx, cy, r, 0, Math.PI * 2, false)
            ctx.lineWidth = strokeW
            ctx.strokeStyle = "rgba(255, 255, 255, 0.10)"
            ctx.stroke()

            // Crisp active arc starting at -90 deg
            if (root.animatedPercent > 0.5) {
                const startAngle = -Math.PI / 2
                const endAngle = startAngle + (Math.PI * 2 * (root.animatedPercent / 100.0))
                ctx.beginPath()
                ctx.arc(cx, cy, r, startAngle, endAngle, false)
                ctx.lineWidth = strokeW
                ctx.lineCap = "round"
                ctx.strokeStyle = root.animatedRingColor
                ctx.stroke()
            }
        }
    }

    Image {
        anchors.centerIn: parent
        width: Math.round(root.animatedSize * 0.39)
        height: width
        opacity: 0.90
        source: "qrc:/icons/" + (root.iconName.length > 0 ? root.iconName : "generic") + ".svg"
        sourceSize.width: width * 2
        sourceSize.height: height * 2
        fillMode: Image.PreserveAspectFit
        smooth: true
    }

    Image {
        source: "qrc:/icons/bolt.svg"
        width: Math.round(root.animatedSize * 0.28)
        height: width
        sourceSize.width: width * 2
        sourceSize.height: height * 2
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.rightMargin: 1
        anchors.bottomMargin: 1
        smooth: true
        opacity: root.isCharging ? 1.0 : 0.0
        scale: root.isCharging ? 1.0 : 0.65
        visible: opacity > 0.01

        Behavior on opacity {
            NumberAnimation { duration: 200; easing.type: Easing.OutCubic }
        }
        Behavior on scale {
            NumberAnimation { duration: 220; easing.type: Easing.OutCubic }
        }
    }
}
