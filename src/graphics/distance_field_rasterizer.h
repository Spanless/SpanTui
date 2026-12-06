#pragma once

#include "graphics/glyph_vertex.h"

#include <QGlyphRun>
#include <QHash>
#include <QImage>
#include <QList>
#include <QPainterPath>
#include <QPoint>
#include <QPointF>
#include <QRawFont>

#include <optional>
#include <utility>

namespace span::graphics {

struct DistanceFieldOutline {
    QPainterPath outline;
    qreal unitsPerPixel = 0.0;
    qreal dpr = 1.0;
    QPointF translation;
    bool narrow = false;

    bool isValid() const { return !outline.isEmpty() && unitsPerPixel > 0.0; }
};

// Per-thread only: owns QRawFont instances that must be destroyed on the creating thread.
class DistanceFieldRasterizer final {
public:
    std::optional<DistanceFieldOutline> extractRunsOutline(const QList<QGlyphRun> &runs, QPointF origin, qreal dpr);
    std::optional<DistanceFieldOutline> extractGlyphOutline(const QRawFont &rawFont, quint32 glyphIndex, qreal dpr);
    static GlyphRaster rasterizeOutline(const DistanceFieldOutline &outline);

    std::optional<GlyphRaster> rasterizeRuns(const QList<QGlyphRun> &runs, QPointF origin, qreal dpr);
    GlyphRaster rasterizeGlyph(const QRawFont &rawFont, quint32 glyphIndex, qreal dpr);
    GlyphRaster rasterizeColorOrBitmap(const QRawFont &rawFont, quint32 glyphIndex, qreal dpr) const;

    static GlyphRaster extractInked(const QImage &canvas, QPoint origin, qreal dpr, bool color);
    static bool hasColorPixels(const QImage &pixels);

private:
    QRawFont outlineFont(const QRawFont &font, qreal pixelSize);
    bool narrowOutlines(const QRawFont &font);

    QHash<QRawFont, bool> m_narrowOutlines;
    QHash<std::pair<QRawFont, qreal>, QRawFont> m_outlineFonts;
};

} // namespace span::graphics
