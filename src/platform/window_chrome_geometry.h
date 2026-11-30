#pragma once

#include <QPoint>
#include <QRect>
#include <QSize>
#include <QVector>

namespace window_chrome_geometry {

enum class HitRegion {
    Nowhere,
    Client,
    Caption,
    MaxButton,
    Left,
    Right,
    Top,
    Bottom,
    TopLeft,
    TopRight,
    BottomLeft,
    BottomRight,
};

HitRegion hitTest(const QPoint &pos, const QSize &clientSize, int resizeBand, int titleBarHeight,
                  const QRect &maxButtonRect, const QVector<QRect> &interactiveRects, bool maximized);

QRect clampToVirtualDesktop(const QRect &desired, const QRect &available, const QSize &minimumSize);

} // namespace window_chrome_geometry
