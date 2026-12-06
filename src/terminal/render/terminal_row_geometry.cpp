#include "terminal/render/terminal_row_geometry.h"

#include "terminal/core/terminal_color.h"
#include "terminal/render/terminal_drawn_glyphs.h"

#include <QVarLengthArray>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>

namespace span::terminal {

namespace {

constexpr qsizetype kMaxVertices = std::numeric_limits<quint16>::max();
constexpr qsizetype kChromeIndexInlineCapacity = 128;
constexpr qsizetype kTextIndexInlineCapacity = 1536;
constexpr qsizetype kDecorationIndexInlineCapacity = 128;
constexpr int kContrastCacheCapacity = 16;
constexpr qsizetype kVerticesPerQuad = 4;
constexpr char32_t kPrintableAsciiFirst = 0x20u;
constexpr char32_t kPrintableAsciiLast = 0x7eu;
constexpr char32_t kCustomChromeMinCodepoint = 0x2500u;

bool isCustomChromeCodepoint(char32_t cp)
{
    return cp >= kCustomChromeMinCodepoint
        && (TerminalBoxDrawing::supports(cp) || TerminalBlockElements::supports(cp) || TerminalBraille::supports(cp));
}

struct ContrastCacheEntry {
    quint64 fgRgba64 = 0;
    quint64 bgRgba64 = 0;
    QColor adjusted;
};

class RowContrastCache final {
public:
    QColor resolve(const QColor &foreground, const QColor &background)
    {
        if (!foreground.isValid() || foreground.alpha() <= 0 || !background.isValid() || background.alpha() <= 0) {
            return foreground;
        }
        const quint64 fgKey = foreground.rgba64();
        const quint64 bgKey = background.rgba64();
        if (m_hasLast && fgKey == m_lastFg && bgKey == m_lastBg) {
            return m_lastResult;
        }
        for (int index = 0; index < m_count; ++index) {
            const ContrastCacheEntry &entry = m_entries[size_t(index)];
            if (entry.fgRgba64 == fgKey && entry.bgRgba64 == bgKey) {
                m_hasLast = true;
                m_lastFg = fgKey;
                m_lastBg = bgKey;
                m_lastResult = entry.adjusted;
                return entry.adjusted;
            }
        }
        const QColor adjusted = ensureMinimumContrast(foreground, background);
        m_hasLast = true;
        m_lastFg = fgKey;
        m_lastBg = bgKey;
        m_lastResult = adjusted;
        const int slot = m_count < kContrastCacheCapacity ? m_count++ : m_nextEvict;
        m_entries[size_t(slot)] = {fgKey, bgKey, adjusted};
        if (m_count == kContrastCacheCapacity) {
            m_nextEvict = (slot + 1) % kContrastCacheCapacity;
        }
        return adjusted;
    }

private:
    std::array<ContrastCacheEntry, kContrastCacheCapacity> m_entries{};
    int m_count = 0;
    int m_nextEvict = 0;
    bool m_hasLast = false;
    quint64 m_lastFg = 0;
    quint64 m_lastBg = 0;
    QColor m_lastResult;
};

qsizetype estimateRowQuads(const Line &line)
{
    qsizetype quads = 0;
    PackedColor lastBg = PackedColor::defaultColor();
    bool lastReverse = false;
    for (const Cell &cell : line.cells) {
        if (cell.continuation()) continue;
        if (!cell.isEmptyText() && !cell.style.conceal()) {
            ++quads;
            if (cell.style.underline() != UnderlineStyle::None) ++quads;
            if (cell.style.strike()) ++quads;
            if (cell.style.overline()) ++quads;
        }
        const bool reverse = cell.style.reverse();
        const PackedColor bg = reverse ? cell.style.foreground : cell.style.background;
        if ((!bg.isDefault() || reverse) && (bg != lastBg || reverse != lastReverse)) {
            ++quads;
        }
        lastBg = bg;
        lastReverse = reverse;
    }
    return quads;
}

using Ink = span::graphics::GlyphInk;

QColor resolveColor(PackedColor color, const QColor &defaultColor, const QVector<QColor> &ansiPalette)
{
    if (color.isDefault()) {
        return defaultColor;
    }
    const int slot = color.paletteIndex();
    if (slot >= 0 && slot < ansiPalette.size()) {
        return ansiPalette.at(slot);
    }
    return color.toQColor();
}

QColor faintColor(const QColor &ink, const QColor &background)
{
    if (!background.isValid() || background.alpha() == 0) {
        QColor result = ink;
        result.setAlphaF(ink.alphaF() * 0.5);
        return result;
    }
    const auto mix = [](int from, int to) { return (from + to + 1) / 2; };
    return QColor(mix(ink.red(), background.red()), mix(ink.green(), background.green()),
                  mix(ink.blue(), background.blue()), ink.alpha());
}

Ink premultiplied(const QColor &color, int coverage = 255)
{
    return span::graphics::premultiplyColor(color, coverage);
}

class Writer {
public:
    Writer(TerminalRowGeometry &geometry, const span::graphics::GlyphAtlas &atlas)
        : m_geometry(geometry),
          m_maskScale(1.0 / atlas.size(span::graphics::GlyphAtlas::Page::Mask)),
          m_colorScale(1.0 / atlas.size(span::graphics::GlyphAtlas::Page::Color)),
          m_solid(span::graphics::GlyphAtlas::solidTexel() * m_maskScale)
    {}

    template <typename IndexSink>
    void quad(const QRectF &rect, const QRectF &texels, Ink ink, IndexSink &indices, bool field = false,
              bool color = false, bool blink = false)
    {
        if (rect.isEmpty() || !reserve(4)) return;
        const auto first = quint16(m_geometry.vertices.size());
        const qreal scale = color ? m_colorScale : m_maskScale;
        const float left = float(texels.left() * scale);
        const float top = float(texels.top() * scale);
        const float right = float(texels.right() * scale);
        const float bottom = float(texels.bottom() * scale);
        vertex(rect.left(), rect.top(), left, top, ink, field, color, blink);
        vertex(rect.right(), rect.top(), right, top, ink, field, color, blink);
        vertex(rect.left(), rect.bottom(), left, bottom, ink, field, color, blink);
        vertex(rect.right(), rect.bottom(), right, bottom, ink, field, color, blink);
        emitQuadIndices(indices, first);
    }

    template <typename IndexSink> void solid(const QRectF &rect, const QColor &color, IndexSink &indices)
    {
        if (rect.isEmpty() || !reserve(4)) return;
        const Ink ink = premultiplied(color);
        const auto first = quint16(m_geometry.vertices.size());
        const float u = float(m_solid.x());
        const float v = float(m_solid.y());
        vertex(rect.left(), rect.top(), u, v, ink);
        vertex(rect.right(), rect.top(), u, v, ink);
        vertex(rect.left(), rect.bottom(), u, v, ink);
        vertex(rect.right(), rect.bottom(), u, v, ink);
        emitQuadIndices(indices, first);
    }

private:
    template <typename IndexSink> static void emitQuadIndices(IndexSink &indices, quint16 first)
    {
        const quint16 quad[6] = {
            first, quint16(first + 1), quint16(first + 2), quint16(first + 2), quint16(first + 1), quint16(first + 3),
        };
        const qsizetype offset = indices.size();
        indices.resize(offset + 6);
        std::memcpy(indices.data() + offset, quad, sizeof(quad));
    }

    bool reserve(qsizetype count) const { return m_geometry.vertices.size() + count <= kMaxVertices; }

    void vertex(qreal x, qreal y, float u, float v, Ink ink, bool field = false, bool color = false, bool blink = false)
    {
        m_geometry.vertices.push_back({float(x), float(y), u, v, ink.r, ink.g, ink.b, ink.a, uchar(field ? 255 : 0),
                                       uchar(color ? 255 : 0), uchar(blink ? 255 : 0), 0});
    }

    TerminalRowGeometry &m_geometry;
    const qreal m_maskScale;
    const qreal m_colorScale;
    const QPointF m_solid;
};

template <typename IndexSink>
void writeDecoration(Writer &writer, IndexSink &indices, const QRectF &cell, const QColor &color,
                     const QColor &underlineColor, UnderlineStyle underline, bool strike, bool overline,
                     qreal devicePixelRatio)
{
    const qreal thickness = std::max<qreal>(1.0 / devicePixelRatio, cell.height() * 0.06);
    const qreal underlineY = cell.bottom() - std::max<qreal>(thickness, cell.height() * 0.12);
    if (underline == UnderlineStyle::Curly) {
        const qreal segment = std::max<qreal>(2.0 / devicePixelRatio, cell.width() / 8.0);
        for (qreal x = cell.left(); x < cell.right(); x += segment) {
            const qreal y = underlineY + (int((x - cell.left()) / segment) % 2 ? thickness : 0);
            writer.solid(QRectF(x, y, std::min(segment, cell.right() - x), thickness), underlineColor, indices);
        }
    } else if (underline == UnderlineStyle::Dotted || underline == UnderlineStyle::Dashed) {
        const bool dotted = underline == UnderlineStyle::Dotted;
        const qreal dash = dotted ? thickness : std::max<qreal>(thickness * 3, cell.width() / 5);
        const qreal gap = dotted ? thickness : thickness * 1.5;
        for (qreal x = cell.left(); x < cell.right(); x += dash + gap) {
            writer.solid(QRectF(x, underlineY, std::min(dash, cell.right() - x), thickness), underlineColor, indices);
        }
    } else if (underline != UnderlineStyle::None) {
        writer.solid(QRectF(cell.left(), underlineY, cell.width(), thickness), underlineColor, indices);
        if (underline == UnderlineStyle::Double) {
            writer.solid(QRectF(cell.left(), underlineY - thickness * 2, cell.width(), thickness), underlineColor,
                         indices);
        }
    }
    if (strike) {
        writer.solid(QRectF(cell.left(), cell.center().y() - thickness / 2, cell.width(), thickness), color, indices);
    }
    if (overline) {
        writer.solid(QRectF(cell.left(), cell.top(), cell.width(), thickness), color, indices);
    }
}

template <qsizetype InlineCapacity>
void appendIndices(QVector<quint16> &destination, const QVarLengthArray<quint16, InlineCapacity> &source)
{
    if (source.isEmpty()) return;
    const qsizetype offset = destination.size();
    destination.resize(offset + source.size());
    std::memcpy(destination.data() + offset, source.constData(), size_t(source.size()) * sizeof(quint16));
}

void write(TerminalRowGeometry &geometry, const Line &line, const TerminalRenderStyle &style,
           TerminalGlyphCache &glyphs, RowContrastCache &contrastCache, int *glyphCount)
{
    geometry.vertices.clear();
    geometry.indices.clear();
    if (glyphCount) *glyphCount = 0;
    geometry.atlas = glyphs.atlas();
    if (!geometry.atlas) return;

    const qsizetype estimatedQuads = estimateRowQuads(line);
    if (estimatedQuads > 0) {
        geometry.vertices.reserve(std::min(kMaxVertices, estimatedQuads * kVerticesPerQuad));
    }

    const TerminalFontSet &fonts = style.fonts;
    const QColor &foreground = style.foreground;
    const QColor &background = style.background;
    const QVector<QColor> &ansiPalette = style.ansiPalette;
    const qreal cellWidth = fonts.cellWidth();
    const qreal cellHeight = fonts.cellHeight();
    const qreal ratio = fonts.devicePixelRatio();

    Writer writer(geometry, *geometry.atlas);
    QVarLengthArray<quint16, kChromeIndexInlineCapacity> chromeIndices;
    QVarLengthArray<quint16, kTextIndexInlineCapacity> textIndices;
    QVarLengthArray<quint16, kDecorationIndexInlineCapacity> decorationIndices;

    QRectF currentBgRect;
    QColor currentBgColor;
    bool hasBackground = false;
    const auto flushBackground = [&]() {
        if (hasBackground) {
            writer.solid(currentBgRect, currentBgColor, geometry.indices);
            currentBgRect = {};
            currentBgColor = {};
            hasBackground = false;
        }
    };

    int paintedGlyphs = 0;
    for (int column = 0; column < line.cells.size(); ++column) {
        const Cell &cell = line.cells.at(column);
        if (cell.continuation()) {
            continue;
        }

        const int span = std::max(1, cell.width());
        const qreal x = TerminalGlyphGeometry::snap(column * cellWidth, ratio);
        const qreal spanWidth = TerminalGlyphGeometry::snap(span * cellWidth, ratio);
        QColor cellForeground = resolveColor(cell.style.foreground, foreground, ansiPalette);
        QColor cellBackground = resolveColor(cell.style.background, background, ansiPalette);
        if (cell.style.reverse()) {
            std::swap(cellForeground, cellBackground);
        }
        const bool drawBackground =
            cellBackground.isValid() && cellBackground.alpha() > 0 && cellBackground != background;
        if (drawBackground && hasBackground && currentBgColor == cellBackground
            && qFuzzyCompare(currentBgRect.right(), x)) {
            currentBgRect.setWidth(currentBgRect.width() + spanWidth);
        } else {
            flushBackground();
            if (drawBackground) {
                currentBgRect = QRectF(x, 0, spanWidth, cellHeight);
                currentBgColor = cellBackground;
                hasBackground = true;
            }
        }

        if (cell.isEmptyText() || cell.style.conceal()) {
            continue;
        }

        const QRectF cellRect(x, 0, spanWidth, cellHeight);
        const bool blink = cell.style.blink();
        const int variant = TerminalFontSet::styleVariantIndex(cell.style);
        const auto emitDecorations = [&](const QColor &paintColor) {
            if (cell.style.underline() != UnderlineStyle::None || cell.style.strike() || cell.style.overline()) {
                const QColor underlineColor = resolveColor(cell.style.underlineColor, paintColor, ansiPalette);
                writeDecoration(writer, decorationIndices, cellRect, paintColor, underlineColor, cell.style.underline(),
                                cell.style.strike(), cell.style.overline(), ratio);
            }
        };
        const auto emitGlyph = [&](const span::graphics::GlyphMetrics &glyph, const QColor &paintColor) {
            if (glyph.texels.isNull()) return;
            const Ink ink = glyph.color ? Ink{uchar(paintColor.alpha()), uchar(paintColor.alpha()),
                                              uchar(paintColor.alpha()), uchar(paintColor.alpha())}
                                        : premultiplied(paintColor);
            writer.quad(glyph.quad.translated(cellRect.topLeft()), glyph.texels, ink, textIndices, glyph.field,
                        glyph.color, blink);
        };

        if (cell.isSingleCodepoint()) {
            const char32_t cp = cell.codepoint();
            if (cp >= kPrintableAsciiFirst && cp <= kPrintableAsciiLast && span == 1) {
                QColor paintColor = contrastCache.resolve(cellForeground, cellBackground);
                if (cell.style.faint()) paintColor = faintColor(paintColor, cellBackground);
                emitDecorations(paintColor);
                ++paintedGlyphs;
                emitGlyph(glyphs.asciiGlyph(cp, variant), paintColor);
                continue;
            }
            if (!isCustomChromeCodepoint(cp)) {
                QColor paintColor = contrastCache.resolve(cellForeground, cellBackground);
                if (cell.style.faint()) paintColor = faintColor(paintColor, cellBackground);
                emitDecorations(paintColor);
                ++paintedGlyphs;
                emitGlyph(glyphs.codepointGlyph(cp, variant, cellRect, span), paintColor);
                continue;
            }
        }

        const QString cellText = line.cellText(column);
        const bool customChrome = TerminalBoxDrawing::supports(cellText) || TerminalBlockElements::supports(cellText)
            || TerminalBraille::supports(cellText);
        // Skip contrast lift on box/block/braille chrome; apply faint after contrast repair.
        QColor paintColor = customChrome ? cellForeground : contrastCache.resolve(cellForeground, cellBackground);
        if (cell.style.faint()) {
            paintColor = faintColor(paintColor, cellBackground);
        }
        emitDecorations(paintColor);

        if (customChrome) {
            ++paintedGlyphs;
            const TerminalCustomGlyph customGlyph{cellText, cellRect};
            const span::graphics::GlyphMetrics &chrome = glyphs.chrome(customGlyph);
            if (!chrome.texels.isNull()) {
                writer.quad(chrome.quad.translated(cellRect.topLeft()), chrome.texels, premultiplied(paintColor),
                            chromeIndices, false, false, blink);
            }
            continue;
        }

        ++paintedGlyphs;
        const TerminalGlyphCell glyphCell{TerminalFontSet::drawableText(cellText), fonts.styleFont(variant), cellRect,
                                          span, variant};
        emitGlyph(glyphs.glyph(glyphCell), paintColor);
    }

    flushBackground();
    geometry.indices.reserve(geometry.indices.size() + chromeIndices.size() + textIndices.size()
                             + decorationIndices.size());
    appendIndices(geometry.indices, chromeIndices);
    appendIndices(geometry.indices, textIndices);
    appendIndices(geometry.indices, decorationIndices);
    if (glyphCount) *glyphCount = paintedGlyphs;
}

} // namespace

TerminalRowGeometry TerminalRowGeometryBuilder::build(const Line &line, const TerminalRenderStyle &style,
                                                      TerminalGlyphCache &glyphs, int *glyphCount)
{
    TerminalRowGeometry geometry;
    RowContrastCache contrastCache;
    write(geometry, line, style, glyphs, contrastCache, glyphCount);
    // Atlas rolled over mid-row: rebuild once so all glyphs reference the new atlas.
    if (geometry.atlas != glyphs.atlas()) {
        write(geometry, line, style, glyphs, contrastCache, glyphCount);
    }
    return geometry;
}

} // namespace span::terminal
