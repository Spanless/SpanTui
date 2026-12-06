#pragma once

#include "graphics/glyph_atlas.h"
#include "terminal/api/terminal_types.h"
#include "terminal/render/terminal_font_set.h"
#include "terminal/render/terminal_glyph_rasterizer.h"

#include <QFont>
#include <QHash>
#include <QRect>
#include <QVector>

#include <array>
#include <memory>
#include <optional>
#include <utility>

namespace span::terminal {

// Preparation-thread only (not thread-safe); must be released on the acquiring thread (QRawFont affinity).
class TerminalGlyphCache final {
public:
    static constexpr int kAsciiCacheSize = 128;

    TerminalGlyphCache();
    ~TerminalGlyphCache();

    static std::shared_ptr<TerminalGlyphCache> acquire(const TerminalFontSet &fonts);

    void setFonts(const TerminalFontSet &fonts);

    void preload(const QVector<Line> &lines, const QVector<qsizetype> &batchRows);
    void load(const QVector<TerminalGlyphCell> &cells);

    const span::graphics::GlyphMetrics &asciiGlyph(char32_t cp, int styleVariant);
    const span::graphics::GlyphMetrics &codepointGlyph(char32_t cp, int styleVariant, const QRectF &cell, int columns);
    const span::graphics::GlyphMetrics &glyph(const TerminalGlyphCell &cell);
    const span::graphics::GlyphMetrics &chrome(const TerminalCustomGlyph &glyph);

    std::shared_ptr<const span::graphics::GlyphAtlas> atlas() const { return m_atlas; }

private:
    struct CodepointKey {
        char32_t codepoint = 0;
        int styleVariant = 0;
        int width = 0;

        bool operator==(const CodepointKey &other) const noexcept
        {
            return codepoint == other.codepoint && styleVariant == other.styleVariant && width == other.width;
        }
        friend size_t qHash(const CodepointKey &key, size_t seed = 0) noexcept
        {
            return qHashMulti(seed, quint32(key.codepoint), key.styleVariant, key.width);
        }
    };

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
        span::graphics::GlyphMetrics glyph;
        QRect slot;
        quint64 lastUse = 0;
    };

    struct AsciiEntry {
        bool valid = false;
        Entry entry;
    };

    int fontIndex(const QFont &font);
    GlyphKey keyFor(const TerminalGlyphCell &cell);
    Entry place(span::graphics::GlyphRaster raster);
    void replaceAtlas(span::graphics::GlyphAtlas::Page full);

    TerminalFontSet m_fonts;
    std::optional<TerminalGlyphRasterizer> m_rasterizer;
    std::shared_ptr<span::graphics::GlyphAtlas> m_atlas;
    QVector<QFont> m_fontTable;
    int m_lastFont = -1;
    int m_singleColumnWidthPx = 0;
    int m_doubleColumnWidthPx = 0;
    quint64 m_clock = 0;
    std::array<std::array<AsciiEntry, kAsciiCacheSize>, TerminalFontSet::kStyleVariantCount> m_ascii{};
    QHash<CodepointKey, Entry> m_codepoints;
    QHash<GlyphKey, Entry> m_glyphs;
    QHash<std::pair<QString, int>, Entry> m_chrome;
};

} // namespace span::terminal
