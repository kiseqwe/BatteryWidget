#include "core/LiquidGlassRenderer.h"

#include <QLinearGradient>
#include <QPainterPath>
#include <QPen>
#include <QRadialGradient>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace bw {

namespace {

constexpr double kPi = 3.14159265358979323846;

inline double clamp01(double v) {
    return std::clamp(v, 0.0, 1.0);
}

inline uint8_t toByte(double v) {
    return static_cast<uint8_t>(std::clamp(std::lround(v * 255.0), 0L, 255L));
}

struct RgbF {
    double r = 0.0;
    double g = 0.0;
    double b = 0.0;
};

struct ScreenToImgMap {
    double scaleX = 1.0;
    double scaleY = 1.0;
    double offX = 0.0;
    double offY = 0.0;
    int imgW = 0;
    int imgH = 0;
    bool valid = false;

    static ScreenToImgMap create(const QImage &img, const QSizeF &screenSize, int fillMode) {
        ScreenToImgMap m;
        if (img.isNull() || img.width() < 2 || img.height() < 2 ||
            screenSize.width() < 1.0 || screenSize.height() < 1.0) {
            return m;
        }
        m.imgW = img.width();
        m.imgH = img.height();
        const double sw = screenSize.width();
        const double sh = screenSize.height();
        const double iw = static_cast<double>(m.imgW);
        const double ih = static_cast<double>(m.imgH);

        if (fillMode == 0) {
            // Stretch
            m.scaleX = iw / sw;
            m.scaleY = ih / sh;
            m.offX = 0.0;
            m.offY = 0.0;
        } else if (fillMode == 1) {
            // KeepAspectRatio (Fit)
            const double s = std::min(sw / iw, sh / ih);
            const double drawW = iw * s;
            const double drawH = ih * s;
            m.scaleX = 1.0 / s;
            m.scaleY = 1.0 / s;
            m.offX = (sw - drawW) * 0.5;
            m.offY = (sh - drawH) * 0.5;
        } else if (fillMode == 6) {
            // Centered (1:1 relative to screen center)
            const double s = std::max(sw / iw, sh / ih);
            const double drawW = iw * s;
            const double drawH = ih * s;
            m.scaleX = 1.0 / s;
            m.scaleY = 1.0 / s;
            m.offX = (sw - drawW) * 0.5;
            m.offY = (sh - drawH) * 0.5;
        } else {
            // FillMode == 2 (KDE Plasma default): KeepAspectRatioByExpanding (Scaled & Cropped)
            const double s = std::max(sw / iw, sh / ih);
            const double drawW = iw * s;
            const double drawH = ih * s;
            m.scaleX = 1.0 / s;
            m.scaleY = 1.0 / s;
            m.offX = (sw - drawW) * 0.5;
            m.offY = (sh - drawH) * 0.5;
        }
        m.valid = true;
        return m;
    }

    inline void map(double screenX, double screenY, double &imgX, double &imgY) const {
        imgX = (screenX - offX) * scaleX;
        imgY = (screenY - offY) * scaleY;
    }
};

// Fast bilinear sampler over RGB32/ARGB32 QImage with clamped mirror-free edges
inline RgbF sampleBilinear(const QImage &img, double fx, double fy) {
    const int w = img.width();
    const int h = img.height();
    const double cx = std::clamp(fx, 0.0, static_cast<double>(w - 1));
    const double cy = std::clamp(fy, 0.0, static_cast<double>(h - 1));
    const int x0 = static_cast<int>(cx);
    const int y0 = static_cast<int>(cy);
    const int x1 = std::min(x0 + 1, w - 1);
    const int y1 = std::min(y0 + 1, h - 1);
    const double tx = cx - x0;
    const double ty = cy - y0;

    const QRgb *row0 = reinterpret_cast<const QRgb *>(img.constScanLine(y0));
    const QRgb *row1 = reinterpret_cast<const QRgb *>(img.constScanLine(y1));
    const QRgb c00 = row0[x0];
    const QRgb c10 = row0[x1];
    const QRgb c01 = row1[x0];
    const QRgb c11 = row1[x1];

    const double w00 = (1.0 - tx) * (1.0 - ty);
    const double w10 = tx * (1.0 - ty);
    const double w01 = (1.0 - tx) * ty;
    const double w11 = tx * ty;

    constexpr double inv255 = 1.0 / 255.0;
    return {
        (qRed(c00) * w00 + qRed(c10) * w10 + qRed(c01) * w01 + qRed(c11) * w11) * inv255,
        (qGreen(c00) * w00 + qGreen(c10) * w10 + qGreen(c01) * w01 + qGreen(c11) * w11) * inv255,
        (qBlue(c00) * w00 + qBlue(c10) * w10 + qBlue(c01) * w01 + qBlue(c11) * w11) * inv255,
    };
}

// Lightweight 5-tap optical micro-softening so refracted glass stays smooth and artifact-free
inline RgbF sampleSoft(const QImage &img, double fx, double fy, double radiusImg) {
    if (radiusImg < 0.25) {
        return sampleBilinear(img, fx, fy);
    }
    const RgbF c = sampleBilinear(img, fx, fy);
    const RgbF l = sampleBilinear(img, fx - radiusImg, fy);
    const RgbF r = sampleBilinear(img, fx + radiusImg, fy);
    const RgbF t = sampleBilinear(img, fx, fy - radiusImg);
    const RgbF b = sampleBilinear(img, fx, fy + radiusImg);
    return {
        c.r * 0.44 + (l.r + r.r + t.r + b.r) * 0.14,
        c.g * 0.44 + (l.g + r.g + t.g + b.g) * 0.14,
        c.b * 0.44 + (l.b + r.b + t.b + b.b) * 0.14,
    };
}

// Analytical rounded-rectangle SDF and smooth outward unit normal
inline void roundedRectSdf(double px, double py, double hx, double hy, double r,
                           double &outDist, double &outNx, double &outNy) {
    const double sx = (px < 0.0) ? -1.0 : 1.0;
    const double sy = (py < 0.0) ? -1.0 : 1.0;
    const double qx = std::abs(px) - (hx - r);
    const double qy = std::abs(py) - (hy - r);

    if (qx > 0.0 || qy > 0.0) {
        const double ox = std::max(qx, 0.0);
        const double oy = std::max(qy, 0.0);
        const double len = std::hypot(ox, oy);
        outDist = len - r;
        if (len > 1e-6) {
            outNx = sx * (ox / len);
            outNy = sy * (oy / len);
        } else {
            outNx = sx * 0.70710678;
            outNy = sy * 0.70710678;
        }
    } else {
        // Inside the flat inner box; blend smoothly near diagonals so normals never crease harshly
        outDist = std::max(qx, qy) - r;
        const double dx = qx; // <= 0
        const double dy = qy; // <= 0
        const double diff = dx - dy;
        if (std::abs(diff) < 3.0) {
            // Smooth normal blend over 3px diagonal transition band
            const double blend = clamp01((diff + 3.0) / 6.0);
            const double nx = sx * blend;
            const double ny = sy * (1.0 - blend);
            const double len = std::hypot(nx, ny);
            outNx = (len > 1e-6) ? (nx / len) : (sx * 0.70710678);
            outNy = (len > 1e-6) ? (ny / len) : (sy * 0.70710678);
        } else if (dx > dy) {
            outNx = sx;
            outNy = 0.0;
        } else {
            outNx = 0.0;
            outNy = sy;
        }
    }
}

inline QPointF computeLightDirection(const QPointF &tiltNorm, double hoverLevel) {
    // Resting studio top-left key light (-45 deg), smoothly tilting toward cursor on hover
    const double lx = -0.68 + tiltNorm.x() * 0.42 * hoverLevel;
    const double ly = -0.73 + tiltNorm.y() * 0.38 * hoverLevel;
    const double len = std::hypot(lx, ly);
    if (len < 1e-5) {
        return QPointF(-0.68, -0.73);
    }
    return QPointF(lx / len, ly / len);
}

} // namespace

QImage LiquidGlassRenderer::renderRefractedBody(const LiquidGlassParams &params) {
    if (!params.backdrop || params.backdrop->isNull() ||
        params.pixelSize.width() < 2 || params.pixelSize.height() < 2) {
        return {};
    }

    const QImage src = (params.backdrop->format() == QImage::Format_RGB32 ||
                        params.backdrop->format() == QImage::Format_ARGB32 ||
                        params.backdrop->format() == QImage::Format_ARGB32_Premultiplied)
                           ? *params.backdrop
                           : params.backdrop->convertToFormat(QImage::Format_RGB32);

    const ScreenToImgMap mapper = ScreenToImgMap::create(src, params.screenSize, params.fillMode);
    if (!mapper.valid) {
        return {};
    }

    const int pw = params.pixelSize.width();
    const int ph = params.pixelSize.height();
    const double dpr = std::max(1.0, params.dpr);
    const double lw = static_cast<double>(pw) / dpr;
    const double lh = static_cast<double>(ph) / dpr;
    const double hx = lw * 0.5;
    const double hy = lh * 0.5;
    const double radius = std::min({params.cornerRadius, hx, hy});
    const double bevelW = std::clamp(std::min(lw, lh) * 0.23, 11.0, 18.0);

    const double refr = clamp01(params.refraction);
    const double hover = clamp01(params.hoverLevel);
    const QPointF lightDir = computeLightDirection(params.tiltNorm, hover);

    // Subtle cursor-parallax optical tilt across the lens
    const double tiltShiftX = params.tiltNorm.x() * (3.6 * refr * hover);
    const double tiltShiftY = params.tiltNorm.y() * (3.2 * refr * hover);

    // Optical micro-frost radius in source-image pixels (kept crisp like glass, not smeared blur)
    const double avgScale = 0.5 * (mapper.scaleX + mapper.scaleY);
    const double interiorBlurImg = std::clamp((1.15 + (1.0 - refr) * 1.35) * avgScale, 0.40, 2.2);
    const double bevelBlurImg = std::clamp(0.75 * avgScale, 0.35, 1.35);

    // Adaptive glass body tint (clearer than frosted blur so bent light shines through)
    const double rawOp = std::clamp(params.glassOpacity, 0.15, 0.90);
    const double tintAlpha = clamp01(rawOp * (params.isLight ? 0.72 : 0.62) + 0.04 * hover);
    const double surfR = params.surfaceColor.redF();
    const double surfG = params.surfaceColor.greenF();
    const double surfB = params.surfaceColor.blueF();

    // Ripple wave parameters
    const bool rippleActive = params.hasRipple && params.rippleProgress > 0.001 && params.rippleProgress < 0.999;
    const double ripOx = params.rippleOriginNorm.x() * lw;
    const double ripOy = params.rippleOriginNorm.y() * lh;
    const double ripR = params.rippleProgress * std::hypot(lw, lh) * 0.85;
    const double ripEnv = rippleActive ? std::pow(1.0 - params.rippleProgress, 1.85) : 0.0;
    constexpr double ripWidth = 13.0;

    // Screen card center for gentle convex lens magnification
    const double cardLeft = params.screenCardRect.x();
    const double cardTop = params.screenCardRect.y();
    const double cardCenterX = cardLeft + hx;
    const double cardCenterY = cardTop + hy;
    const double magFactor = 1.0 - 0.048 * refr; // ~1.05x subtle crystal magnification

    QImage out(pw, ph, QImage::Format_ARGB32_Premultiplied);
    out.setDevicePixelRatio(dpr);

    for (int y = 0; y < ph; ++y) {
        QRgb *dstRow = reinterpret_cast<QRgb *>(out.scanLine(y));
        const double ly = (static_cast<double>(y) + 0.5) / dpr;
        const double py = ly - hy;
        const double screenBaseY = cardTop + ly;

        for (int x = 0; x < pw; ++x) {
            const double lx = (static_cast<double>(x) + 0.5) / dpr;
            const double px = lx - hx;

            double dist = 0.0, nx = 0.0, ny = 0.0;
            roundedRectSdf(px, py, hx, hy, radius, dist, nx, ny);

            const double cov = clamp01(0.5 - dist * dpr);
            if (cov <= 0.001) {
                dstRow[x] = 0;
                continue;
            }

            const double depth = std::max(0.0, -dist);
            const double u = clamp01(depth / bevelW);
            // Thick rounded-bevel optical slope profile: steep at edge, flat inside
            const double rimCurve = std::pow(1.0 - u, 2.05);

            // Base screen coordinates with subtle convex interior magnification + tilt parallax
            const double screenBaseX = cardLeft + lx;
            double sampleScreenX = cardCenterX + (screenBaseX - cardCenterX) * magFactor + tiltShiftX;
            double sampleScreenY = cardCenterY + (screenBaseY - cardCenterY) * magFactor + tiltShiftY;

            // Snell's-law thick bevel refraction pulls backdrop strongly around the curved glass rim
            const double edgeDisp = refr * 16.5 * rimCurve;
            double dispX = -nx * edgeDisp;
            double dispY = -ny * edgeDisp;

            // Optional interactive liquid click ripple wave
            double rippleCaustic = 0.0;
            double rippleChroma = 0.0;
            if (rippleActive) {
                const double rdx = lx - ripOx;
                const double rdy = ly - ripOy;
                const double rdist = std::hypot(rdx, rdy);
                const double delta = (rdist - ripR) / ripWidth;
                const double gauss = std::exp(-delta * delta * 1.75);
                if (gauss > 0.004 && rdist > 0.5) {
                    const double waveAmp = -delta * gauss * ripEnv * (9.5 * (0.35 + 0.65 * refr));
                    dispX += (rdx / rdist) * waveAmp;
                    dispY += (rdy / rdist) * waveAmp;
                    rippleCaustic = gauss * ripEnv * 0.24;
                    rippleChroma = gauss * ripEnv * 0.16;
                }
            }

            // Chromatic dispersion (prismatic RGB wavelength separation along curved bevel & ripple)
            const double chroma = (0.115 * rimCurve + rippleChroma * 0.85) * refr;
            const double blurImg = bevelBlurImg + (interiorBlurImg - bevelBlurImg) * u;

            double rVal = 0.0, gVal = 0.0, bVal = 0.0;
            if (chroma > 0.012) {
                double ixR = 0.0, iyR = 0.0;
                double ixG = 0.0, iyG = 0.0;
                double ixB = 0.0, iyB = 0.0;
                mapper.map(sampleScreenX + dispX * (1.0 - chroma),
                           sampleScreenY + dispY * (1.0 - chroma), ixR, iyR);
                mapper.map(sampleScreenX + dispX,
                           sampleScreenY + dispY, ixG, iyG);
                mapper.map(sampleScreenX + dispX * (1.0 + chroma),
                           sampleScreenY + dispY * (1.0 + chroma), ixB, iyB);

                // Slightly softer sampling on dispersed R/B prevents moire on monochrome fine patterns
                const double dispBlur = std::max(blurImg * 1.25, 0.75 * avgScale);
                const RgbF cG = sampleSoft(src, ixG, iyG, blurImg);
                const double localSat = std::max({cG.r, cG.g, cG.b}) - std::min({cG.r, cG.g, cG.b});
                const double satGate = 0.22 + 0.78 * clamp01(localSat * 3.5);
                const double rawR = sampleSoft(src, ixR, iyR, dispBlur).r;
                const double rawB = sampleSoft(src, ixB, iyB, dispBlur).b;
                rVal = cG.r + (rawR - cG.r) * satGate;
                gVal = cG.g;
                bVal = cG.b + (rawB - cG.b) * satGate;
            } else {
                double ix = 0.0, iy = 0.0;
                mapper.map(sampleScreenX + dispX, sampleScreenY + dispY, ix, iy);
                const RgbF c = sampleSoft(src, ix, iy, blurImg);
                rVal = c.r;
                gVal = c.g;
                bVal = c.b;
            }

            // Slight optical vibrancy boost through crystal glass (prevents flat grey look)
            const double luma = 0.2126 * rVal + 0.7152 * gVal + 0.0722 * bVal;
            const double satBoost = 1.0 + 0.14 * refr * (0.35 + 0.65 * rimCurve);
            rVal = clamp01(luma + (rVal - luma) * satBoost);
            gVal = clamp01(luma + (gVal - luma) * satBoost);
            bVal = clamp01(luma + (bVal - luma) * satBoost);

            // Blend adaptive glass tint + center readability protection (>= 4.5:1 contrast)
            const double centerReadability = u * (params.isLight ? 0.14 : 0.10);
            const double effTint = clamp01(tintAlpha + centerReadability);
            rVal = rVal * (1.0 - effTint) + surfR * effTint;
            gVal = gVal * (1.0 - effTint) + surfG * effTint;
            bVal = bVal * (1.0 - effTint) + surfB * effTint;

            // Directional internal bevel caustics (light-facing highlight + opposing transmitted bounce)
            const double nDotL = nx * lightDir.x() + ny * lightDir.y();
            const double keySpec = std::pow(std::max(0.0, nDotL), 1.75) * rimCurve;
            const double oppCaustic = std::pow(std::max(0.0, -nDotL), 2.15) * rimCurve;

            const double causticStrength = (params.isLight ? 0.30 : 0.24) * (0.45 + 0.55 * refr);
            const double keyBoost = keySpec * causticStrength * (1.0 + 0.25 * hover);
            const double oppBoost = oppCaustic * causticStrength * 0.70;

            // Whisper-subtle cool/warm crystal edge glint (keeps monochrome wallpapers crisp silver)
            const double prismStrength = rimCurve * refr * (params.isLight ? 0.020 : 0.024);
            const double coolArc = std::max(0.0, nDotL) * prismStrength;
            const double warmArc = std::max(0.0, -nDotL) * prismStrength;

            rVal += keyBoost * 0.97 + oppBoost * 1.02 + warmArc * 0.85 + rippleCaustic;
            gVal += keyBoost * 0.99 + oppBoost * 0.99 + coolArc * 0.35 + warmArc * 0.35 + rippleCaustic;
            bVal += keyBoost * 1.04 + oppBoost * 0.97 + coolArc * 1.10 + rippleCaustic;

            // Delicate inner total-internal-reflection (TIR) bevel groove (~2.4px inside perimeter)
            const double grooveDelta = (depth - 2.4) / 1.4;
            const double groove = std::exp(-grooveDelta * grooveDelta);
            const double grooveDarken = groove * (params.isLight ? 0.065 : 0.17) * (0.4 + 0.6 * refr);
            rVal = clamp01(rVal * (1.0 - grooveDarken));
            gVal = clamp01(gVal * (1.0 - grooveDarken));
            bVal = clamp01(bVal * (1.0 - grooveDarken));

            // Premultiply by anti-aliased edge coverage
            const uint8_t a8 = toByte(cov);
            const uint8_t r8 = toByte(rVal * cov);
            const uint8_t g8 = toByte(gVal * cov);
            const uint8_t b8 = toByte(bVal * cov);
            dstRow[x] = qRgba(r8, g8, b8, a8);
        }
    }

    return out;
}

void LiquidGlassRenderer::paintGlassSurface(QPainter &p,
                                            const QRectF &cardRect,
                                            const LiquidGlassParams &params,
                                            const QImage *preRenderedBody) {
    if (cardRect.width() < 2.0 || cardRect.height() < 2.0) {
        return;
    }

    const bool isLight = params.isLight;
    const double hover = clamp01(params.hoverLevel);
    const double refr = clamp01(params.refraction);
    const double radius = std::min({params.cornerRadius, cardRect.width() * 0.5, cardRect.height() * 0.5});
    const QPointF lightDir = computeLightDirection(params.tiltNorm, hover);

    QPainterPath bodyPath;
    bodyPath.addRoundedRect(cardRect, radius, radius);

    p.save();
    p.setClipPath(bodyPath);

    // 1. Base refracted backdrop OR fallback translucent glass body (when no wallpaper image exists)
    if (preRenderedBody && !preRenderedBody->isNull()) {
        p.drawImage(cardRect, *preRenderedBody);
    } else {
        QColor bodyCol = params.surfaceColor;
        const double baseAlpha = std::clamp(params.glassOpacity * (isLight ? 0.72 : 0.66) + 0.05 * hover, 0.14, 0.92);
        bodyCol.setAlphaF(baseAlpha);
        p.fillPath(bodyPath, bodyCol);

        // Fallback interior curved-bevel sheen when no wallpaper pixels are available
        QRadialGradient domeGrad(
            cardRect.center() + QPointF(lightDir.x() * cardRect.width() * 0.35,
                                        lightDir.y() * cardRect.height() * 0.35),
            std::max(cardRect.width(), cardRect.height()) * 0.85);
        domeGrad.setColorAt(0.0, isLight
                                     ? QColor::fromRgbF(1.0, 1.0, 1.0, 0.34 + 0.08 * hover)
                                     : QColor::fromRgbF(1.0, 1.0, 1.0, 0.10 + 0.05 * hover));
        domeGrad.setColorAt(0.55, Qt::transparent);
        domeGrad.setColorAt(1.0, isLight
                                     ? QColor::fromRgbF(0.0, 0.0, 0.0, 0.05)
                                     : QColor::fromRgbF(0.0, 0.0, 0.0, 0.16));
        p.fillPath(bodyPath, domeGrad);
    }

    // 2. Crisp top-to-bottom convex studio dome sheen (follows lightDir tilt subtly)
    {
        const QPointF startPt = cardRect.center() + QPointF(lightDir.x() * cardRect.width() * 0.55,
                                                            lightDir.y() * cardRect.height() * 0.55);
        const QPointF endPt = cardRect.center() - QPointF(lightDir.x() * cardRect.width() * 0.55,
                                                          lightDir.y() * cardRect.height() * 0.55);
        QLinearGradient sheen(startPt, endPt);
        sheen.setColorAt(0.00, isLight
                                   ? QColor::fromRgbF(1.0, 1.0, 1.0, 0.34 + 0.10 * hover)
                                   : QColor::fromRgbF(1.0, 1.0, 1.0, 0.13 + 0.06 * hover));
        sheen.setColorAt(0.26, isLight
                                   ? QColor::fromRgbF(1.0, 1.0, 1.0, 0.08)
                                   : QColor::fromRgbF(1.0, 1.0, 1.0, 0.02));
        sheen.setColorAt(0.76, Qt::transparent);
        sheen.setColorAt(1.00, isLight
                                   ? QColor::fromRgbF(1.0, 1.0, 1.0, 0.16 + 0.05 * hover)
                                   : QColor::fromRgbF(1.0, 1.0, 1.0, 0.07 + 0.04 * hover));
        p.fillPath(bodyPath, sheen);
    }

    // 3. Subtle ambient gradient wash matching user's chosen accent palette
    const double ambOp = params.ambientOpacity * (1.0 + 0.35 * hover);
    if (ambOp > 0.002) {
        p.save();
        p.setOpacity(p.opacity() * std::min(1.0, ambOp));
        QLinearGradient ambGrad(cardRect.topLeft(), cardRect.bottomRight());
        ambGrad.setColorAt(0.00, params.borderColor1);
        ambGrad.setColorAt(0.50, QColor::fromRgbF(params.borderColor1.redF(),
                                                  params.borderColor1.greenF(),
                                                  params.borderColor1.blueF(), 0.22));
        ambGrad.setColorAt(1.00, params.borderColor2);
        p.fillPath(bodyPath, ambGrad);
        p.restore();
    }

    // 4. Interactive click ripple luminous caustic wave
    if (params.hasRipple && params.rippleProgress > 0.001 && params.rippleProgress < 0.999) {
        const QPointF origin(cardRect.x() + params.rippleOriginNorm.x() * cardRect.width(),
                             cardRect.y() + params.rippleOriginNorm.y() * cardRect.height());
        const double maxR = std::hypot(cardRect.width(), cardRect.height()) * 0.85;
        const double r = std::max(2.0, params.rippleProgress * maxR);
        const double fade = std::pow(1.0 - params.rippleProgress, 1.7);
        const double bandFrac = std::clamp(12.0 / r, 0.04, 0.45);
        const double innerStop = std::max(0.0, 1.0 - bandFrac);

        QRadialGradient ripGrad(origin, r + 6.0);
        ripGrad.setColorAt(0.0, Qt::transparent);
        ripGrad.setColorAt(innerStop, Qt::transparent);
        ripGrad.setColorAt(std::min(0.98, innerStop + bandFrac * 0.55),
                           QColor::fromRgbF(1.0, 1.0, 1.0, (isLight ? 0.36 : 0.28) * fade));
        ripGrad.setColorAt(1.0, Qt::transparent);
        p.fillPath(bodyPath, ripGrad);
    }

    // 5. Inner thick-glass bevel depth shadow (1.8px inset)
    {
        const double inset = 1.8;
        const double innerR = std::max(0.0, radius - inset);
        QColor grooveCol = isLight ? QColor::fromRgbF(0.08, 0.12, 0.18, 0.09)
                                   : QColor::fromRgbF(0.0, 0.0, 0.0, 0.26);
        p.setPen(QPen(grooveCol, 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(cardRect.adjusted(inset, inset, -inset, -inset), innerR, innerR);
    }

    // 6. Signature Liquid Glass dual-arc Fresnel Specular Rim (bright opposing curved corner arcs)
    {
        const double rimW = 1.35 + 0.25 * refr;
        const double innerR = std::max(0.0, radius - rimW);
        QPainterPath rimPath;
        rimPath.setFillRule(Qt::OddEvenFill);
        rimPath.addRoundedRect(cardRect, radius, radius);
        rimPath.addRoundedRect(cardRect.adjusted(rimW, rimW, -rimW, -rimW), innerR, innerR);

        // Align gradient along lightDir so top-left & bottom-right catch bright specular arcs
        const QPointF gStart = cardRect.center() + QPointF(lightDir.x() * cardRect.width() * 0.55,
                                                           lightDir.y() * cardRect.height() * 0.55);
        const QPointF gEnd = cardRect.center() - QPointF(lightDir.x() * cardRect.width() * 0.55,
                                                         lightDir.y() * cardRect.height() * 0.55);

        const double boost = 1.0 + 0.22 * hover;
        const double primaryAlpha = clamp01((isLight ? 0.95 : 0.80) * (0.65 + 0.35 * refr) * boost);
        const double midAlpha = clamp01((isLight ? 0.16 : 0.09) * boost);
        const double secondaryAlpha = clamp01((isLight ? 0.74 : 0.54) * (0.60 + 0.40 * refr) * boost);

        QLinearGradient fresnelGrad(gStart, gEnd);
        fresnelGrad.setColorAt(0.00, QColor::fromRgbF(1.0, 1.0, 1.0, primaryAlpha));
        fresnelGrad.setColorAt(0.18, QColor::fromRgbF(0.95, 0.98, 1.0, primaryAlpha * 0.34));
        fresnelGrad.setColorAt(0.50, QColor::fromRgbF(1.0, 1.0, 1.0, midAlpha));
        fresnelGrad.setColorAt(0.82, QColor::fromRgbF(1.0, 0.98, 0.95, secondaryAlpha * 0.36));
        fresnelGrad.setColorAt(1.00, QColor::fromRgbF(1.0, 1.0, 1.0, secondaryAlpha));
        p.fillPath(rimPath, fresnelGrad);

        // Crisp 0.9px outer optical edge kiss on light-facing rim
        const QColor crispOuter = isLight
                                      ? QColor::fromRgbF(0.10, 0.14, 0.20, 0.16)
                                      : QColor::fromRgbF(1.0, 1.0, 1.0, 0.18 + 0.06 * hover);
        p.setPen(QPen(crispOuter, 0.9));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(cardRect.adjusted(0.45, 0.45, -0.45, -0.45),
                          std::max(0.0, radius - 0.45), std::max(0.0, radius - 0.45));
    }

    // 7. Harmonious user gradient rim tint (when user selects wallpaper/system/preset/custom border)
    const double gradBorderOp = clamp01(params.borderOpacity + (params.borderOpacity > 0.005 ? 0.14 * hover : 0.0));
    if (gradBorderOp > 0.005) {
        const double bw = std::max(1.25, params.borderWidth);
        const double innerR = std::max(0.0, radius - bw);
        QPainterPath ringPath;
        ringPath.setFillRule(Qt::OddEvenFill);
        ringPath.addRoundedRect(cardRect, radius, radius);
        ringPath.addRoundedRect(cardRect.adjusted(bw, bw, -bw, -bw), innerR, innerR);

        QLinearGradient borderGrad(cardRect.topLeft(), cardRect.bottomRight());
        borderGrad.setColorAt(0.0, params.borderColor1);
        borderGrad.setColorAt(1.0, params.borderColor2);

        p.save();
        // Blend slightly softer over Fresnel specular so the glass rim stays luminous and organic
        p.setOpacity(p.opacity() * gradBorderOp * 0.72);
        p.fillPath(ringPath, borderGrad);
        p.restore();
    }

    p.restore();
}

void LiquidGlassRenderer::paintLiquidPill(QPainter &p,
                                          const QRectF &rect,
                                          bool isLight,
                                          double highlightBoost,
                                          const QColor &tint) {
    if (rect.width() < 2.0 || rect.height() < 2.0) {
        return;
    }
    const double r = rect.height() * 0.5;
    QPainterPath pillPath;
    pillPath.addRoundedRect(rect, r, r);

    p.save();
    p.setClipPath(pillPath);

    // Subtle glass pill interior gradient
    QLinearGradient fillGrad(rect.topLeft(), rect.bottomLeft());
    if (tint.isValid()) {
        QColor top = tint;
        top.setAlphaF(clamp01(tint.alphaF() * 1.18 + 0.05 * highlightBoost));
        QColor bot = tint;
        bot.setAlphaF(clamp01(tint.alphaF() * 0.78));
        fillGrad.setColorAt(0.0, top);
        fillGrad.setColorAt(1.0, bot);
    } else if (isLight) {
        fillGrad.setColorAt(0.0, QColor::fromRgbF(1.0, 1.0, 1.0, 0.56 + 0.14 * highlightBoost));
        fillGrad.setColorAt(1.0, QColor::fromRgbF(0.90, 0.93, 0.97, 0.34 + 0.10 * highlightBoost));
    } else {
        fillGrad.setColorAt(0.0, QColor::fromRgbF(1.0, 1.0, 1.0, 0.14 + 0.08 * highlightBoost));
        fillGrad.setColorAt(1.0, QColor::fromRgbF(1.0, 1.0, 1.0, 0.05 + 0.04 * highlightBoost));
    }
    p.fillPath(pillPath, fillGrad);

    // Fresnel specular rim around pill
    QLinearGradient rimGrad(rect.topLeft(), rect.bottomRight());
    if (isLight) {
        rimGrad.setColorAt(0.0, QColor::fromRgbF(1.0, 1.0, 1.0, 0.85));
        rimGrad.setColorAt(0.5, QColor::fromRgbF(0.15, 0.20, 0.28, 0.16));
        rimGrad.setColorAt(1.0, QColor::fromRgbF(1.0, 1.0, 1.0, 0.52));
    } else {
        rimGrad.setColorAt(0.0, QColor::fromRgbF(1.0, 1.0, 1.0, 0.42 + 0.16 * highlightBoost));
        rimGrad.setColorAt(0.5, QColor::fromRgbF(1.0, 1.0, 1.0, 0.10));
        rimGrad.setColorAt(1.0, QColor::fromRgbF(1.0, 1.0, 1.0, 0.26 + 0.12 * highlightBoost));
    }
    p.setPen(QPen(QBrush(rimGrad), 1.0));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(rect.adjusted(0.5, 0.5, -0.5, -0.5), std::max(0.0, r - 0.5), std::max(0.0, r - 0.5));
    p.restore();
}

QImage LiquidGlassRenderer::createPreviewBackdrop(const QSize &size,
                                                  bool isLight,
                                                  const QColor &accent1,
                                                  const QColor &accent2) {
    const int w = std::max(16, size.width());
    const int h = std::max(16, size.height());
    QImage img(w, h, QImage::Format_RGB32);

    // Rich diagonal luminous ribbons so optical bevel refraction & chromatic bending
    // are immediately legible in the Settings preview (just like the reference showcase)
    const QColor c1 = accent1.isValid() ? accent1 : QColor(0x62, 0xb8, 0x7e);
    const QColor c2 = accent2.isValid() ? accent2 : QColor(0x38, 0xbd, 0xf8);

    const QColor palette[6] = {
        isLight ? QColor(0xdf, 0xe7, 0xf2) : QColor(0x11, 0x15, 0x1c),
        c1,
        isLight ? QColor(0xf6, 0xd8, 0xae) : QColor(0x28, 0x33, 0x46),
        c2,
        isLight ? QColor(0xd5, 0xe8, 0xf8) : QColor(0x18, 0x22, 0x2d),
        isLight ? QColor(0xe9, 0xd8, 0xf5) : QColor(0x3a, 0x27, 0x44),
    };

    for (int y = 0; y < h; ++y) {
        QRgb *row = reinterpret_cast<QRgb *>(img.scanLine(y));
        for (int x = 0; x < w; ++x) {
            // Diagonal stripe coordinate (~55 deg)
            const double diag = (x * 0.78 + y * 0.62) / 28.0;
            const double bandPos = diag - std::floor(diag);
            const int idx0 = ((static_cast<int>(std::floor(diag)) % 6) + 6) % 6;
            const int idx1 = (idx0 + 1) % 6;

            // Rounded cylindrical tube shading across each diagonal ribbon
            const double tube = std::sin(bandPos * kPi);
            const double shade = isLight ? (0.78 + 0.24 * tube) : (0.34 + 0.72 * std::pow(tube, 0.75));
            const double mix = clamp01((bandPos - 0.80) / 0.20);

            const QColor &a = palette[idx0];
            const QColor &b = palette[idx1];
            const double r = clamp01((a.redF() * (1.0 - mix) + b.redF() * mix) * shade);
            const double g = clamp01((a.greenF() * (1.0 - mix) + b.greenF() * mix) * shade);
            const double bl = clamp01((a.blueF() * (1.0 - mix) + b.blueF() * mix) * shade);
            row[x] = qRgb(toByte(r), toByte(g), toByte(bl));
        }
    }
    return img;
}

} // namespace bw
