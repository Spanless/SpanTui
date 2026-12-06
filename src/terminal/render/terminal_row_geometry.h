#pragma once

#include "graphics/glyph_atlas.h"
#include "graphics/glyph_vertex.h"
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

struct TerminalRowGeometry {
    QVector<span::graphics::GlyphVertex> vertices;
    QVector<quint16> indices;
    std::shared_ptr<const span::graphics::GlyphAtlas> atlas;
};

class TerminalRowGeometryBuilder final {
public:
    static TerminalRowGeometry build(const Line &line, const TerminalRenderStyle &style, TerminalGlyphCache &glyphs,
                                     int *glyphCount = nullptr);
};

} // namespace span::terminal
