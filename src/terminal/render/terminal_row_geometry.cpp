#include "terminal/render/terminal_row_geometry.h"

#include "terminal/core/terminal_color.h"
#include "terminal/render/terminal_drawn_glyphs.h"

#include <QVarLengthArray>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace span::terminal {

namespace {

// Indices are 16 bit per row; a row that would need more drops what does not
// fit. The scene graph widens them to 32 bit when merging rows into one mesh.
constexpr qsizetype kMaxVertices = std::numeric_limits<quint16>::max();

struct Ink {
    uchar r = 0;
    uchar g = 0;
    uchar b = 0;
    uchar a = 0;
};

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

// SGR 2 halves the ink's distance to the cell background, as xterm and
// Windows Terminal do, so faint text stays faint on any theme.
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
    const int alpha = (color.alpha() * coverage + 127) / 255;
    const QRgb rgba = qPremultiply(qRgba(color.red(), color.green(), color.blue(), alpha));
    return {uchar(qRed(rgba)), uchar(qGreen(rgba)), uchar(qBlue(rgba)), uchar(qAlpha(rgba))};
}

class Writer {
public:
    Writer(TerminalRowGeometry &geometry, const TerminalGlyphAtlas &atlas)
        : m_geometry(geometry),
          m_maskScale(1.0 / atlas.size(TerminalGlyphAtlas::Page::Mask)),
          m_colorScale(1.0 / atlas.size(TerminalGlyphAtlas::Page::Color)),
          m_solid(TerminalGlyphAtlas::solidTexel() * m_maskScale)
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
           TerminalGlyphCache &glyphs, int *glyphCount)
{
    geometry.vertices.clear();
    geometry.indices.clear();
    if (glyphCount) *glyphCount = 0;
    geometry.atlas = glyphs.atlas();
    if (!geometry.atlas) return;

    const TerminalFontSet &fonts = style.fonts;
    const QColor &foreground = style.foreground;
    const QColor &background = style.background;
    const QVector<QColor> &ansiPalette = style.ansiPalette;
    const qreal cellWidth = fonts.cellWidth();
    const qreal cellHeight = fonts.cellHeight();
    const qreal ratio = fonts.devicePixelRatio();

    Writer writer(geometry, *geometry.atlas);
    // Bucket indices per paint layer so a single cell scan emits triangles in
    // exact paint order: backgrounds -> chrome -> text -> decorations.
    QVarLengthArray<quint16, 128> chromeIndices;
    QVarLengthArray<quint16, 512> textIndices;
    QVarLengthArray<quint16, 128> decorationIndices;

    // fontForStyle() builds a new QFont each call; cells of one style share
    // one, which also lets the glyph cache match fonts by their shared data.
    QFont styleFonts[8];
    bool styleFontReady[8] = {};
    const auto fontFor = [&](const CellStyle &cellStyle) -> const QFont & {
        const int key = (cellStyle.bold() ? 1 : 0) | (cellStyle.italic() ? 2 : 0) | (cellStyle.strike() ? 4 : 0);
        if (!styleFontReady[key]) {
            styleFonts[key] = fonts.fontForStyle(cellStyle);
            styleFontReady[key] = true;
        }
        return styleFonts[key];
    };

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

        // Concealed cells keep their background only: no glyph, no
        // decoration, and nothing for contrast repair to re-ink.
        if (cell.isEmptyText() || cell.style.conceal()) {
            continue;
        }

        const QString cellText = line.cellText(column);
        const bool customChrome = TerminalBoxDrawing::supports(cellText) || TerminalBlockElements::supports(cellText)
            || TerminalBraille::supports(cellText);
        // Contrast is against the resolved cell pair, not the theme slot.
        // Light-theme ANSI/default ink on a dark Codex composer, or dark-theme
        // gray on the light plane, both fail the same way. Chrome glyphs stay
        // put so dim tracks are not turned into a solid bar.
        // Faint applies after contrast repair, which would otherwise undo it.
        QColor paintColor = customChrome ? cellForeground : ensureMinimumContrast(cellForeground, cellBackground);
        if (cell.style.faint()) {
            paintColor = faintColor(paintColor, cellBackground);
        }

        const QRectF cellRect(x, 0, spanWidth, cellHeight);
        if (cell.style.underline() != UnderlineStyle::None || cell.style.strike() || cell.style.overline()) {
            const QColor underlineColor = resolveColor(cell.style.underlineColor, paintColor, ansiPalette);
            writeDecoration(writer, decorationIndices, cellRect, paintColor, underlineColor, cell.style.underline(),
                            cell.style.strike(), cell.style.overline(), ratio);
        }

        const bool blink = cell.style.blink();
        if (customChrome) {
            ++paintedGlyphs;
            const TerminalCustomGlyph customGlyph{cellText, cellRect};
            const TerminalGlyph &chrome = glyphs.chrome(customGlyph);
            if (!chrome.texels.isNull()) {
                writer.quad(chrome.quad.translated(cellRect.topLeft()), chrome.texels, premultiplied(paintColor),
                            chromeIndices, false, false, blink);
            }
            continue;
        }

        ++paintedGlyphs;
        const TerminalGlyphCell glyphCell{TerminalFontSet::drawableText(cellText), fontFor(cell.style), cellRect, span};
        const TerminalGlyph &glyph = glyphs.glyph(glyphCell);
        if (glyph.texels.isNull()) continue;
        // Colour glyphs keep their pixels and take only the ink's opacity.
        const Ink ink = glyph.color ? Ink{uchar(paintColor.alpha()), uchar(paintColor.alpha()),
                                          uchar(paintColor.alpha()), uchar(paintColor.alpha())}
                                    : premultiplied(paintColor);
        writer.quad(glyph.quad.translated(cellRect.topLeft()), glyph.texels, ink, textIndices, glyph.field, glyph.color,
                    blink);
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
    write(geometry, line, style, glyphs, glyphCount);
    // A full atlas was replaced while this row was written; written again,
    // all of its glyphs come from the new one, which kept the ones just used.
    if (geometry.atlas != glyphs.atlas()) {
        write(geometry, line, style, glyphs, glyphCount);
    }
    return geometry;
}

} // namespace span::terminal
