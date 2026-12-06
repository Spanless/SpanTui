#pragma once

#include "graphics/distance_field_rasterizer.h"
#include "graphics/glyph_atlas.h"

#include <QHash>
#include <QRawFont>
#include <QRect>
#include <QVector>

#include <memory>

namespace span::graphics {

// Owning-thread only (QRawFont affinity); caches shaped glyphs per (QRawFont, glyphIndex).
class GlyphRunCache final {
public:
    explicit GlyphRunCache(qreal devicePixelRatio = 1.0);
    ~GlyphRunCache();

    static std::shared_ptr<GlyphRunCache> acquire(qreal devicePixelRatio);

    qreal devicePixelRatio() const { return m_dpr; }
    int fontIndex(const QRawFont &rawFont);
    const GlyphMetrics &glyph(int fontId, const QRawFont &rawFont, quint32 glyphIndex);
    const GlyphMetrics &glyph(const QRawFont &rawFont, quint32 glyphIndex);

    std::shared_ptr<const GlyphAtlas> atlas() const { return m_atlas; }

private:
    struct Entry {
        GlyphMetrics glyph;
        QRect slot;
        quint64 lastUse = 0;
    };

    Entry place(GlyphRaster raster);
    void replaceAtlas(GlyphAtlas::Page full);

    qreal m_dpr = 1.0;
    DistanceFieldRasterizer m_rasterizer;
    std::shared_ptr<GlyphAtlas> m_atlas;
    QHash<QRawFont, int> m_fontIndices;
    QRawFont m_lastRawFont;
    int m_lastFont = -1;
    quint64 m_clock = 0;
    QHash<quint64, Entry> m_glyphs;
};

} // namespace span::graphics
