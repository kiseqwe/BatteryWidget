#include "core/WidgetLayoutEngine.h"

#include <algorithm>
#include <cmath>

namespace bw {

QSize WidgetLayoutEngine::minimumCardSize(int deviceCount,
                                          bool minimal,
                                          const QString &layoutMode,
                                          double uiScale) {
    const double s = std::clamp(uiScale, 0.80, 1.40);
    int baseW = 180;
    int baseH = 70;

    if (deviceCount <= 0) {
        baseW = 180;
        baseH = 70;
    } else if (deviceCount == 1) {
        if (minimal) {
            baseW = 76;
            baseH = 76;
        } else {
            // Guarantees crisp non-clipped horizontal card at min size (matches spec §2.4)
            baseW = 196;
            baseH = 84;
        }
    } else {
        if (layoutMode == QLatin1String("vertical") && !minimal) {
            baseW = 204;
            baseH = deviceCount * 46 + 14;
        } else if (minimal) {
            baseW = 86;
            baseH = 82;
        } else {
            baseW = 148;
            baseH = 84;
        }
    }

    return QSize(std::max(64, static_cast<int>(std::lround(baseW * s))),
                 std::max(64, static_cast<int>(std::lround(baseH * s))));
}

Qt::Edges WidgetLayoutEngine::hitTestResizeEdges(const QPointF &pos,
                                                 const QRectF &cardRect,
                                                 double edgeThickness,
                                                 double cornerSize) {
    if (!cardRect.isValid() || cardRect.width() < 24.0 || cardRect.height() < 24.0) {
        return {};
    }
    // Slight 2px outer tolerance in case cursor sits right on the window boundary
    const QRectF outer = cardRect.adjusted(-2.0, -2.0, 2.0, 2.0);
    if (!outer.contains(pos)) {
        return {};
    }

    const double distL = pos.x() - cardRect.left();
    const double distR = cardRect.right() - pos.x();
    const double distT = pos.y() - cardRect.top();
    const double distB = cardRect.bottom() - pos.y();

    const double effCorner = std::min({cornerSize, cardRect.width() * 0.28, cardRect.height() * 0.28});
    const double effEdge = std::min({edgeThickness, cardRect.width() * 0.20, cardRect.height() * 0.20});

    // Corners take precedence so diagonals are easy to grab
    if (distL <= effCorner && distT <= effCorner) return Qt::TopEdge | Qt::LeftEdge;
    if (distR <= effCorner && distT <= effCorner) return Qt::TopEdge | Qt::RightEdge;
    if (distL <= effCorner && distB <= effCorner) return Qt::BottomEdge | Qt::LeftEdge;
    if (distR <= effCorner && distB <= effCorner) return Qt::BottomEdge | Qt::RightEdge;

    Qt::Edges edges;
    if (distL <= effEdge) edges |= Qt::LeftEdge;
    else if (distR <= effEdge) edges |= Qt::RightEdge;

    if (distT <= effEdge) edges |= Qt::TopEdge;
    else if (distB <= effEdge) edges |= Qt::BottomEdge;

    return edges;
}

Qt::CursorShape WidgetLayoutEngine::cursorForEdges(Qt::Edges edges) {
    const bool l = edges.testFlag(Qt::LeftEdge);
    const bool r = edges.testFlag(Qt::RightEdge);
    const bool t = edges.testFlag(Qt::TopEdge);
    const bool b = edges.testFlag(Qt::BottomEdge);

    if ((l && t) || (r && b)) return Qt::SizeFDiagCursor;
    if ((r && t) || (l && b)) return Qt::SizeBDiagCursor;
    if (l || r) return Qt::SizeHorCursor;
    if (t || b) return Qt::SizeVerCursor;
    return Qt::ArrowCursor;
}

QRect WidgetLayoutEngine::applyResizeDrag(const QRect &startRect,
                                          Qt::Edges edges,
                                          const QPoint &delta,
                                          const QSize &minSize,
                                          const QSize &maxArea) {
    const int areaW = std::max(minSize.width(), maxArea.width());
    const int areaH = std::max(minSize.height(), maxArea.height());
    const int minW = std::clamp(minSize.width(), 40, areaW);
    const int minH = std::clamp(minSize.height(), 40, areaH);

    // Work in half-open coordinates [x0, x1) x [y0, y1) and guarantee lo <= hi before every clamp
    int x0 = std::clamp(startRect.x(), 0, std::max(0, areaW - minW));
    int y0 = std::clamp(startRect.y(), 0, std::max(0, areaH - minH));
    int x1 = std::clamp(startRect.x() + startRect.width(), x0 + minW, areaW);
    int y1 = std::clamp(startRect.y() + startRect.height(), y0 + minH, areaH);

    if (edges.testFlag(Qt::LeftEdge)) {
        const int maxX0 = std::max(0, x1 - minW);
        x0 = std::clamp(startRect.x() + delta.x(), 0, maxX0);
    } else if (edges.testFlag(Qt::RightEdge)) {
        const int minX1 = std::min(areaW, x0 + minW);
        x1 = std::clamp(startRect.x() + startRect.width() + delta.x(), minX1, areaW);
    }

    if (edges.testFlag(Qt::TopEdge)) {
        const int maxY0 = std::max(0, y1 - minH);
        y0 = std::clamp(startRect.y() + delta.y(), 0, maxY0);
    } else if (edges.testFlag(Qt::BottomEdge)) {
        const int minY1 = std::min(areaH, y0 + minH);
        y1 = std::clamp(startRect.y() + startRect.height() + delta.y(), minY1, areaH);
    }

    return QRect(x0, y0, std::max(minW, x1 - x0), std::max(minH, y1 - y0));
}

WidgetLayoutEngine::GridPlan WidgetLayoutEngine::computeReflowGrid(int deviceCount,
                                                                   bool minimal,
                                                                   const QString &layoutMode,
                                                                   const QSizeF &baseContentSize,
                                                                   bool isCustomSize) {
    GridPlan plan;
    const int count = std::max(1, deviceCount);
    const double availW = std::max(40.0, baseContentSize.width() - 10.0);
    const double availH = std::max(40.0, baseContentSize.height() - 10.0);

    if (!isCustomSize) {
        if (layoutMode == QLatin1String("vertical")) {
            plan.cols = 1;
            plan.rows = count;
            plan.slotW = 72.0;
            plan.slotH = 74.0;
            plan.gapX = 0.0;
            plan.gapY = 6.0;
            plan.ringSize = minimal ? 48.0 : 46.0;
            return plan;
        }
        if (layoutMode == QLatin1String("grid")) {
            plan.cols = std::min(2, count);
            plan.rows = (count + plan.cols - 1) / plan.cols;
            plan.slotW = minimal ? 70.0 : 74.0;
            plan.slotH = minimal ? 76.0 : 88.0;
            plan.gapX = 8.0;
            plan.gapY = 6.0;
            plan.ringSize = minimal ? 48.0 : 46.0;
            return plan;
        }
        plan.cols = count;
        plan.rows = 1;
        plan.slotW = 68.0;
        plan.slotH = minimal ? 78.0 : 88.0;
        plan.gapX = minimal ? 6.0 : 8.0;
        plan.gapY = 0.0;
        plan.ringSize = minimal ? 48.0 : 46.0;
        return plan;
    }

    // Custom resized box: pick optimal (cols, rows) that maximizes readable slot area
    const double gapX = minimal ? 6.0 : 8.0;
    const double gapY = 6.0;
    const double minSlotW = minimal ? 56.0 : 62.0;
    const double minSlotH = minimal ? 64.0 : 74.0;

    int bestCols = 1;
    double bestScore = -1.0;

    for (int cols = 1; cols <= count; ++cols) {
        const int rows = (count + cols - 1) / cols;
        const double cellW = (availW - std::max(0, cols - 1) * gapX) / cols;
        const double cellH = (availH - std::max(0, rows - 1) * gapY) / rows;
        if (cellW < 24.0 || cellH < 24.0) {
            continue;
        }
        // Effective ring diameter that fits in this cell
        const double textReserve = minimal ? 20.0 : 34.0;
        const double ringFit = std::min(cellW - 8.0, cellH - textReserve);
        // Penalize cells smaller than minimum comfortable bounds
        double penalty = 1.0;
        if (cellW < minSlotW) penalty *= 0.45;
        if (cellH < minSlotH) penalty *= 0.45;
        // Prefer balanced cells without excessive dead whitespace
        const double aspectBalance = std::min(cellW / std::max(1.0, cellH), cellH / std::max(1.0, cellW));
        const double score = std::max(1.0, ringFit) * penalty * (0.75 + 0.25 * aspectBalance);
        if (score > bestScore) {
            bestScore = score;
            bestCols = cols;
        }
    }

    const int rows = (count + bestCols - 1) / bestCols;
    const double rawSlotW = (availW - std::max(0, bestCols - 1) * gapX) / bestCols;
    const double rawSlotH = (availH - std::max(0, rows - 1) * gapY) / rows;

    plan.cols = bestCols;
    plan.rows = rows;
    plan.gapX = (bestCols > 1) ? gapX : 0.0;
    plan.gapY = (rows > 1) ? gapY : 0.0;
    // Never expand slot size above available cell bounds so slots never overflow/overlap
    plan.slotW = std::max(16.0, std::min(rawSlotW, 140.0));
    plan.slotH = std::max(24.0, std::min(rawSlotH, 136.0));

    const double textReserve = minimal ? 18.0 : 30.0;
    const double fitRing = std::min(plan.slotW - 8.0, plan.slotH - textReserve);
    plan.ringSize = std::clamp(fitRing, 24.0, 62.0);
    return plan;
}

QRectF WidgetLayoutEngine::slotRectForPlan(int index,
                                           int deviceCount,
                                           const GridPlan &plan,
                                           const QRectF &baseContent) {
    const int cols = std::max(1, plan.cols);
    const int rows = std::max(1, plan.rows);
    const int row = index / cols;
    const int col = index % cols;
    const int remaining = deviceCount - row * cols;
    const int colsInRow = std::clamp(remaining, 1, cols);

    const double totalH = rows * plan.slotH + std::max(0, rows - 1) * plan.gapY;
    const double rowW = colsInRow * plan.slotW + std::max(0, colsInRow - 1) * plan.gapX;
    const double startX = baseContent.x() + (baseContent.width() - rowW) * 0.5;
    const double startY = baseContent.y() + (baseContent.height() - totalH) * 0.5;

    return QRectF(startX + col * (plan.slotW + plan.gapX),
                  startY + row * (plan.slotH + plan.gapY),
                  plan.slotW,
                  plan.slotH);
}

bool WidgetLayoutEngine::useStackedSingleLayout(const QSizeF &baseContentSize,
                                                bool minimal,
                                                bool isCustomSize) {
    if (minimal || !isCustomSize) {
        return false;
    }
    if (baseContentSize.width() < 1.0 || baseContentSize.height() < 1.0) {
        return false;
    }
    return (baseContentSize.width() < baseContentSize.height() * 1.35) && (baseContentSize.height() >= 112.0);
}

} // namespace bw
