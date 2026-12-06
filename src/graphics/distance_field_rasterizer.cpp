#include "graphics/distance_field_rasterizer.h"

#include <QPainter>
#include <QPainterPath>
#include <QtGui/private/qdistancefield_p.h>
#include <QtGui/private/qfontengine_p.h>
#include <QtGui/private/qrawfont_p.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace span::graphics {

namespace {

constexpr int kColorTolerance = 8;
constexpr int kWhiteChannel = 255;
constexpr qreal kMaxBitmapGlyphExtent = 2048.0;
constexpr qreal kSubpixelSampleSpan = 0.667;

GlyphRaster buildDistanceField(const QPainterPath &outline, qreal unitsPerPixel, bool narrow, qreal dpr)
{
    const int scale = QT_DISTANCEFIELD_SCALE(narrow);
    const QDistanceField distanceField(outline, 0, narrow);
    const int fieldWidth = distanceField.width();
    const int fieldHeight = distanceField.height();
    const uchar *srcBits = distanceField.constBits();
    if (fieldWidth <= 0 || fieldHeight <= 0 || !srcBits) return {};

    const qreal texel = scale / unitsPerPixel;
    const qreal margin = QT_DISTANCEFIELD_RADIUS(narrow) / qreal(scale) * texel;
    const QRectF bounds = outline.boundingRect();

    // Pad around field for subpixel shader's 2/3-px neighbor sampling.
    const qreal safeDpr = std::max<qreal>(1.0, dpr);
    const int padding = int(std::ceil(kSubpixelSampleSpan / (texel * safeDpr))) + 1;
    GlyphRaster raster;
    raster.image = QImage(fieldWidth + 2 * padding, fieldHeight + 2 * padding, QImage::Format_Alpha8);
    if (raster.image.isNull()) return {};
    raster.image.fill(0);
    uchar *dstBits = raster.image.bits();
    const qsizetype dstStride = raster.image.bytesPerLine();
    for (int y = 0; y < fieldHeight; ++y) {
        std::memcpy(dstBits + qsizetype(padding + y) * dstStride + padding, srcBits + qsizetype(y) * fieldWidth,
                    size_t(fieldWidth));
    }
    raster.glyph.quad = QRectF(bounds.left() / unitsPerPixel - margin, bounds.top() / unitsPerPixel - margin,
                               fieldWidth * texel, fieldHeight * texel);
    raster.glyph.texels = QRectF(QPointF(padding, padding), QSizeF(fieldWidth, fieldHeight));
    raster.glyph.field = true;
    return raster;
}

GlyphRaster extractInkedFromArgb32(const QImage &canvas, QPoint origin, qreal dpr)
{
    const int width = canvas.width();
    const int height = canvas.height();
    const uchar *bits = canvas.constBits();
    const qsizetype stride = canvas.bytesPerLine();
    int left = width;
    int top = height;
    int right = -1;
    int bottom = -1;
    bool color = false;
    for (int y = 0; y < height; ++y) {
        const auto *line = reinterpret_cast<const QRgb *>(bits + qsizetype(y) * stride);
        for (int x = 0; x < width; ++x) {
            const QRgb px = line[x];
            if (px == 0) continue;
            left = std::min(left, x);
            right = std::max(right, x);
            top = std::min(top, y);
            bottom = std::max(bottom, y);
            if (!color) {
                const int alpha = qAlpha(px);
                if (std::abs(qRed(px) - alpha) > kColorTolerance || std::abs(qGreen(px) - alpha) > kColorTolerance
                    || std::abs(qBlue(px) - alpha) > kColorTolerance) {
                    color = true;
                }
            }
        }
    }
    GlyphRaster raster;
    if (right < 0) return raster;

    const QRect inked(QPoint(left, top), QPoint(right, bottom));
    const int outW = inked.width();
    const int outH = inked.height();
    if (color) {
        raster.image = QImage(outW, outH, QImage::Format_RGBA8888_Premultiplied);
        uchar *dstBits = raster.image.bits();
        const qsizetype dstStride = raster.image.bytesPerLine();
        for (int y = 0; y < outH; ++y) {
            const auto *srcLine = reinterpret_cast<const QRgb *>(bits + qsizetype(top + y) * stride) + left;
            uchar *dstLine = dstBits + qsizetype(y) * dstStride;
            for (int x = 0; x < outW; ++x) {
                const QRgb px = srcLine[x];
                dstLine[x * 4] = uchar(qRed(px));
                dstLine[x * 4 + 1] = uchar(qGreen(px));
                dstLine[x * 4 + 2] = uchar(qBlue(px));
                dstLine[x * 4 + 3] = uchar(qAlpha(px));
            }
        }
    } else {
        raster.image = QImage(outW, outH, QImage::Format_Alpha8);
        uchar *dstBits = raster.image.bits();
        const qsizetype dstStride = raster.image.bytesPerLine();
        for (int y = 0; y < outH; ++y) {
            const auto *srcLine = reinterpret_cast<const QRgb *>(bits + qsizetype(top + y) * stride) + left;
            uchar *dstLine = dstBits + qsizetype(y) * dstStride;
            for (int x = 0; x < outW; ++x) dstLine[x] = uchar(qAlpha(srcLine[x]));
        }
    }
    const qreal safeDpr = std::max<qreal>(1.0, dpr);
    raster.glyph.quad =
        QRectF((left + origin.x()) / safeDpr, (top + origin.y()) / safeDpr, outW / safeDpr, outH / safeDpr);
    raster.glyph.texels = QRectF(QPointF(), inked.size());
    raster.glyph.color = color;
    return raster;
}

} // namespace

bool DistanceFieldRasterizer::hasColorPixels(const QImage &pixels)
{
    if (pixels.isNull() || pixels.format() == QImage::Format_Alpha8) return false;
    const int width = pixels.width();
    const int height = pixels.height();
    const uchar *bits = pixels.constBits();
    const qsizetype stride = pixels.bytesPerLine();
    if (pixels.format() == QImage::Format_ARGB32_Premultiplied) {
        for (int y = 0; y < height; ++y) {
            const auto *line = reinterpret_cast<const QRgb *>(bits + qsizetype(y) * stride);
            for (int x = 0; x < width; ++x) {
                const QRgb px = line[x];
                if (px == 0) continue;
                const int alpha = qAlpha(px);
                if (std::abs(qRed(px) - alpha) > kColorTolerance || std::abs(qGreen(px) - alpha) > kColorTolerance
                    || std::abs(qBlue(px) - alpha) > kColorTolerance) {
                    return true;
                }
            }
        }
        return false;
    }
    if (pixels.format() == QImage::Format_ARGB32) {
        for (int y = 0; y < height; ++y) {
            const auto *line = reinterpret_cast<const QRgb *>(bits + qsizetype(y) * stride);
            for (int x = 0; x < width; ++x) {
                const QRgb px = line[x];
                if (qAlpha(px) == 0) continue;
                if (std::abs(qRed(px) - kWhiteChannel) > kColorTolerance
                    || std::abs(qGreen(px) - kWhiteChannel) > kColorTolerance
                    || std::abs(qBlue(px) - kWhiteChannel) > kColorTolerance) {
                    return true;
                }
            }
        }
        return false;
    }
    const QImage normalized = pixels.format() == QImage::Format_RGBA8888_Premultiplied
        ? pixels
        : pixels.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    const uchar *normBits = normalized.constBits();
    const qsizetype normStride = normalized.bytesPerLine();
    for (int y = 0; y < height; ++y) {
        const uchar *line = normBits + qsizetype(y) * normStride;
        for (int x = 0; x < width; ++x) {
            const uchar *pixel = line + x * 4;
            if (std::abs(int(pixel[0]) - int(pixel[3])) > kColorTolerance
                || std::abs(int(pixel[1]) - int(pixel[3])) > kColorTolerance
                || std::abs(int(pixel[2]) - int(pixel[3])) > kColorTolerance) {
                return true;
            }
        }
    }
    return false;
}

std::optional<DistanceFieldOutline> DistanceFieldRasterizer::extractRunsOutline(const QList<QGlyphRun> &runs,
                                                                                QPointF origin, qreal dpr)
{
    if (runs.isEmpty()) return DistanceFieldOutline{};
    bool narrow = true;
    for (const QGlyphRun &run : runs) {
        const QFontEngine *engine = QRawFontPrivate::get(run.rawFont())->fontEngine;
        if (!engine || engine->isColorFont()) return std::nullopt;
        narrow = narrow && narrowOutlines(run.rawFont());
    }

    const qreal firstPixelSize = runs.constFirst().rawFont().pixelSize();
    if (firstPixelSize <= 0.0) return DistanceFieldOutline{};
    const int scale = QT_DISTANCEFIELD_SCALE(narrow);
    const qreal unitsPerPixel = qreal(QT_DISTANCEFIELD_BASEFONTSIZE(narrow)) * scale / firstPixelSize;
    QPainterPath outline;
    for (const QGlyphRun &run : runs) {
        const QRawFont rawFont = run.rawFont();
        const QRawFont font = outlineFont(rawFont, rawFont.pixelSize() * unitsPerPixel);
        const QList<quint32> indexes = run.glyphIndexes();
        const QList<QPointF> positions = run.positions();
        const qsizetype count = std::min(indexes.size(), positions.size());
        for (qsizetype glyph = 0; glyph < count; ++glyph) {
            const quint32 glyphIndex = indexes.at(glyph);
            const QPainterPath path = font.pathForGlyph(glyphIndex);
            if (path.isEmpty() && !rawFont.boundingRect(glyphIndex).isEmpty()) return std::nullopt;
            if (!path.isEmpty()) outline.addPath(path.translated((origin + positions.at(glyph)) * unitsPerPixel));
        }
    }
    if (outline.isEmpty()) return DistanceFieldOutline{};
    outline.setFillRule(Qt::WindingFill);
    return DistanceFieldOutline{std::move(outline), unitsPerPixel, std::max<qreal>(1.0, dpr), {}, narrow};
}

std::optional<DistanceFieldOutline> DistanceFieldRasterizer::extractGlyphOutline(const QRawFont &rawFont,
                                                                                 quint32 glyphIndex, qreal dpr)
{
    if (!rawFont.isValid() || rawFont.pixelSize() <= 0.0) return DistanceFieldOutline{};
    const QFontEngine *engine = QRawFontPrivate::get(rawFont)->fontEngine;
    if (!engine) return DistanceFieldOutline{};
    if (engine->isColorFont()) return std::nullopt;

    const bool narrow = narrowOutlines(rawFont);
    const int scale = QT_DISTANCEFIELD_SCALE(narrow);
    const qreal unitsPerPixel = qreal(QT_DISTANCEFIELD_BASEFONTSIZE(narrow)) * scale / rawFont.pixelSize();
    QPainterPath outline = outlineFont(rawFont, rawFont.pixelSize() * unitsPerPixel).pathForGlyph(glyphIndex);
    if (!outline.isEmpty()) {
        outline.setFillRule(Qt::WindingFill);
        return DistanceFieldOutline{std::move(outline), unitsPerPixel, std::max<qreal>(1.0, dpr), {}, narrow};
    }
    if (rawFont.boundingRect(glyphIndex).isEmpty()) return DistanceFieldOutline{};
    return std::nullopt;
}

GlyphRaster DistanceFieldRasterizer::rasterizeOutline(const DistanceFieldOutline &outline)
{
    if (!outline.isValid()) return {};
    GlyphRaster raster = buildDistanceField(outline.outline, outline.unitsPerPixel, outline.narrow, outline.dpr);
    if (!raster.image.isNull() && !outline.translation.isNull()) {
        raster.glyph.quad.translate(outline.translation);
    }
    return raster;
}

std::optional<GlyphRaster> DistanceFieldRasterizer::rasterizeRuns(const QList<QGlyphRun> &runs, QPointF origin,
                                                                  qreal dpr)
{
    const std::optional<DistanceFieldOutline> outline = extractRunsOutline(runs, origin, dpr);
    if (!outline) return std::nullopt;
    return outline->isValid() ? rasterizeOutline(*outline) : GlyphRaster{};
}

GlyphRaster DistanceFieldRasterizer::rasterizeGlyph(const QRawFont &rawFont, quint32 glyphIndex, qreal dpr)
{
    const qreal safeDpr = std::max<qreal>(1.0, dpr);
    if (const std::optional<DistanceFieldOutline> outline = extractGlyphOutline(rawFont, glyphIndex, safeDpr)) {
        return outline->isValid() ? rasterizeOutline(*outline) : GlyphRaster{};
    }
    return rasterizeColorOrBitmap(rawFont, glyphIndex, safeDpr);
}

GlyphRaster DistanceFieldRasterizer::rasterizeColorOrBitmap(const QRawFont &rawFont, quint32 glyphIndex,
                                                            qreal dpr) const
{
    QRectF bounds = rawFont.boundingRect(glyphIndex);
    if (bounds.isEmpty()) {
        const QFontEngine *engine = QRawFontPrivate::get(rawFont)->fontEngine;
        if (!engine || !engine->isColorFont()) return {};
        const qreal px = std::max<qreal>(8.0, rawFont.pixelSize());
        const qreal ascent = std::max<qreal>(px * 0.8, rawFont.ascent());
        const qreal descent = std::max<qreal>(px * 0.25, rawFont.descent());
        bounds = QRectF(-px * 0.25, -ascent - px * 0.25, px * 2.0, (ascent + descent) * 1.5);
    }
    if (bounds.width() > kMaxBitmapGlyphExtent || bounds.height() > kMaxBitmapGlyphExtent) {
        return {};
    }
    const int pad = std::max(4, int(std::ceil(2.0 * dpr)));
    const int originX = int(std::floor(bounds.left() * dpr)) - pad;
    const int originY = int(std::floor(bounds.top() * dpr)) - pad;
    const int width = int(std::ceil(bounds.right() * dpr)) + pad - originX;
    const int height = int(std::ceil(bounds.bottom() * dpr)) + pad - originY;
    if (width <= 0 || height <= 0) return {};

    QImage image(width, height, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    image.setDevicePixelRatio(dpr);
    {
        QGlyphRun run;
        run.setRawFont(rawFont);
        run.setGlyphIndexes({glyphIndex});
        run.setPositions({QPointF(0.0, 0.0)});
        QPainter painter(&image);
        painter.setPen(Qt::white);
        painter.drawGlyphRun(QPointF(-originX / dpr, -originY / dpr), run);
    }
    return extractInkedFromArgb32(image, QPoint(originX, originY), dpr);
}

QRawFont DistanceFieldRasterizer::outlineFont(const QRawFont &font, qreal pixelSize)
{
    // Cache resized QRawFont: DirectWrite font engine creation is slow.
    const std::pair<QRawFont, qreal> key{font, pixelSize};
    const auto found = m_outlineFonts.constFind(key);
    if (found != m_outlineFonts.cend()) return *found;
    QRawFont resized = font;
    resized.setPixelSize(pixelSize);
    return *m_outlineFonts.insert(key, resized);
}

bool DistanceFieldRasterizer::narrowOutlines(const QRawFont &font)
{
    const auto found = m_narrowOutlines.constFind(font);
    if (found != m_narrowOutlines.cend()) return *found;
    const QFontEngine *engine = QRawFontPrivate::get(font)->fontEngine;
    const bool narrow = qt_fontHasNarrowOutlines(font) && engine->glyphCount() < QT_DISTANCEFIELD_HIGHGLYPHCOUNT();
    return *m_narrowOutlines.insert(font, narrow);
}

GlyphRaster DistanceFieldRasterizer::extractInked(const QImage &canvas, QPoint origin, qreal dpr, bool color)
{
    if (!color && canvas.format() == QImage::Format_RGBA8888_Premultiplied) {
        const int width = canvas.width();
        const int height = canvas.height();
        const uchar *bits = canvas.constBits();
        const qsizetype stride = canvas.bytesPerLine();
        int left = width;
        int top = height;
        int right = -1;
        int bottom = -1;
        for (int y = 0; y < height; ++y) {
            const uchar *line = bits + qsizetype(y) * stride;
            for (int x = 0; x < width; ++x) {
                if (line[x * 4 + 3] == 0) continue;
                left = std::min(left, x);
                right = std::max(right, x);
                top = std::min(top, y);
                bottom = std::max(bottom, y);
            }
        }
        GlyphRaster raster;
        if (right < 0) return raster;
        const QRect inked(QPoint(left, top), QPoint(right, bottom));
        const int outW = inked.width();
        const int outH = inked.height();
        raster.image = QImage(outW, outH, QImage::Format_Alpha8);
        uchar *dstBits = raster.image.bits();
        const qsizetype dstStride = raster.image.bytesPerLine();
        for (int y = 0; y < outH; ++y) {
            const uchar *srcLine = bits + qsizetype(top + y) * stride + qsizetype(left) * 4;
            uchar *dstLine = dstBits + qsizetype(y) * dstStride;
            for (int x = 0; x < outW; ++x) dstLine[x] = srcLine[x * 4 + 3];
        }
        const qreal safeDpr = std::max<qreal>(1.0, dpr);
        raster.glyph.quad =
            QRectF((left + origin.x()) / safeDpr, (top + origin.y()) / safeDpr, outW / safeDpr, outH / safeDpr);
        raster.glyph.texels = QRectF(QPointF(), inked.size());
        raster.glyph.color = false;
        return raster;
    }

    const QImage pixels = color
        ? (canvas.format() == QImage::Format_RGBA8888_Premultiplied
               ? canvas
               : canvas.convertToFormat(QImage::Format_RGBA8888_Premultiplied))
        : (canvas.format() == QImage::Format_Alpha8 ? canvas : canvas.convertToFormat(QImage::Format_Alpha8));
    const int width = pixels.width();
    const int height = pixels.height();
    const uchar *bits = pixels.constBits();
    const qsizetype stride = pixels.bytesPerLine();
    const int depth = pixels.depth() / 8;
    int left = width;
    int top = height;
    int right = -1;
    int bottom = -1;
    for (int y = 0; y < height; ++y) {
        const uchar *line = bits + qsizetype(y) * stride;
        for (int x = 0; x < width; ++x) {
            const uchar *pixel = line + x * depth;
            if (depth == 1) {
                if (pixel[0] == 0) continue;
            } else if (depth == 4) {
                if ((pixel[0] | pixel[1] | pixel[2] | pixel[3]) == 0) continue;
            } else if (std::all_of(pixel, pixel + depth, [](uchar byte) { return byte == 0; })) {
                continue;
            }
            left = std::min(left, x);
            right = std::max(right, x);
            top = std::min(top, y);
            bottom = std::max(bottom, y);
        }
    }
    GlyphRaster raster;
    if (right < 0) return raster;
    const qreal safeDpr = std::max<qreal>(1.0, dpr);
    const QRect inked(QPoint(left, top), QPoint(right, bottom));
    raster.image = pixels.copy(inked);
    raster.glyph.quad = QRectF((left + origin.x()) / safeDpr, (top + origin.y()) / safeDpr, inked.width() / safeDpr,
                               inked.height() / safeDpr);
    raster.glyph.texels = QRectF(QPointF(), inked.size());
    raster.glyph.color = color;
    return raster;
}

} // namespace span::graphics
