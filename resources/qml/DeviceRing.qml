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
    property bool isWiredOnly: false
    property bool hovered: false
    property bool clickable: false

    property real hoverLevel: (hovered && clickable) ? 1.0 : 0.0
    Behavior on hoverLevel {
        NumberAnimation {
            duration: 180
            easing.type: Easing.OutCubic
        }
    }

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

    // Theme-aware tones: monochrome silver on dark glass, crisp slate on light glass,
    // calm muted tints for charging or low battery.
    readonly property color targetRingColor: {
        if (!hasBattery) return themeEngine ? themeEngine.ringTrackColor : Qt.rgba(1, 1, 1, 0.24)
        if (isCharging) return themeEngine ? themeEngine.chargingColor : "#62B87E"
        if (percent > 30) return themeEngine ? themeEngine.ringDefaultColor : "#D9DDE3"
        if (percent > 15) return (themeEngine && themeEngine.isLight) ? "#B47A16" : "#C99F45"
        return (themeEngine && themeEngine.isLight) ? "#B83B35" : "#CC5A54"
    }

    property color animatedRingColor: targetRingColor
    Behavior on animatedRingColor {
        ColorAnimation {
            duration: 320
            easing.type: Easing.OutCubic
        }
    }

    // Smooth entry/exit factor for all charging effects so unplugging never snaps abruptly
    property real chargeGlow: root.isCharging ? 1.0 : 0.0
    Behavior on chargeGlow {
        NumberAnimation {
            duration: 360
            easing.type: Easing.OutCubic
        }
    }

    property real chargePhase: 0.0
    property real chargeBreath: 0.0

    NumberAnimation on chargePhase {
        from: 0.0
        to: 1.0
        duration: 2400
        loops: Animation.Infinite
        running: root.isCharging || root.chargeGlow > 0.01
    }

    SequentialAnimation on chargeBreath {
        loops: Animation.Infinite
        running: root.isCharging || root.chargeGlow > 0.01
        NumberAnimation {
            from: 0.0
            to: 1.0
            duration: 1200
            easing.type: Easing.InOutSine
        }
        NumberAnimation {
            from: 1.0
            to: 0.0
            duration: 1200
            easing.type: Easing.InOutSine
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
    onIsWiredOnlyChanged: canvas.requestPaint()
    onIsDisconnectedChanged: canvas.requestPaint()
    onHoverLevelChanged: canvas.requestPaint()
    onChargeGlowChanged: canvas.requestPaint()
    onChargePhaseChanged: if (chargeGlow > 0.01) canvas.requestPaint()
    onChargeBreathChanged: if (chargeGlow > 0.01) canvas.requestPaint()

    Connections {
        target: themeEngine
        function onThemeChanged() {
            canvas.requestPaint()
        }
    }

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
            var cg = root.chargeGlow
            var hl = root.hoverLevel

            var isLight = themeEngine ? themeEngine.isLight : false
            var baseRgb = isLight ? "20, 26, 34" : "255, 255, 255"

            // Wired-only peripheral (no battery): calm monochrome full ring with subtle hover highlight
            if (root.isWiredOnly) {
                var fillAlpha = root.isDisconnected ? 0.02 : (0.04 + 0.055 * hl)
                ctx.beginPath()
                ctx.arc(cx, cy, r - strokeW * 0.35, 0, Math.PI * 2, false)
                ctx.fillStyle = "rgba(" + baseRgb + ", " + fillAlpha.toFixed(3) + ")"
                ctx.fill()

                ctx.beginPath()
                ctx.arc(cx, cy, r, 0, Math.PI * 2, false)
                ctx.lineWidth = strokeW * 0.88
                if (root.isDisconnected) {
                    ctx.strokeStyle = "rgba(" + baseRgb + ", 0.16)"
                } else {
                    var wiredCol = themeEngine ? themeEngine.ringWiredColor : Qt.rgba(0.85, 0.87, 0.89, 1)
                    var ringAlpha = (isLight ? 0.48 : 0.36) + 0.28 * hl
                    ctx.strokeStyle = Qt.rgba(wiredCol.r, wiredCol.g, wiredCol.b, ringAlpha)
                }
                ctx.stroke()
                return
            }

            // Subtle interactive inner tint when hovering a clickable battery device
            if (hl > 0.01) {
                ctx.beginPath()
                ctx.arc(cx, cy, r - strokeW * 0.4, 0, Math.PI * 2, false)
                ctx.fillStyle = "rgba(" + baseRgb + ", " + (0.045 * hl).toFixed(3) + ")"
                ctx.fill()
            }

            // 1. Subtle breathing inner aura while charging
            if (cg > 0.01) {
                var auraR = r + strokeW * 0.65
                var auraAlpha = (0.10 + 0.09 * root.chargeBreath) * cg
                var auraGrad = ctx.createRadialGradient(cx, cy, r * 0.10, cx, cy, auraR)
                auraGrad.addColorStop(0.00, "rgba(108, 204, 140, " + auraAlpha.toFixed(3) + ")")
                auraGrad.addColorStop(0.68, "rgba(98, 184, 126, " + (auraAlpha * 0.34).toFixed(3) + ")")
                auraGrad.addColorStop(1.00, "rgba(98, 184, 126, 0.00)")
                ctx.fillStyle = auraGrad
                ctx.beginPath()
                ctx.arc(cx, cy, auraR, 0, Math.PI * 2, false)
                ctx.fill()
            }

            // 2. Quiet neutral glass track (gently sage-tinted when charging)
            ctx.beginPath()
            ctx.arc(cx, cy, r, 0, Math.PI * 2, false)
            ctx.lineWidth = strokeW
            if (cg > 0.01) {
                var tr = isLight ? Math.round(30 + 18 * cg) : Math.round(255 - 139 * cg)
                var tg = isLight ? Math.round(36 + 108 * cg) : Math.round(255 - 49 * cg)
                var tb = isLight ? Math.round(44 + 44 * cg) : Math.round(255 - 108 * cg)
                var ta = (isLight ? 0.14 : 0.10) + 0.08 * cg
                ctx.strokeStyle = "rgba(" + tr + "," + tg + "," + tb + "," + ta.toFixed(3) + ")"
            } else {
                ctx.strokeStyle = themeEngine ? themeEngine.ringTrackColor : "rgba(255, 255, 255, 0.10)"
            }
            ctx.stroke()

            // 3. Crisp active arc starting at -90 deg
            if (root.animatedPercent > 0.5) {
                var startAngle = -Math.PI / 2
                var sweep = Math.PI * 2 * (root.animatedPercent / 100.0)
                var endAngle = startAngle + sweep

                ctx.beginPath()
                ctx.arc(cx, cy, r, startAngle, endAngle, false)
                ctx.lineWidth = strokeW
                ctx.lineCap = "round"
                ctx.strokeStyle = root.animatedRingColor
                ctx.stroke()

                // 4. Silky flowing charge sheen gliding clockwise along the filled arc
                if (cg > 0.01 && sweep > 0.08) {
                    var waveSpan = Math.min(Math.max(sweep * 0.45, 0.48), 1.35)
                    var travel = sweep + waveSpan
                    var waveCenter = startAngle - waveSpan * 0.5 + root.chargePhase * travel
                    var steps = 10
                    var segStep = waveSpan / steps

                    ctx.lineCap = "butt"
                    ctx.lineWidth = strokeW * 0.90
                    for (var i = 0; i < steps; ++i) {
                        var a0 = waveCenter - waveSpan * 0.5 + i * segStep
                        var a1 = a0 + segStep + 0.025
                        var ca0 = Math.max(startAngle, a0)
                        var ca1 = Math.min(endAngle, a1)
                        if (ca1 <= ca0) continue

                        var mid = (ca0 + ca1) * 0.5
                        var norm = (mid - waveCenter) / (waveSpan * 0.5)
                        if (norm < -1.0 || norm > 1.0) continue
                        var intensity = Math.pow(Math.cos(norm * Math.PI * 0.5), 1.55)
                        var sheenAlpha = intensity * 0.56 * cg
                        if (sheenAlpha < 0.015) continue

                        ctx.beginPath()
                        ctx.arc(cx, cy, r, ca0, ca1, false)
                        ctx.strokeStyle = "rgba(206, 248, 220, " + sheenAlpha.toFixed(3) + ")"
                        ctx.stroke()
                    }

                    // 5. Soft breathing halo at the active arc's growing tip
                    if (root.animatedPercent < 99.5) {
                        var tipX = cx + Math.cos(endAngle) * r
                        var tipY = cy + Math.sin(endAngle) * r
                        var tipR = strokeW * (1.25 + 0.35 * root.chargeBreath)
                        var tipAlpha = (0.34 + 0.24 * root.chargeBreath) * cg
                        var tipGrad = ctx.createRadialGradient(tipX, tipY, 0, tipX, tipY, tipR)
                        tipGrad.addColorStop(0.0, "rgba(196, 245, 212, " + tipAlpha.toFixed(3) + ")")
                        tipGrad.addColorStop(0.55, "rgba(116, 206, 147, " + (tipAlpha * 0.40).toFixed(3) + ")")
                        tipGrad.addColorStop(1.0, "rgba(116, 206, 147, 0.00)")
                        ctx.fillStyle = tipGrad
                        ctx.beginPath()
                        ctx.arc(tipX, tipY, tipR, 0, Math.PI * 2, false)
                        ctx.fill()
                    }
                }
            }
        }
    }

    Image {
        anchors.centerIn: parent
        width: Math.round(root.animatedSize * 0.39)
        height: width
        opacity: 0.90
        source: "image://tinted/" + (root.iconName.length > 0 ? root.iconName : "generic") + "/" + (themeEngine ? themeEngine.iconTintHex : "ffffff")
        sourceSize.width: width * 2
        sourceSize.height: height * 2
        fillMode: Image.PreserveAspectFit
        smooth: true
    }

    Image {
        id: boltIcon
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

        property real appearScale: root.isCharging ? 1.0 : 0.62
        Behavior on appearScale {
            NumberAnimation { duration: 240; easing.type: Easing.OutCubic }
        }

        opacity: root.chargeGlow * (0.88 + 0.12 * root.chargeBreath)
        scale: appearScale * (1.0 + 0.06 * root.chargeBreath * root.chargeGlow)
        visible: opacity > 0.01
    }
}
