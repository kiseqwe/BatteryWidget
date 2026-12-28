#pragma once

#include <QByteArray>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QQuickImageProvider>
#include <QRegularExpression>
#include <QSvgRenderer>

namespace bw {

class TintedSvgImageProvider : public QQuickImageProvider {
public:
    TintedSvgImageProvider() : QQuickImageProvider(QQuickImageProvider::Image) {}

    QImage requestImage(const QString &id, QSize *size, const QSize &requestedSize) override {
        // id format: "<iconName>/<hexColor>" e.g. "mouse/1d232b" or "webcam/ffffff"
        const QStringList parts = id.split(QLatin1Char('/'), Qt::SkipEmptyParts);
        const QString iconName = parts.isEmpty() ? QStringLiteral("generic") : parts[0];
        QString hex = (parts.size() >= 2) ? parts[1].trimmed() : QStringLiteral("ffffff");
        if (!hex.startsWith(QLatin1Char('#'))) {
            hex.prepend(QLatin1Char('#'));
        }
        const QColor tintColor(hex);
        const QString safeHex = tintColor.isValid() ? tintColor.name(QColor::HexRgb) : QStringLiteral("#ffffff");

        QFile f(QStringLiteral(":/icons/%1.svg").arg(iconName));
        if (!f.open(QIODevice::ReadOnly)) {
            f.setFileName(QStringLiteral(":/icons/generic.svg"));
            if (!f.open(QIODevice::ReadOnly)) {
                return {};
            }
        }
        QString svgText = QString::fromUtf8(f.readAll());
        svgText.replace(QRegularExpression(QStringLiteral("#ffffff"), QRegularExpression::CaseInsensitiveOption),
                        safeHex);

        // Preserve crisp scroll-wheel cutout contrast on dark mouse silhouette in light mode
        if (tintColor.isValid() && tintColor.lightnessF() < 0.45f) {
            svgText.replace(QRegularExpression(QStringLiteral("#5b6677"), QRegularExpression::CaseInsensitiveOption),
                            QStringLiteral("#e2e7ee"));
        }

        const QSize targetSize = (requestedSize.isValid() && requestedSize.width() > 0 && requestedSize.height() > 0)
                                     ? requestedSize
                                     : QSize(48, 48);
        if (size) {
            *size = targetSize;
        }

        QImage img(targetSize, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);

        QSvgRenderer renderer(svgText.toUtf8());
        if (renderer.isValid()) {
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setRenderHint(QPainter::SmoothPixmapTransform, true);
            renderer.render(&p, QRectF(0, 0, targetSize.width(), targetSize.height()));
            p.end();
        }
        return img;
    }
};

} // namespace bw
