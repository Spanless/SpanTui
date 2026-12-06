#include "terminal/render/terminal_glyph_rasterizer.h"

#include "graphics/triangle_raster.h"
#include "terminal/render/terminal_drawn_glyphs.h"

#include <QChar>
#include <QPainter>
#include <QTextLayout>
#include <QTextOption>

#include <algorithm>
#include <cmath>
#include <limits>

namespace span::terminal {

namespace {

constexpr char32_t kPrintableAsciiFirst = 0x20u;
constexpr char32_t kAsciiDelete = 0x7fu;
constexpr char32_t kAsciiLimit = 0x80u;
constexpr char32_t kBmpMax = 0xffffu;

bool canBypassLayout(char32_t cp) noexcept
{
    if (cp < kPrintableAsciiFirst || cp == kAsciiDelete) return false;
    if (cp < kAsciiLimit) return true;
    const QChar::Category category = QChar::category(cp);
    return category != QChar::Mark_NonSpacing && category != QChar::Mark_Enclosing && category != QChar::Other_Control
        && category != QChar::Other_Format && category != QChar::Other_Surrogate && category != QChar::Other_PrivateUse
        && category != QChar::Other_NotAssigned;
}

QString codepointToString(char32_t cp)
{
    return cp <= kBmpMax ? QString(QChar(char16_t(cp))) : QString::fromUcs4(&cp, 1);
}

} // namespace

TerminalGlyphRasterizer::TerminalGlyphRasterizer(const TerminalFontSet &fonts)
    : m_devicePixelRatio(fonts.devicePixelRatio()),
      m_cellHeight(fonts.cellHeight()),
      m_baseline(fonts.baseline())
{
    // Isolate per-thread style QFonts and QRawFonts once instead of per glyph miss.
    for (int variant = 0; variant < TerminalFontSet::kStyleVariantCount; ++variant) {
        QFont isolated = TerminalFontSet::isolatedCopy(fonts.styleFont(variant));
        isolated.setUnderline(false);
        isolated.setStrikeOut(false);
        isolated.setStyleStrategy(QFont::StyleStrategy(isolated.styleStrategy() | QFont::NoSubpixelAntialias));
        m_styleFonts[size_t(variant)] = isolated;
        m_primaryRawFonts[size_t(variant)] = QRawFont::fromFont(isolated);
    }
}

int TerminalGlyphRasterizer::deviceWidth(qreal logicalWidth) const
{
    return int(std::lround(logicalWidth * m_devicePixelRatio));
}

int TerminalGlyphRasterizer::deviceWidth(const TerminalGlyphCell &cell) const
{
    return deviceWidth(cell.cell.width());
}

TerminalGlyphRasterizer::PreparedGlyph TerminalGlyphRasterizer::prepareCodepoint(char32_t cp, int styleVariant,
                                                                                 int widthPx, int columns)
{
    const int variant = std::clamp(styleVariant, 0, TerminalFontSet::kStyleVariantCount - 1);
    if (canBypassLayout(cp)) {
        const QRawFont &raw = m_primaryRawFonts[size_t(variant)];
        if (raw.isValid()) {
            QChar chars[2];
            int charCount = 1;
            if (cp <= kBmpMax) {
                chars[0] = QChar(char16_t(cp));
            } else {
                chars[0] = QChar(QChar::highSurrogate(cp));
                chars[1] = QChar(QChar::lowSurrogate(cp));
                charCount = 2;
            }
            quint32 glyphIndex = 0;
            int numGlyphs = 1;
            if (raw.glyphIndexesForChars(chars, charCount, &glyphIndex, &numGlyphs) && numGlyphs == 1
                && glyphIndex != 0) {
                const qreal dpr = m_devicePixelRatio;
                qreal centre = 0.0;
                if (columns > 1) {
                    QPointF advance;
                    if (raw.advancesForGlyphIndexes(&glyphIndex, &advance, 1)) {
                        const qreal spanWidth = widthPx / dpr;
                        const qreal offset = std::max<qreal>(0.0, (spanWidth - advance.x()) / 2.0);
                        centre = TerminalGlyphGeometry::snap(offset, dpr);
                    }
                }
                const QPointF translation(centre, TerminalGlyphGeometry::snap(m_baseline, dpr));
                if (std::optional<span::graphics::DistanceFieldOutline> outline =
                        m_distanceField.extractGlyphOutline(raw, glyphIndex, dpr)) {
                    outline->translation = translation;
                    return {std::move(*outline), {}};
                }
                span::graphics::GlyphRaster raster =
                    m_distanceField.rasterizeColorOrBitmap(raw, glyphIndex, std::max<qreal>(1.0, dpr));
                if (!raster.image.isNull()) {
                    raster.glyph.quad.translate(translation);
                }
                return {{}, std::move(raster)};
            }
        }
    }

    QString text = codepointToString(cp);
    if (cp >= kAsciiLimit) {
        text = TerminalFontSet::drawableText(text);
    }
    return prepareWithLayout(text, m_styleFonts[size_t(variant)], widthPx, columns);
}

TerminalGlyphRasterizer::PreparedGlyph TerminalGlyphRasterizer::prepareText(const TerminalGlyphCell &cell)
{
    const int widthPx = deviceWidth(cell);
    if (cell.styleVariant >= 0 && cell.styleVariant < TerminalFontSet::kStyleVariantCount) {
        return prepareWithLayout(cell.text, m_styleFonts[size_t(cell.styleVariant)], widthPx, cell.columns);
    }
    // Isolate QFont before shaping on worker thread.
    QFont font = TerminalFontSet::isolatedCopy(cell.font);
    font.setUnderline(false);
    font.setStrikeOut(false);
    font.setStyleStrategy(QFont::StyleStrategy(font.styleStrategy() | QFont::NoSubpixelAntialias));
    return prepareWithLayout(cell.text, font, widthPx, cell.columns);
}

span::graphics::GlyphRaster TerminalGlyphRasterizer::codepoint(char32_t cp, int styleVariant, int widthPx, int columns)
{
    PreparedGlyph prepared = prepareCodepoint(cp, styleVariant, widthPx, columns);
    return prepared.outline.isValid() ? span::graphics::DistanceFieldRasterizer::rasterizeOutline(prepared.outline)
                                      : std::move(prepared.raster);
}

span::graphics::GlyphRaster TerminalGlyphRasterizer::text(const TerminalGlyphCell &cell)
{
    PreparedGlyph prepared = prepareText(cell);
    return prepared.outline.isValid() ? span::graphics::DistanceFieldRasterizer::rasterizeOutline(prepared.outline)
                                      : std::move(prepared.raster);
}

TerminalGlyphRasterizer::PreparedGlyph
TerminalGlyphRasterizer::prepareWithLayout(const QString &text, const QFont &font, int widthPx, int columns)
{
    const qreal dpr = m_devicePixelRatio;
    QTextLayout layout(text, font);
    QTextOption option;
    option.setWrapMode(QTextOption::NoWrap);
    layout.setTextOption(option);
    layout.beginLayout();
    QTextLine line = layout.createLine();
    if (line.isValid()) {
        line.setLineWidth(std::numeric_limits<qreal>::max());
        line.setPosition(QPointF());
    }
    layout.endLayout();
    if (!line.isValid()) return {};

    const qreal spanWidth = widthPx / dpr;
    const qreal centre = columns > 1
        ? TerminalGlyphGeometry::snap(std::max<qreal>(0.0, (spanWidth - line.naturalTextWidth()) / 2.0), dpr)
        : 0.0;
    const qreal baseline = TerminalGlyphGeometry::snap(m_baseline, dpr);
    if (std::optional<span::graphics::DistanceFieldOutline> outline =
            m_distanceField.extractRunsOutline(layout.glyphRuns(), QPointF(centre, baseline - line.ascent()), dpr)) {
        return {std::move(*outline), {}};
    }

    const int pad = int(std::ceil(m_cellHeight * dpr));
    const QSize canvas(widthPx + 2 * pad, int(std::ceil(m_cellHeight * dpr)) + 2 * pad);
    QImage image(canvas, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    image.setDevicePixelRatio(dpr);
    {
        QPainter painter(&image);
        painter.setPen(Qt::white);
        const qreal origin = pad / dpr;
        layout.draw(&painter, QPointF(origin + centre, origin + baseline - line.ascent()));
    }
    const QImage pixels = image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    return {{},
            span::graphics::DistanceFieldRasterizer::extractInked(
                pixels, QPoint(-pad, -pad), dpr, span::graphics::DistanceFieldRasterizer::hasColorPixels(pixels))};
}

span::graphics::GlyphRaster TerminalGlyphRasterizer::chrome(const TerminalCustomGlyph &glyph) const
{
    const qreal dpr = m_devicePixelRatio;
    const QRectF cell(0, 0, glyph.cell.width(), glyph.cell.height());
    QVector<TerminalCoverageMesh> meshes;
    QVector<QRectF> rects;
    if (TerminalBoxDrawing::supports(glyph.text)) {
        const TerminalBoxDrawingGeometry geometry = TerminalBoxDrawing::geometry(glyph.text, cell, dpr);
        for (const TerminalStrokePath &stroke : geometry.strokes) {
            meshes.push_back(TerminalStrokeMeshBuilder::build(stroke.centerLine, stroke.normals, stroke.width, dpr));
        }
    } else if (TerminalBraille::supports(glyph.text)) {
        meshes.push_back(TerminalBrailleMeshBuilder::build(TerminalBraille::geometry(glyph.text, cell, dpr)));
    } else {
        rects = TerminalBlockElements::rectangles(glyph.text, cell, dpr);
    }

    qreal left = std::numeric_limits<qreal>::max();
    qreal top = left;
    qreal right = std::numeric_limits<qreal>::lowest();
    qreal bottom = right;
    const auto include = [&](qreal x, qreal y) {
        left = std::min(left, x);
        top = std::min(top, y);
        right = std::max(right, x);
        bottom = std::max(bottom, y);
    };
    for (const TerminalCoverageMesh &mesh : meshes) {
        for (const TerminalCoverageMeshVertex &vertex : mesh.vertices)
            include(vertex.position.x(), vertex.position.y());
    }
    for (const QRectF &rect : rects) {
        include(rect.left(), rect.top());
        include(rect.right(), rect.bottom());
    }
    if (!(right > left && bottom > top)) return {};
    const QPoint origin(int(std::floor(left * dpr)), int(std::floor(top * dpr)));
    const QSize size(int(std::ceil(right * dpr)) - origin.x(), int(std::ceil(bottom * dpr)) - origin.y());
    QImage canvas(size, QImage::Format_Alpha8);
    canvas.fill(0);
    const auto cover = [&canvas](int x, int y, float coverage) {
        if (coverage <= 0) return;
        uchar *pixel = canvas.scanLine(y) + x;
        const float value = coverage + *pixel * (255.0f - coverage) / 255.0f;
        *pixel = uchar(std::clamp(std::lround(value), 0L, 255L));
    };
    for (const TerminalCoverageMesh &mesh : meshes) {
        for (qsizetype index = 0; index + 2 < mesh.indices.size(); index += 3) {
            const TerminalCoverageMeshVertex *corner[3] = {&mesh.vertices.at(mesh.indices.at(index)),
                                                           &mesh.vertices.at(mesh.indices.at(index + 1)),
                                                           &mesh.vertices.at(mesh.indices.at(index + 2))};
            float x[3];
            float y[3];
            for (int k = 0; k < 3; ++k) {
                x[k] = float(corner[k]->position.x() * dpr - origin.x());
                y[k] = float(corner[k]->position.y() * dpr - origin.y());
            }
            span::graphics::rasterizeTriangle(
                x, y, size.width(), size.height(), [&](int px, int py, const float (&weights)[3]) {
                    cover(px, py,
                          weights[0] * corner[0]->coverage + weights[1] * corner[1]->coverage
                              + weights[2] * corner[2]->coverage);
                });
        }
    }
    for (const QRectF &rect : rects) {
        const QRectF device(rect.left() * dpr - origin.x(), rect.top() * dpr - origin.y(), rect.width() * dpr,
                            rect.height() * dpr);
        const int firstX = std::max(0, int(std::ceil(device.left() - 0.5)));
        const int endX = std::min(size.width(), int(std::ceil(device.right() - 0.5)));
        const int firstY = std::max(0, int(std::ceil(device.top() - 0.5)));
        const int endY = std::min(size.height(), int(std::ceil(device.bottom() - 0.5)));
        for (int py = firstY; py < endY; ++py) {
            for (int px = firstX; px < endX; ++px) cover(px, py, 255.0f);
        }
    }
    return span::graphics::DistanceFieldRasterizer::extractInked(canvas, origin, dpr, false);
}

} // namespace span::terminal
