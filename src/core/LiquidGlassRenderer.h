#pragma once

#include <QColor>
#include <QImage>
#include <QPainter>
#include <QPointF>
#include <QRectF>
#include <QSize>
#include <QSizeF>
#include <cstdint>
#include <vector>

namespace bw {

// Reusable position-independent optical lens field & pre-softened backdrop cache.
// Built once per card shape/settings; moving the card during dragging skips all SDF,
// transcendental math (pow/exp/hypot), and 5-tap blur work for <0.25 ms/frame rendering.
struct LiquidLensField {
    struct Pixel {
        float offGx = 0.0f;
        float offGy = 0.0f;
        float offRx = 0.0f;
        float offRy = 0.0f;
        float offBx = 0.0f;
        float offBy = 0.0f;
        float satBoost = 1.0f;
        float colorGain = 1.0f;
        float addR = 0.0f;
        float addG = 0.0f;
        float addB = 0.0f;
        uint8_t cov = 0;
        uint8_t hasChroma = 0;
    };

    bool valid = false;
    int pw = 0;
    int ph = 0;
    int dprQ = 0;
    int scrW = 0;
    int scrH = 0;
    int fillMode = 2;
    int scaleXQ = 0;
    int scaleYQ = 0;
    int refrQ = 0;
    int opQ = 0;
    QRgb surfaceRgba = 0;
    bool isLight = false;
    int hoverQ = 0;
    int tiltXQ = 0;
    int tiltYQ = 0;
    int rippleQ = -1;
    int rippleOxQ = 0;
    int rippleOyQ = 0;
    int radiusQ = 0;

    double scaleX = 1.0;
    double scaleY = 1.0;
    double offX = 0.0;
    double offY = 0.0;
    std::vector<Pixel> pixels;

    qint64 softBackdropKey = 0;
    int softRadiusQ = 0;
    QImage softBackdrop;

    void clear() {
        valid = false;
        pixels.clear();
        pixels.shrink_to_fit();
        softBackdrop = QImage();
        softBackdropKey = 0;
        softRadiusQ = 0;
    }
};

struct LiquidGlassParams {
    QSize pixelSize;
    double dpr = 1.0;
    double cornerRadius = 18.0;
    double refraction = 0.65;       // 0.0 .. 1.0
    double glassOpacity = 0.60;     // 0.15 .. 0.90
    bool isLight = false;

    QColor surfaceColor = QColor(0x20, 0x23, 0x26);
    QColor borderColor1 = QColor(0x62, 0xb8, 0x7e);
    QColor borderColor2 = QColor(0x8a, 0xd3, 0xa2);
    QColor neutralBorderColor = QColor(255, 255, 255, 36);
    double borderWidth = 1.25;
    double borderOpacity = 0.0;
    double ambientOpacity = 0.0;

    double hoverLevel = 0.0;        // 0.0 .. 1.0
    QPointF tiltNorm = QPointF(0.0, 0.0); // -1..1 pointer offset from card center

    bool hasRipple = false;
    QPointF rippleOriginNorm = QPointF(0.5, 0.5); // 0..1 inside card
    double rippleProgress = 0.0;                  // 0..1

    // Optional screen-aligned wallpaper backdrop for true Snell refraction
    const QImage *backdrop = nullptr;
    QRectF backdropSourceRect; // Optional: when valid, `backdrop` covers this exact screen-space rect (card crop)
    QRectF screenCardRect;
    QSizeF screenSize;
    int fillMode = 2; // KDE Plasma FillMode: 0=Stretch, 1=Fit, 2=CoverCrop, 6=Center
};

class LiquidGlassRenderer {
public:
    static constexpr double kLiquidRadius = 18.0;
    static constexpr double kClassicRadius = 14.0;

    // Renders the refracted optical glass interior & bevel into an ARGB32_Premultiplied QImage
    // using rounded-rectangle SDF normals, Snell's-law bevel bending, chromatic RGB dispersion,
    // convex magnification, cursor tilt parallax, and optional liquid click ripple.
    // Returns a null image if backdrop is null/empty or pixelSize is invalid.
    static QImage renderRefractedBody(const LiquidGlassParams &params);

    // Same as renderRefractedBody(), but reuses `target` memory when size and format match
    // to eliminate per-frame heap allocations during interactive dragging.
    static bool renderRefractedBodyInto(const LiquidGlassParams &params, QImage &target);

    // High-speed cached renderer for live interactive widgets: reuses a position-independent
    // LiquidLensField LUT and pre-softened backdrop so dragging only samples pixels (~0.15 ms/frame).
    static bool renderRefractedBodyWithCache(const LiquidGlassParams &params,
                                             LiquidLensField &cache,
                                             QImage &target);

    // Paints the full Liquid Glass surface onto `p` at `cardRect`.
    // If `preRenderedBody` is non-null and matches, uses it as the refracted backdrop layer;
    // otherwise composites a fallback translucent glass base suitable for KWin compositor blur.
    static void paintGlassSurface(QPainter &p,
                                  const QRectF &cardRect,
                                  const LiquidGlassParams &params,
                                  const QImage *preRenderedBody = nullptr);

    // Paints a miniature Liquid Glass pill (used for telemetry chips & hover capsules).
    static void paintLiquidPill(QPainter &p,
                                const QRectF &rect,
                                bool isLight,
                                double highlightBoost = 0.0,
                                const QColor &tint = QColor());

    // Generates a rich diagonal chromatic/glass backdrop image for Settings live preview
    // when no wallpaper image is loaded (inspired by liquid glass refraction showcases).
    static QImage createPreviewBackdrop(const QSize &size, bool isLight, const QColor &accent1, const QColor &accent2);
};

} // namespace bw
