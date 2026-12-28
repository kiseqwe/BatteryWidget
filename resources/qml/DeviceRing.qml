import QtQuick

Item {
    id: root

    property real ringSize: 58
    property int percent: 0
    property bool hasBattery: false
    property string iconName: "mouse"
    property bool isCharging: false
    property bool isSleeping: false
    property bool isDisconnected: false

    property real animatedPercent: hasBattery ? Math.max(0, Math.min(100, percent)) : 0
    Behavior on animatedPercent {
        NumberAnimation {
            duration: 380
            easing.type: Easing.OutCubic
        }
    }

    readonly property color ringColor: {
        if (!hasBattery) return Qt.rgba(1, 1, 1, 0.35)
        if (isCharging) return "#34D859"
        if (percent > 30) return "#34D859"
        if (percent > 15) return "#FFD026"
        return "#FF453A"
    }

    readonly property color glowColor: {
        if (!hasBattery) return Qt.rgba(1, 1, 1, 0.0)
        if (isCharging || percent > 30) return Qt.rgba(52 / 255, 216 / 255, 89 / 255, 0.28)
        if (percent > 15) return Qt.rgba(255 / 255, 208 / 255, 38 / 255, 0.28)
        return Qt.rgba(255 / 255, 69 / 255, 58 / 255, 0.30)
    }

    width: ringSize
    height: ringSize
    opacity: (isSleeping || isDisconnected) ? 0.58 : 1.0

    Behavior on opacity {
        NumberAnimation { duration: 250 }
    }

    onAnimatedPercentChanged: canvas.requestPaint()
    onRingColorChanged: canvas.requestPaint()
    onRingSizeChanged: canvas.requestPaint()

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
            var strokeW = Math.max(4.5, width * 0.088)
            var r = (Math.min(width, height) - strokeW) / 2 - 3

            // Translucent glass background track
            ctx.beginPath()
            ctx.arc(cx, cy, r, 0, Math.PI * 2, false)
            ctx.lineWidth = strokeW
            ctx.strokeStyle = "rgba(255, 255, 255, 0.16)"
            ctx.stroke()

            // Crisp hairline specular edge on track
            ctx.beginPath()
            ctx.arc(cx, cy, r + strokeW * 0.48, 0, Math.PI * 2, false)
            ctx.lineWidth = 0.75
            ctx.strokeStyle = "rgba(255, 255, 255, 0.10)"
            ctx.stroke()

            // Active progress arc starting at -90 deg
            if (root.animatedPercent > 0.5) {
                const startAngle = -Math.PI / 2
                const endAngle = startAngle + (Math.PI * 2 * (root.animatedPercent / 100.0))

                // Soft luminous halo behind arc
                ctx.beginPath()
                ctx.arc(cx, cy, r, startAngle, endAngle, false)
                ctx.lineWidth = strokeW + 3.6
                ctx.lineCap = "round"
                ctx.strokeStyle = root.glowColor
                ctx.stroke()

                // Crisp foreground arc
                ctx.beginPath()
                ctx.arc(cx, cy, r, startAngle, endAngle, false)
                ctx.lineWidth = strokeW
                ctx.lineCap = "round"
                ctx.strokeStyle = root.ringColor
                ctx.stroke()
            }
        }
    }

    Image {
        anchors.centerIn: parent
        width: Math.round(root.ringSize * 0.40)
        height: width
        source: "qrc:/icons/" + (root.iconName.length > 0 ? root.iconName : "generic") + ".svg"
        sourceSize.width: width * 2
        sourceSize.height: height * 2
        fillMode: Image.PreserveAspectFit
        smooth: true
    }

    Image {
        visible: root.isCharging
        source: "qrc:/icons/bolt.svg"
        width: Math.round(root.ringSize * 0.29)
        height: width
        sourceSize.width: width * 2
        sourceSize.height: height * 2
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.rightMargin: 2
        anchors.bottomMargin: 2
        smooth: true
    }
}
