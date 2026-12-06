#pragma once

#include <QColor>
#include <QImage>
#include <QRectF>
#include <QVector>

namespace span::graphics {

struct GlyphInk {
    uchar r = 0;
    uchar g = 0;
    uchar b = 0;
    uchar a = 0;
};

inline GlyphInk premultiplyColor(const QColor &color, int coverage = 255)
{
    const int alpha = (color.alpha() * coverage + 127) / 255;
    const QRgb rgba = qPremultiply(qRgba(color.red(), color.green(), color.blue(), alpha));
    return {uchar(qRed(rgba)), uchar(qGreen(rgba)), uchar(qBlue(rgba)), uchar(qAlpha(rgba))};
}

struct GlyphMetrics {
    QRectF quad;
    QRectF texels;
    bool field = false;
    bool color = false;
};

struct GlyphRaster {
    GlyphMetrics glyph;
    QImage image;
};

struct GlyphVertex {
    float x = 0;
    float y = 0;
    float u = 0;
    float v = 0;
    uchar r = 0;
    uchar g = 0;
    uchar b = 0;
    uchar a = 0;
    uchar field = 0;
    uchar color = 0;
    uchar blink = 0;
    uchar padding = 0;
};
static_assert(sizeof(GlyphVertex) == 24, "GlyphVertex is uploaded as is");

struct GlyphBatch {
    QVector<GlyphVertex> vertices;
    QVector<quint32> indices;

    bool isEmpty() const { return vertices.isEmpty() || indices.isEmpty(); }
    void clear()
    {
        vertices.clear();
        indices.clear();
    }
};

} // namespace span::graphics
