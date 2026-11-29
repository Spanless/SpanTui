#pragma once

#include "terminal/api/terminal_types.h"
#include "terminal/render/terminal_font_set.h"
#include "terminal/render/terminal_glyph_atlas.h"

#include <QColor>
#include <QVector>

#include <memory>

namespace span::terminal {

// Everything outside the snapshot that decides how a row is laid out. The
// generation changes whenever any field does; a prepared frame is only
// presented under the generation it was built for.
struct TerminalRenderStyle {
    quint64 generation = 0;
    TerminalFontSet fonts;
    QColor foreground;
    QColor background;
    QVector<QColor> ansiPalette;
};

// Vertex of the terminal cell shader: logical position, normalized atlas
// coordinate and premultiplied colour. Untextured quads sample the mask
// page's opaque texel, so the colour alone paints them. `field` is 255 for
// text glyphs, whose mask texels are a distance field the shader turns into
// coverage (see TerminalFieldText); `color` is 255 for colour glyphs, whose
// texels are on the colour page; `blink` is 255 for blinking glyphs/chrome,
// modulated on the GPU by the `blinkOpacity` uniform.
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

// Everything one row paints, as one triangle list in paint order:
// backgrounds, box-drawing/block/braille chrome, text, decorations. Glyph
// texels refer to `atlas`.
struct TerminalRowGeometry {
    QVector<TerminalCellVertex> vertices;
    QVector<quint16> indices;
    std::shared_ptr<const TerminalGlyphAtlas> atlas;
};

class TerminalRowGeometryBuilder final {
public:
    // Single-pass row layout and geometry emission: rasterizes new glyphs into
    // `glyphs` as needed, encodes blink flags in vertices for GPU-side blink,
    // and optionally reports the number of painted glyph + chrome cells.
    static TerminalRowGeometry build(const Line &line, const TerminalRenderStyle &style, TerminalGlyphCache &glyphs,
                                     int *glyphCount = nullptr);
};

} // namespace span::terminal
