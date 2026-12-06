#pragma once

#include "graphics/distance_field_rasterizer.h"
#include "terminal/render/terminal_font_set.h"

#include <QFont>
#include <QRawFont>
#include <QRectF>
#include <QString>

#include <array>

namespace span::terminal {

struct TerminalGlyphCell {
    QString text;
    QFont font;
    QRectF cell;
    int columns = 1;
    int styleVariant = -1;
};

struct TerminalCustomGlyph {
    QString text;
    QRectF cell;
};

// Per-thread only: owns QRawFont instances that must be destroyed on the creating thread.
class TerminalGlyphRasterizer final {
public:
    struct PreparedGlyph {
        span::graphics::DistanceFieldOutline outline;
        span::graphics::GlyphRaster raster;
    };

    explicit TerminalGlyphRasterizer(const TerminalFontSet &fonts);

    int deviceWidth(qreal logicalWidth) const;
    int deviceWidth(const TerminalGlyphCell &cell) const;

    PreparedGlyph prepareCodepoint(char32_t cp, int styleVariant, int widthPx, int columns);
    PreparedGlyph prepareText(const TerminalGlyphCell &cell);

    span::graphics::GlyphRaster codepoint(char32_t cp, int styleVariant, int widthPx, int columns);
    span::graphics::GlyphRaster text(const TerminalGlyphCell &cell);
    span::graphics::GlyphRaster chrome(const TerminalCustomGlyph &glyph) const;

private:
    PreparedGlyph prepareWithLayout(const QString &text, const QFont &font, int widthPx, int columns);

    qreal m_devicePixelRatio = 1;
    qreal m_cellHeight = 0;
    qreal m_baseline = 0;
    std::array<QFont, TerminalFontSet::kStyleVariantCount> m_styleFonts;
    std::array<QRawFont, TerminalFontSet::kStyleVariantCount> m_primaryRawFonts;
    span::graphics::DistanceFieldRasterizer m_distanceField;
};

} // namespace span::terminal
