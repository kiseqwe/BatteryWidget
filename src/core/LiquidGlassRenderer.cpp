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

    static ScreenToImgMap create(const QImage &img,
                                 const QSizeF &screenSize,
                                 int fillMode,
                                 const QRectF &backdropSourceRect = {}) {
        ScreenToImgMap m;
        if (img.isNull() || img.width() < 2 || img.height() < 2) {
            return m;
        }
        m.imgW = img.width();
        m.imgH = img.height();
        const double iw = static_cast<double>(m.imgW);
        const double ih = static_cast<double>(m.imgH);

        if (backdropSourceRect.isValid() && backdropSourceRect.width() >= 1.0 && backdropSourceRect.height() >= 1.0) {
            m.scaleX = iw / backdropSourceRect.width();
            m.scaleY = ih / backdropSourceRect.height();
            m.offX = backdropSourceRect.x();
            m.offY = backdropSourceRect.y();
            m.valid = true;
            return m;
        }

        if (screenSize.width() < 1.0 || screenSize.height() < 1.0) {
            return m;
        }
        const double sw = screenSize.width();
        const double sh = screenSize.height();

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

// Fast bilinear sampler over RGB32/ARGB32 raw pixel buffer with clamped mirror-free edges
inline RgbF sampleBilinearRaw(const uint8_t *bits, int bpl, int w, int h, double fx, double fy) {
    const double cx = std::clamp(fx, 0.0, static_cast<double>(w - 1));
    const double cy = std::clamp(fy, 0.0, static_cast<double>(h - 1));
    const int x0 = static_cast<int>(cx);
    const int y0 = static_cast<int>(cy);
    const int x1 = (x0 + 1 < w) ? (x0 + 1) : x0;
    const int y1 = (y0 + 1 < h) ? (y0 + 1) : y0;
    const double tx = cx - x0;
    const double ty = cy - y0;

    const QRgb *row0 = reinterpret_cast<const QRgb *>(bits + static_cast<size_t>(y0) * static_cast<size_t>(bpl));
    const QRgb *row1 = reinterpret_cast<const QRgb *>(bits + static_cast<size_t>(y1) * static_cast<size_t>(bpl));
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

inline double sampleBilinearChannelRaw(const uint8_t *bits, int bpl, int w, int h, double fx, double fy, int shift) {
    const double cx = std::clamp(fx, 0.0, static_cast<double>(w - 1));
    const double cy = std::clamp(fy, 0.0, static_cast<double>(h - 1));
    const int x0 = static_cast<int>(cx);
    const int y0 = static_cast<int>(cy);
    const int x1 = (x0 + 1 < w) ? (x0 + 1) : x0;
    const int y1 = (y0 + 1 < h) ? (y0 + 1) : y0;
    const double tx = cx - x0;
    const double ty = cy - y0;

    const QRgb *row0 = reinterpret_cast<const QRgb *>(bits + static_cast<size_t>(y0) * static_cast<size_t>(bpl));
    const QRgb *row1 = reinterpret_cast<const QRgb *>(bits + static_cast<size_t>(y1) * static_cast<size_t>(bpl));
    const double v00 = static_cast<double>((row0[x0] >> shift) & 0xffu);
    const double v10 = static_cast<double>((row0[x1] >> shift) & 0xffu);
    const double v01 = static_cast<double>((row1[x0] >> shift) & 0xffu);
    const double v11 = static_cast<double>((row1[x1] >> shift) & 0xffu);

    const double top = v00 + (v10 - v00) * tx;
    const double bot = v01 + (v11 - v01) * tx;
    return (top + (bot - top) * ty) * (1.0 / 255.0);
}

// Lightweight 5-tap optical micro-softening so refracted glass stays smooth and artifact-free
inline RgbF sampleSoftRaw(const uint8_t *bits, int bpl, int w, int h, double fx, double fy, double radiusImg) {
    if (radiusImg < 0.25) {
        return sampleBilinearRaw(bits, bpl, w, h, fx, fy);
    }
    const RgbF c = sampleBilinearRaw(bits, bpl, w, h, fx, fy);
    const RgbF l = sampleBilinearRaw(bits, bpl, w, h, fx - radiusImg, fy);
    const RgbF r = sampleBilinearRaw(bits, bpl, w, h, fx + radiusImg, fy);
    const RgbF t = sampleBilinearRaw(bits, bpl, w, h, fx, fy - radiusImg);
    const RgbF b = sampleBilinearRaw(bits, bpl, w, h, fx, fy + radiusImg);
    return {
        c.r * 0.44 + (l.r + r.r + t.r + b.r) * 0.14,
        c.g * 0.44 + (l.g + r.g + t.g + b.g) * 0.14,
        c.b * 0.44 + (l.b + r.b + t.b + b.b) * 0.14,
    };
}

inline double sampleSoftChannelRaw(const uint8_t *bits, int bpl, int w, int h, double fx, double fy, double radiusImg, int shift) {
    if (radiusImg < 0.25) {
        return sampleBilinearChannelRaw(bits, bpl, w, h, fx, fy, shift);
    }
    const double c = sampleBilinearChannelRaw(bits, bpl, w, h, fx, fy, shift);
    const double l = sampleBilinearChannelRaw(bits, bpl, w, h, fx - radiusImg, fy, shift);
    const double r = sampleBilinearChannelRaw(bits, bpl, w, h, fx + radiusImg, fy, shift);
    const double t = sampleBilinearChannelRaw(bits, bpl, w, h, fx, fy - radiusImg, shift);
    const double b = sampleBilinearChannelRaw(bits, bpl, w, h, fx, fy + radiusImg, shift);
    return c * 0.44 + (l + r + t + b) * 0.14;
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
    QImage out;
    if (!renderRefractedBodyInto(params, out)) {
        return {};
    }
    return out;
}

bool LiquidGlassRenderer::renderRefractedBodyInto(const LiquidGlassParams &params, QImage &out) {
    if (!params.backdrop || params.backdrop->isNull() ||
        params.pixelSize.width() < 2 || params.pixelSize.height() < 2) {
        return false;
    }

    const QImage src = (params.backdrop->format() == QImage::Format_RGB32 ||
                        params.backdrop->format() == QImage::Format_ARGB32 ||
                        params.backdrop->format() == QImage::Format_ARGB32_Premultiplied)
                           ? *params.backdrop
                           : params.backdrop->convertToFormat(QImage::Format_RGB32);

    const ScreenToImgMap mapper = ScreenToImgMap::create(src, params.screenSize, params.fillMode, params.backdropSourceRect);
    if (!mapper.valid) {
        return false;
    }

    const uint8_t *srcBits = src.constBits();
    const int srcBpl = src.bytesPerLine();
    const int srcW = src.width();
    const int srcH = src.height();

    const int pw = params.pixelSize.width();
    const int ph = params.pixelSize.height();
    const double dpr = std::max(1.0, params.dpr);
    const double invDpr = 1.0 / dpr;
    const double lw = static_cast<double>(pw) * invDpr;
    const double lh = static_cast<double>(ph) * invDpr;
    const double hx = lw * 0.5;
    const double hy = lh * 0.5;
    const double radius = std::min({params.cornerRadius, hx, hy});
    const double bevelW = std::clamp(std::min(lw, lh) * 0.23, 11.0, 18.0);
    const double invBevelW = 1.0 / bevelW;

    const double refr = clamp01(params.refraction);
    const double hover = clamp01(params.hoverLevel);
    const QPointF lightDir = computeLightDirection(params.tiltNorm, hover);
    const double lightX = lightDir.x();
    const double lightY = lightDir.y();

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
    constexpr double invRipWidth = 1.0 / ripWidth;

    // Screen card center for gentle convex lens magnification
    const double cardLeft = params.screenCardRect.x();
    const double cardTop = params.screenCardRect.y();
    const double cardCenterX = cardLeft + hx;
    const double cardCenterY = cardTop + hy;
    const double magFactor = 1.0 - 0.048 * refr; // ~1.05x subtle crystal magnification

    const double interiorReadability = params.isLight ? 0.14 : 0.10;
    const double interiorEffTint = clamp01(tintAlpha + interiorReadability);
    const double interiorInvTint = 1.0 - interiorEffTint;
    const double interiorSurfR = surfR * interiorEffTint;
    const double interiorSurfG = surfG * interiorEffTint;
    const double interiorSurfB = surfB * interiorEffTint;
    const double interiorSatBoost = 1.0 + 0.14 * refr * 0.35;
    const double causticStrength = (params.isLight ? 0.30 : 0.24) * (0.45 + 0.55 * refr);
    const double keyScale = causticStrength * (1.0 + 0.25 * hover);
    const double oppScale = causticStrength * 0.70;
    const double prismScale = refr * (params.isLight ? 0.020 : 0.024);
    const double grooveScale = (params.isLight ? 0.065 : 0.17) * (0.4 + 0.6 * refr);
    const double minDispBlur = 0.75 * avgScale;
    const double innerMagConstX = cardCenterX + (cardLeft - cardCenterX) * magFactor + tiltShiftX;
    const double innerMagConstY = cardCenterY + (cardTop - cardCenterY) * magFactor + tiltShiftY;

    if (out.size() != QSize(pw, ph) || out.format() != QImage::Format_ARGB32_Premultiplied) {
        out = QImage(pw, ph, QImage::Format_ARGB32_Premultiplied);
    }
    out.setDevicePixelRatio(dpr);

    for (int y = 0; y < ph; ++y) {
        QRgb *dstRow = reinterpret_cast<QRgb *>(out.scanLine(y));
        const double ly = (static_cast<double>(y) + 0.5) * invDpr;
        const double py = ly - hy;
        const double sampleBaseY = innerMagConstY + ly * magFactor;
        const bool yInFlatBand = !rippleActive && (ly > bevelW + 0.5) && (ly < lh - bevelW - 0.5);

        for (int x = 0; x < pw; ++x) {
            const double lx = (static_cast<double>(x) + 0.5) * invDpr;

            // Ultra-fast flat interior path: zero SDF/pow/exp/chromatic dispersion work
            if (yInFlatBand && (lx > bevelW + 0.5) && (lx < lw - bevelW - 0.5)) {
                const double sampleBaseX = innerMagConstX + lx * magFactor;
                double ix = 0.0, iy = 0.0;
                mapper.map(sampleBaseX, sampleBaseY, ix, iy);
                const RgbF c = sampleSoftRaw(srcBits, srcBpl, srcW, srcH, ix, iy, interiorBlurImg);
                const double luma = 0.2126 * c.r + 0.7152 * c.g + 0.0722 * c.b;
                const double rVal = clamp01(luma + (c.r - luma) * interiorSatBoost) * interiorInvTint + interiorSurfR;
                const double gVal = clamp01(luma + (c.g - luma) * interiorSatBoost) * interiorInvTint + interiorSurfG;
                const double bVal = clamp01(luma + (c.b - luma) * interiorSatBoost) * interiorInvTint + interiorSurfB;
                dstRow[x] = qRgba(toByte(rVal), toByte(gVal), toByte(bVal), 255);
                continue;
            }

            const double px = lx - hx;
            double dist = 0.0, nx = 0.0, ny = 0.0;
            roundedRectSdf(px, py, hx, hy, radius, dist, nx, ny);

            const double cov = clamp01(0.5 - dist * dpr);
            if (cov <= 0.001) {
                dstRow[x] = 0;
                continue;
            }

            const double depth = (dist < 0.0) ? -dist : 0.0;
            const double u = clamp01(depth * invBevelW);
            const bool inBevel = (u < 1.0);
            // Thick rounded-bevel optical slope profile: steep at edge, flat inside
            const double rimCurve = inBevel ? std::pow(1.0 - u, 2.05) : 0.0;

            const double sampleScreenX = innerMagConstX + lx * magFactor;
            const double sampleScreenY = sampleBaseY;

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
                const double delta = (rdist - ripR) * invRipWidth;
                if (std::abs(delta) < 2.2) {
                    const double gauss = std::exp(-delta * delta * 1.75);
                    if (gauss > 0.004 && rdist > 0.5) {
                        const double invRdist = 1.0 / rdist;
                        const double waveAmp = -delta * gauss * ripEnv * (9.5 * (0.35 + 0.65 * refr));
                        dispX += rdx * invRdist * waveAmp;
                        dispY += rdy * invRdist * waveAmp;
                        rippleCaustic = gauss * ripEnv * 0.24;
                        rippleChroma = gauss * ripEnv * 0.16;
                    }
                }
            }

            // Chromatic dispersion (prismatic RGB wavelength separation along curved bevel & ripple)
            const double chroma = (0.115 * rimCurve + rippleChroma * 0.85) * refr;
            const double blurImg = bevelBlurImg + (interiorBlurImg - bevelBlurImg) * u;

            double rVal = 0.0, gVal = 0.0, bVal = 0.0;
            if (chroma > 0.012) {
                double ixG = 0.0, iyG = 0.0;
                mapper.map(sampleScreenX + dispX, sampleScreenY + dispY, ixG, iyG);
                const RgbF cG = sampleSoftRaw(srcBits, srcBpl, srcW, srcH, ixG, iyG, blurImg);
                const double localSat = std::max({cG.r, cG.g, cG.b}) - std::min({cG.r, cG.g, cG.b});
                const double satGate = 0.22 + 0.78 * clamp01(localSat * 3.5);
                const double dispBlur = std::max(blurImg * 1.25, minDispBlur);

                double ixR = 0.0, iyR = 0.0;
                double ixB = 0.0, iyB = 0.0;
                mapper.map(sampleScreenX + dispX * (1.0 - chroma),
                           sampleScreenY + dispY * (1.0 - chroma), ixR, iyR);
                mapper.map(sampleScreenX + dispX * (1.0 + chroma),
                           sampleScreenY + dispY * (1.0 + chroma), ixB, iyB);

                // Single-channel R/B reads cut 2/3 of dispersion sampling cost while preventing moire
                const double rawR = sampleSoftChannelRaw(srcBits, srcBpl, srcW, srcH, ixR, iyR, dispBlur, 16);
                const double rawB = sampleSoftChannelRaw(srcBits, srcBpl, srcW, srcH, ixB, iyB, dispBlur, 0);
                rVal = cG.r + (rawR - cG.r) * satGate;
                gVal = cG.g;
                bVal = cG.b + (rawB - cG.b) * satGate;
            } else {
                double ix = 0.0, iy = 0.0;
                mapper.map(sampleScreenX + dispX, sampleScreenY + dispY, ix, iy);
                const RgbF c = sampleSoftRaw(srcBits, srcBpl, srcW, srcH, ix, iy, blurImg);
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
            const double effTint = clamp01(tintAlpha + u * interiorReadability);
            const double invTint = 1.0 - effTint;
            rVal = rVal * invTint + surfR * effTint;
            gVal = gVal * invTint + surfG * effTint;
            bVal = bVal * invTint + surfB * effTint;

            if (inBevel || rippleCaustic > 0.0) {
                if (inBevel) {
                    const double nDotL = nx * lightX + ny * lightY;
                    const double keySpec = (nDotL > 0.0) ? std::pow(nDotL, 1.75) * rimCurve : 0.0;
                    const double oppCaustic = (nDotL < 0.0) ? std::pow(-nDotL, 2.15) * rimCurve : 0.0;

                    const double keyBoost = keySpec * keyScale;
                    const double oppBoost = oppCaustic * oppScale;
                    const double prismStrength = rimCurve * prismScale;
                    const double coolArc = (nDotL > 0.0) ? nDotL * prismStrength : 0.0;
                    const double warmArc = (nDotL < 0.0) ? -nDotL * prismStrength : 0.0;

                    rVal += keyBoost * 0.97 + oppBoost * 1.02 + warmArc * 0.85 + rippleCaustic;
                    gVal += keyBoost * 0.99 + oppBoost * 0.99 + coolArc * 0.35 + warmArc * 0.35 + rippleCaustic;
                    bVal += keyBoost * 1.04 + oppBoost * 0.97 + coolArc * 1.10 + rippleCaustic;

                    // Delicate inner total-internal-reflection (TIR) bevel groove (~2.4px inside perimeter)
                    const double grooveDelta = (depth - 2.4) * (1.0 / 1.4);
                    if (std::abs(grooveDelta) < 3.2) {
                        const double grooveDarken = std::exp(-grooveDelta * grooveDelta) * grooveScale;
                        const double keep = 1.0 - grooveDarken;
                        rVal = clamp01(rVal * keep);
                        gVal = clamp01(gVal * keep);
                        bVal = clamp01(bVal * keep);
                    }
                } else {
                    rVal = clamp01(rVal + rippleCaustic);
                    gVal = clamp01(gVal + rippleCaustic);
                    bVal = clamp01(bVal + rippleCaustic);
                }
            }

            // Premultiply by anti-aliased edge coverage
            const uint8_t a8 = toByte(cov);
            const uint8_t r8 = toByte(rVal * cov);
            const uint8_t g8 = toByte(gVal * cov);
            const uint8_t b8 = toByte(bVal * cov);
            dstRow[x] = qRgba(r8, g8, b8, a8);
        }
    }

    return true;
}

namespace {

struct RgbF32 {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
};

inline uint8_t toByteF32(float v) {
    const int iv = static_cast<int>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
    return static_cast<uint8_t>(iv);
}

inline RgbF32 sampleBilinearF32(const uint8_t *bits, int bpl, int w, int h, float fx, float fy) {
    const float maxX = static_cast<float>(w - 1);
    const float maxY = static_cast<float>(h - 1);
    const float cx = (fx < 0.0f) ? 0.0f : ((fx > maxX) ? maxX : fx);
    const float cy = (fy < 0.0f) ? 0.0f : ((fy > maxY) ? maxY : fy);
    const int x0 = static_cast<int>(cx);
    const int y0 = static_cast<int>(cy);
    const int x1 = (x0 + 1 < w) ? (x0 + 1) : x0;
    const int y1 = (y0 + 1 < h) ? (y0 + 1) : y0;
    const float tx = cx - static_cast<float>(x0);
    const float ty = cy - static_cast<float>(y0);

    const QRgb *row0 = reinterpret_cast<const QRgb *>(bits + static_cast<size_t>(y0) * static_cast<size_t>(bpl));
    const QRgb *row1 = reinterpret_cast<const QRgb *>(bits + static_cast<size_t>(y1) * static_cast<size_t>(bpl));
    const QRgb c00 = row0[x0];
    const QRgb c10 = row0[x1];
    const QRgb c01 = row1[x0];
    const QRgb c11 = row1[x1];

    const float itx = 1.0f - tx;
    const float ity = 1.0f - ty;
    const float w00 = itx * ity;
    const float w10 = tx * ity;
    const float w01 = itx * ty;
    const float w11 = tx * ty;

    constexpr float inv255 = 1.0f / 255.0f;
    return {
        (qRed(c00) * w00 + qRed(c10) * w10 + qRed(c01) * w01 + qRed(c11) * w11) * inv255,
        (qGreen(c00) * w00 + qGreen(c10) * w10 + qGreen(c01) * w01 + qGreen(c11) * w11) * inv255,
        (qBlue(c00) * w00 + qBlue(c10) * w10 + qBlue(c01) * w01 + qBlue(c11) * w11) * inv255,
    };
}

inline float sampleBilinearChannelF32(const uint8_t *bits, int bpl, int w, int h, float fx, float fy, int shift) {
    const float maxX = static_cast<float>(w - 1);
    const float maxY = static_cast<float>(h - 1);
    const float cx = (fx < 0.0f) ? 0.0f : ((fx > maxX) ? maxX : fx);
    const float cy = (fy < 0.0f) ? 0.0f : ((fy > maxY) ? maxY : fy);
    const int x0 = static_cast<int>(cx);
    const int y0 = static_cast<int>(cy);
    const int x1 = (x0 + 1 < w) ? (x0 + 1) : x0;
    const int y1 = (y0 + 1 < h) ? (y0 + 1) : y0;
    const float tx = cx - static_cast<float>(x0);
    const float ty = cy - static_cast<float>(y0);

    const QRgb *row0 = reinterpret_cast<const QRgb *>(bits + static_cast<size_t>(y0) * static_cast<size_t>(bpl));
    const QRgb *row1 = reinterpret_cast<const QRgb *>(bits + static_cast<size_t>(y1) * static_cast<size_t>(bpl));
    const float v00 = static_cast<float>((row0[x0] >> shift) & 0xffu);
    const float v10 = static_cast<float>((row0[x1] >> shift) & 0xffu);
    const float v01 = static_cast<float>((row1[x0] >> shift) & 0xffu);
    const float v11 = static_cast<float>((row1[x1] >> shift) & 0xffu);

    const float top = v00 + (v10 - v00) * tx;
    const float bot = v01 + (v11 - v01) * tx;
    return (top + (bot - top) * ty) * (1.0f / 255.0f);
}

QImage buildSoftBackdrop(const QImage &src, double radiusImg) {
    if (radiusImg < 0.25 || src.isNull() || src.width() < 2 || src.height() < 2) {
        return src;
    }
    const int w = src.width();
    const int h = src.height();
    const uint8_t *bits = src.constBits();
    const int bpl = src.bytesPerLine();
    QImage dst(w, h, QImage::Format_RGB32);
    const float r = static_cast<float>(radiusImg);

    for (int y = 0; y < h; ++y) {
        QRgb *outRow = reinterpret_cast<QRgb *>(dst.scanLine(y));
        const float fy = static_cast<float>(y);
        for (int x = 0; x < w; ++x) {
            const float fx = static_cast<float>(x);
            const RgbF32 c = sampleBilinearF32(bits, bpl, w, h, fx, fy);
            const RgbF32 l = sampleBilinearF32(bits, bpl, w, h, fx - r, fy);
            const RgbF32 ri = sampleBilinearF32(bits, bpl, w, h, fx + r, fy);
            const RgbF32 t = sampleBilinearF32(bits, bpl, w, h, fx, fy - r);
            const RgbF32 b = sampleBilinearF32(bits, bpl, w, h, fx, fy + r);
            const float rv = c.r * 0.44f + (l.r + ri.r + t.r + b.r) * 0.14f;
            const float gv = c.g * 0.44f + (l.g + ri.g + t.g + b.g) * 0.14f;
            const float bv = c.b * 0.44f + (l.b + ri.b + t.b + b.b) * 0.14f;
            outRow[x] = qRgb(toByteF32(rv), toByteF32(gv), toByteF32(bv));
        }
    }
    return dst;
}

} // namespace

bool LiquidGlassRenderer::renderRefractedBodyWithCache(const LiquidGlassParams &params,
                                                       LiquidLensField &cache,
                                                       QImage &out) {
    if (!params.backdrop || params.backdrop->isNull() ||
        params.pixelSize.width() < 2 || params.pixelSize.height() < 2) {
        return false;
    }

    const QImage srcRaw = (params.backdrop->format() == QImage::Format_RGB32 ||
                           params.backdrop->format() == QImage::Format_ARGB32 ||
                           params.backdrop->format() == QImage::Format_ARGB32_Premultiplied)
                              ? *params.backdrop
                              : params.backdrop->convertToFormat(QImage::Format_RGB32);

    const ScreenToImgMap mapper = ScreenToImgMap::create(srcRaw, params.screenSize, params.fillMode, params.backdropSourceRect);
    if (!mapper.valid) {
        return false;
    }

    const int pw = params.pixelSize.width();
    const int ph = params.pixelSize.height();
    const double dpr = std::max(1.0, params.dpr);
    const double refr = clamp01(params.refraction);
    const double hover = clamp01(params.hoverLevel);
    const double avgScale = 0.5 * (mapper.scaleX + mapper.scaleY);
    const double softRadius = std::clamp((0.95 + (1.0 - refr) * 1.15) * avgScale, 0.35, 1.9);
    const int softRadiusQ = static_cast<int>(std::lround(softRadius * 20.0));

    // Pre-soften the compact <=768px wallpaper once per wallpaper/refraction change
    if (cache.softBackdrop.isNull() ||
        cache.softBackdropKey != params.backdrop->cacheKey() ||
        cache.softRadiusQ != softRadiusQ) {
        cache.softBackdrop = buildSoftBackdrop(srcRaw, softRadius);
        cache.softBackdropKey = params.backdrop->cacheKey();
        cache.softRadiusQ = softRadiusQ;
    }

    const int dprQ = static_cast<int>(std::lround(dpr * 100.0));
    const int scrW = static_cast<int>(std::lround(params.screenSize.width()));
    const int scrH = static_cast<int>(std::lround(params.screenSize.height()));
    const int scaleXQ = static_cast<int>(std::lround(mapper.scaleX * 10000.0));
    const int scaleYQ = static_cast<int>(std::lround(mapper.scaleY * 10000.0));
    const int refrQ = static_cast<int>(std::lround(refr * 1000.0));
    const int opQ = static_cast<int>(std::lround(std::clamp(params.glassOpacity, 0.15, 0.90) * 1000.0));
    const QRgb surfaceRgba = params.surfaceColor.rgba();
    const int hoverQ = static_cast<int>(std::lround(hover * 40.0));
    const int tiltXQ = static_cast<int>(std::lround(params.tiltNorm.x() * 40.0));
    const int tiltYQ = static_cast<int>(std::lround(params.tiltNorm.y() * 40.0));
    const bool rippleActive = params.hasRipple && params.rippleProgress > 0.001 && params.rippleProgress < 0.999;
    const int rippleQ = rippleActive ? static_cast<int>(std::lround(params.rippleProgress * 60.0)) : -1;
    const int rippleOxQ = rippleActive ? static_cast<int>(std::lround(params.rippleOriginNorm.x() * 100.0)) : 0;
    const int rippleOyQ = rippleActive ? static_cast<int>(std::lround(params.rippleOriginNorm.y() * 100.0)) : 0;
    const int radiusQ = static_cast<int>(std::lround(params.cornerRadius * 10.0));

    const bool lutMatch = cache.valid &&
                          cache.pw == pw && cache.ph == ph && cache.dprQ == dprQ &&
                          cache.scrW == scrW && cache.scrH == scrH && cache.fillMode == params.fillMode &&
                          cache.scaleXQ == scaleXQ && cache.scaleYQ == scaleYQ &&
                          cache.refrQ == refrQ && cache.opQ == opQ && cache.surfaceRgba == surfaceRgba &&
                          cache.isLight == params.isLight && cache.hoverQ == hoverQ &&
                          cache.tiltXQ == tiltXQ && cache.tiltYQ == tiltYQ &&
                          cache.rippleQ == rippleQ && cache.rippleOxQ == rippleOxQ && cache.rippleOyQ == rippleOyQ &&
                          cache.radiusQ == radiusQ &&
                          cache.pixels.size() == static_cast<size_t>(pw) * static_cast<size_t>(ph);

    if (!lutMatch) {
        cache.pixels.resize(static_cast<size_t>(pw) * static_cast<size_t>(ph));

        const double invDpr = 1.0 / dpr;
        const double lw = static_cast<double>(pw) * invDpr;
        const double lh = static_cast<double>(ph) * invDpr;
        const double hx = lw * 0.5;
        const double hy = lh * 0.5;
        const double radius = std::min({params.cornerRadius, hx, hy});
        const double bevelW = std::clamp(std::min(lw, lh) * 0.23, 11.0, 18.0);
        const double invBevelW = 1.0 / bevelW;

        const QPointF lightDir = computeLightDirection(params.tiltNorm, hover);
        const double lightX = lightDir.x();
        const double lightY = lightDir.y();
        const double tiltShiftX = params.tiltNorm.x() * (3.6 * refr * hover);
        const double tiltShiftY = params.tiltNorm.y() * (3.2 * refr * hover);

        const double rawOp = std::clamp(params.glassOpacity, 0.15, 0.90);
        const double tintAlpha = clamp01(rawOp * (params.isLight ? 0.72 : 0.62) + 0.04 * hover);
        const double surfR = params.surfaceColor.redF();
        const double surfG = params.surfaceColor.greenF();
        const double surfB = params.surfaceColor.blueF();

        const double ripOx = params.rippleOriginNorm.x() * lw;
        const double ripOy = params.rippleOriginNorm.y() * lh;
        const double ripR = params.rippleProgress * std::hypot(lw, lh) * 0.85;
        const double ripEnv = rippleActive ? std::pow(1.0 - params.rippleProgress, 1.85) : 0.0;
        constexpr double invRipWidth = 1.0 / 13.0;

        const double magFactor = 1.0 - 0.048 * refr;
        const double interiorReadability = params.isLight ? 0.14 : 0.10;
        const double causticStrength = (params.isLight ? 0.30 : 0.24) * (0.45 + 0.55 * refr);
        const double keyScale = causticStrength * (1.0 + 0.25 * hover);
        const double oppScale = causticStrength * 0.70;
        const double prismScale = refr * (params.isLight ? 0.020 : 0.024);
        const double grooveScale = (params.isLight ? 0.065 : 0.17) * (0.4 + 0.6 * refr);

        for (int y = 0; y < ph; ++y) {
            const double ly = (static_cast<double>(y) + 0.5) * invDpr;
            const double py = ly - hy;
            const double relScreenY = hy + py * magFactor + tiltShiftY;
            LiquidLensField::Pixel *lutRow = cache.pixels.data() + static_cast<size_t>(y) * static_cast<size_t>(pw);

            for (int x = 0; x < pw; ++x) {
                const double lx = (static_cast<double>(x) + 0.5) * invDpr;
                const double px = lx - hx;

                double dist = 0.0, nx = 0.0, ny = 0.0;
                roundedRectSdf(px, py, hx, hy, radius, dist, nx, ny);

                const double cov = clamp01(0.5 - dist * dpr);
                LiquidLensField::Pixel &lp = lutRow[x];
                if (cov <= 0.001) {
                    lp.cov = 0;
                    lp.hasChroma = 0;
                    continue;
                }
                lp.cov = toByte(cov);

                const double depth = (dist < 0.0) ? -dist : 0.0;
                const double u = clamp01(depth * invBevelW);
                const bool inBevel = (u < 1.0);
                const double rimCurve = inBevel ? std::pow(1.0 - u, 2.05) : 0.0;

                const double relScreenX = hx + px * magFactor + tiltShiftX;
                const double edgeDisp = refr * 16.5 * rimCurve;
                double dispX = -nx * edgeDisp;
                double dispY = -ny * edgeDisp;

                double rippleCaustic = 0.0;
                double rippleChroma = 0.0;
                if (rippleActive) {
                    const double rdx = lx - ripOx;
                    const double rdy = ly - ripOy;
                    const double rdist = std::hypot(rdx, rdy);
                    const double delta = (rdist - ripR) * invRipWidth;
                    if (std::abs(delta) < 2.2) {
                        const double gauss = std::exp(-delta * delta * 1.75);
                        if (gauss > 0.004 && rdist > 0.5) {
                            const double invRdist = 1.0 / rdist;
                            const double waveAmp = -delta * gauss * ripEnv * (9.5 * (0.35 + 0.65 * refr));
                            dispX += rdx * invRdist * waveAmp;
                            dispY += rdy * invRdist * waveAmp;
                            rippleCaustic = gauss * ripEnv * 0.24;
                            rippleChroma = gauss * ripEnv * 0.16;
                        }
                    }
                }

                const double chroma = (0.115 * rimCurve + rippleChroma * 0.85) * refr;
                lp.offGx = static_cast<float>((relScreenX + dispX) * mapper.scaleX);
                lp.offGy = static_cast<float>((relScreenY + dispY) * mapper.scaleY);
                if (chroma > 0.012) {
                    lp.hasChroma = 1;
                    lp.offRx = static_cast<float>((relScreenX + dispX * (1.0 - chroma)) * mapper.scaleX);
                    lp.offRy = static_cast<float>((relScreenY + dispY * (1.0 - chroma)) * mapper.scaleY);
                    lp.offBx = static_cast<float>((relScreenX + dispX * (1.0 + chroma)) * mapper.scaleX);
                    lp.offBy = static_cast<float>((relScreenY + dispY * (1.0 + chroma)) * mapper.scaleY);
                } else {
                    lp.hasChroma = 0;
                }

                lp.satBoost = static_cast<float>(1.0 + 0.14 * refr * (0.35 + 0.65 * rimCurve));

                const double effTint = clamp01(tintAlpha + u * interiorReadability);
                const double invTint = 1.0 - effTint;
                double addR = surfR * effTint + rippleCaustic;
                double addG = surfG * effTint + rippleCaustic;
                double addB = surfB * effTint + rippleCaustic;
                double keep = 1.0;

                if (inBevel) {
                    const double nDotL = nx * lightX + ny * lightY;
                    const double keySpec = (nDotL > 0.0) ? std::pow(nDotL, 1.75) * rimCurve : 0.0;
                    const double oppCaustic = (nDotL < 0.0) ? std::pow(-nDotL, 2.15) * rimCurve : 0.0;
                    const double keyBoost = keySpec * keyScale;
                    const double oppBoost = oppCaustic * oppScale;
                    const double prismStrength = rimCurve * prismScale;
                    const double coolArc = (nDotL > 0.0) ? nDotL * prismStrength : 0.0;
                    const double warmArc = (nDotL < 0.0) ? -nDotL * prismStrength : 0.0;

                    addR += keyBoost * 0.97 + oppBoost * 1.02 + warmArc * 0.85;
                    addG += keyBoost * 0.99 + oppBoost * 0.99 + coolArc * 0.35 + warmArc * 0.35;
                    addB += keyBoost * 1.04 + oppBoost * 0.97 + coolArc * 1.10;

                    const double grooveDelta = (depth - 2.4) * (1.0 / 1.4);
                    if (std::abs(grooveDelta) < 3.2) {
                        keep = 1.0 - std::exp(-grooveDelta * grooveDelta) * grooveScale;
                    }
                }

                lp.colorGain = static_cast<float>(invTint * keep);
                lp.addR = static_cast<float>(addR * keep);
                lp.addG = static_cast<float>(addG * keep);
                lp.addB = static_cast<float>(addB * keep);
            }
        }

        cache.valid = true;
        cache.pw = pw;
        cache.ph = ph;
        cache.dprQ = dprQ;
        cache.scrW = scrW;
        cache.scrH = scrH;
        cache.fillMode = params.fillMode;
        cache.scaleXQ = scaleXQ;
        cache.scaleYQ = scaleYQ;
        cache.refrQ = refrQ;
        cache.opQ = opQ;
        cache.surfaceRgba = surfaceRgba;
        cache.isLight = params.isLight;
        cache.hoverQ = hoverQ;
        cache.tiltXQ = tiltXQ;
        cache.tiltYQ = tiltYQ;
        cache.rippleQ = rippleQ;
        cache.rippleOxQ = rippleOxQ;
        cache.rippleOyQ = rippleOyQ;
        cache.radiusQ = radiusQ;
        cache.scaleX = mapper.scaleX;
        cache.scaleY = mapper.scaleY;
        cache.offX = mapper.offX;
        cache.offY = mapper.offY;
    }

    const QImage &src = cache.softBackdrop.isNull() ? srcRaw : cache.softBackdrop;
    const uint8_t *srcBits = src.constBits();
    const int srcBpl = src.bytesPerLine();
    const int srcW = src.width();
    const int srcH = src.height();

    if (out.size() != QSize(pw, ph) || out.format() != QImage::Format_ARGB32_Premultiplied) {
        out = QImage(pw, ph, QImage::Format_ARGB32_Premultiplied);
    }
    out.setDevicePixelRatio(dpr);

    const float baseImgX = static_cast<float>((params.screenCardRect.x() - mapper.offX) * mapper.scaleX);
    const float baseImgY = static_cast<float>((params.screenCardRect.y() - mapper.offY) * mapper.scaleY);

    for (int y = 0; y < ph; ++y) {
        QRgb *dstRow = reinterpret_cast<QRgb *>(out.scanLine(y));
        const LiquidLensField::Pixel *lutRow = cache.pixels.data() + static_cast<size_t>(y) * static_cast<size_t>(pw);

        for (int x = 0; x < pw; ++x) {
            const LiquidLensField::Pixel &lp = lutRow[x];
            if (lp.cov == 0) {
                dstRow[x] = 0;
                continue;
            }

            const RgbF32 cG = sampleBilinearF32(srcBits, srcBpl, srcW, srcH, baseImgX + lp.offGx, baseImgY + lp.offGy);
            float rVal = cG.r;
            float gVal = cG.g;
            float bVal = cG.b;

            if (lp.hasChroma) {
                const float maxC = std::max({cG.r, cG.g, cG.b});
                const float minC = std::min({cG.r, cG.g, cG.b});
                const float satGate = 0.22f + 0.78f * std::clamp((maxC - minC) * 3.5f, 0.0f, 1.0f);
                const float rawR = sampleBilinearChannelF32(srcBits, srcBpl, srcW, srcH,
                                                            baseImgX + lp.offRx, baseImgY + lp.offRy, 16);
                const float rawB = sampleBilinearChannelF32(srcBits, srcBpl, srcW, srcH,
                                                            baseImgX + lp.offBx, baseImgY + lp.offBy, 0);
                rVal = cG.r + (rawR - cG.r) * satGate;
                bVal = cG.b + (rawB - cG.b) * satGate;
            }

            const float luma = 0.2126f * rVal + 0.7152f * gVal + 0.0722f * bVal;
            rVal = std::clamp(luma + (rVal - luma) * lp.satBoost, 0.0f, 1.0f);
            gVal = std::clamp(luma + (gVal - luma) * lp.satBoost, 0.0f, 1.0f);
            bVal = std::clamp(luma + (bVal - luma) * lp.satBoost, 0.0f, 1.0f);

            rVal = std::clamp(rVal * lp.colorGain + lp.addR, 0.0f, 1.0f);
            gVal = std::clamp(gVal * lp.colorGain + lp.addG, 0.0f, 1.0f);
            bVal = std::clamp(bVal * lp.colorGain + lp.addB, 0.0f, 1.0f);

            if (lp.cov == 255) {
                dstRow[x] = qRgba(toByteF32(rVal), toByteF32(gVal), toByteF32(bVal), 255);
            } else {
                const float covF = static_cast<float>(lp.cov) * (1.0f / 255.0f);
                dstRow[x] = qRgba(toByteF32(rVal * covF), toByteF32(gVal * covF), toByteF32(bVal * covF), lp.cov);
            }
        }
    }

    return true;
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
