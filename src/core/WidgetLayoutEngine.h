#pragma once

#include <QPoint>
#include <QPointF>
#include <QRect>
#include <QRectF>
#include <QSize>
#include <QSizeF>
#include <QString>
#include <Qt>

namespace bw {

class WidgetLayoutEngine {
public:
    struct GridPlan {
        int cols = 1;
        int rows = 1;
        double slotW = 68.0;
        double slotH = 78.0;
        double gapX = 8.0;
        double gapY = 6.0;
        double ringSize = 46.0;
    };

    static QSize minimumCardSize(int deviceCount,
                                 bool minimal,
                                 const QString &layoutMode,
                                 double uiScale);

    static Qt::Edges hitTestResizeEdges(const QPointF &pos,
                                        const QRectF &cardRect,
                                        double edgeThickness = 8.0,
                                        double cornerSize = 14.0);

    static Qt::CursorShape cursorForEdges(Qt::Edges edges);

    static QRect applyResizeDrag(const QRect &startRect,
                                 Qt::Edges edges,
                                 const QPoint &delta,
                                 const QSize &minSize,
                                 const QSize &maxArea);

    static GridPlan computeReflowGrid(int deviceCount,
                                      bool minimal,
                                      const QString &layoutMode,
                                      const QSizeF &baseContentSize,
                                      bool isCustomSize);

    static QRectF slotRectForPlan(int index,
                                  int deviceCount,
                                  const GridPlan &plan,
                                  const QRectF &baseContent);

    static bool useStackedSingleLayout(const QSizeF &baseContentSize,
                                       bool minimal,
                                       bool isCustomSize);
};

} // namespace bw
