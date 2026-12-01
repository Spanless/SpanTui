#pragma once

#include "terminal/render/terminal_font_set.h"
#include "terminal/render/terminal_glyph_rasterizer.h"

#include <QFont>
#include <QHash>
#include <QImage>
#include <QMutex>
#include <QPoint>
#include <QRectF>
#include <QVector>

#include <memory>
#include <optional>

namespace span::terminal {

class TerminalGlyphAtlas final {
public:
    enum class Page { Mask, Color };

    struct Upload {
        QPoint position;
        QImage image;
    };

    TerminalGlyphAtlas(int maskSize, int colorSize);

    int size(Page page) const { return sheet(page).size; }
    static QPointF solidTexel() { return {1.5, 1.5}; }

    std::optional<QPoint> insert(Page page, const QImage &image);
    QImage copy(Page page, const QRect &rect) const;
    qreal usage(Page page) const;

    QVector<Upload> takeUploads(Page page, quint64 &revision) const;

private:
    struct Placed {
        quint64 revision = 0;
        QRect rect;
    };

    struct Sheet {
        int size = 0;
        QImage image;
        quint64 revision = 1;
        QVector<Placed> log;
        int cleared = 0;
        int shelfX = 0;
        int shelfY = 0;
        int shelfHeight = 0;
    };

    const Sheet &sheet(Page page) const { return m_sheets[page == Page::Color ? 1 : 0]; }
    Sheet &sheet(Page page) { return m_sheets[page == Page::Color ? 1 : 0]; }

    mutable QMutex m_mutex;
    Sheet m_sheets[2];
};

// Preparation-thread only (not thread-safe); must be released on the acquiring thread (QRawFont affinity).
class TerminalGlyphCache final {
public:
    TerminalGlyphCache();
    ~TerminalGlyphCache();

    static std::shared_ptr<TerminalGlyphCache> acquire(const TerminalFontSet &fonts);

    void setFonts(const TerminalFontSet &fonts);

    void load(const QVector<TerminalGlyphCell> &cells);

    const TerminalGlyph &glyph(const TerminalGlyphCell &cell);
    const TerminalGlyph &chrome(const TerminalCustomGlyph &glyph);

    std::shared_ptr<const TerminalGlyphAtlas> atlas() const { return m_atlas; }

private:
    struct GlyphKey {
        QString text;
        int font = 0;
        int width = 0;

        bool operator==(const GlyphKey &other) const
        {
            return text == other.text && font == other.font && width == other.width;
        }
        friend size_t qHash(const GlyphKey &key, size_t seed = 0)
        {
            return qHashMulti(seed, key.text, key.font, key.width);
        }
    };

    struct Entry {
        TerminalGlyph glyph;
        QRect slot;
        quint64 lastUse = 0;
    };

    int fontIndex(const QFont &font);
    GlyphKey keyFor(const TerminalGlyphCell &cell);
    Entry place(TerminalGlyphRaster raster);
    void replaceAtlas(TerminalGlyphAtlas::Page full);

    TerminalFontSet m_fonts;
    std::optional<TerminalGlyphRasterizer> m_rasterizer;
    std::shared_ptr<TerminalGlyphAtlas> m_atlas;
    QVector<QFont> m_fontTable;
    int m_lastFont = -1;
    quint64 m_clock = 0;
    QHash<GlyphKey, Entry> m_glyphs;
    QHash<std::pair<QString, int>, Entry> m_chrome;
};

} // namespace span::terminal
