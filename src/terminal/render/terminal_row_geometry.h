#pragma once

#include "terminal/api/terminal_types.h"
#include "terminal/render/terminal_font_set.h"
#include "terminal/render/terminal_glyph_atlas.h"

#include <QColor>
#include <QVector>

#include <memory>

namespace span::terminal {

struct TerminalRenderStyle {
    quint64 generation = 0;
    TerminalFontSet fonts;
    QColor foreground;
    QColor background;
    QVector<QColor> ansiPalette;
};

struct TerminalCellVertex {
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
static_assert(sizeof(TerminalCellVertex) == 24, "TerminalCellVertex is uploaded as is");

struct TerminalRowGeometry {
    QVector<TerminalCellVertex> vertices;
    QVector<quint16> indices;
    std::shared_ptr<const TerminalGlyphAtlas> atlas;
};

class TerminalRowGeometryBuilder final {
public:
    static TerminalRowGeometry build(const Line &line, const TerminalRenderStyle &style, TerminalGlyphCache &glyphs,
                                     int *glyphCount = nullptr);
};

} // namespace span::terminal
