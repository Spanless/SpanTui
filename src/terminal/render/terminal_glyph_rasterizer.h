#pragma once

#include "terminal/render/terminal_font_set.h"

#include <QFont>
#include <QHash>
#include <QImage>
#include <QPoint>
#include <QRawFont>
#include <QRectF>
#include <QString>

#include <optional>

class QTextLayout;

namespace span::terminal {

struct TerminalGlyphCell {
    QString text;
    QFont font;
    QRectF cell;
    int columns = 1;
};

struct TerminalCustomGlyph {
    QString text;
    QRectF cell;
};

struct TerminalGlyph {
    QRectF quad;
    QRectF texels;
    bool field = false;
    bool color = false;
};

struct TerminalGlyphRaster {
    TerminalGlyph glyph;
    QImage image;
};

// Per-thread only: owns QRawFont instances that must be destroyed on the creating thread.
class TerminalGlyphRasterizer final {
public:
    explicit TerminalGlyphRasterizer(const TerminalFontSet &fonts);

    int deviceWidth(const TerminalGlyphCell &cell) const;

    TerminalGlyphRaster text(const TerminalGlyphCell &cell);
    TerminalGlyphRaster chrome(const TerminalCustomGlyph &glyph) const;

private:
    std::optional<TerminalGlyphRaster> field(const QTextLayout &layout, QPointF origin);
    QRawFont outlineFont(const QRawFont &font, qreal pixelSize);
    bool narrowOutlines(const QRawFont &font);
    TerminalGlyphRaster inked(const QImage &canvas, QPoint origin, bool color) const;

    qreal m_devicePixelRatio = 1;
    qreal m_cellHeight = 0;
    qreal m_baseline = 0;
    QHash<QRawFont, bool> m_narrowOutlines;
    QHash<std::pair<QRawFont, qreal>, QRawFont> m_outlineFonts;
};

} // namespace span::terminal
