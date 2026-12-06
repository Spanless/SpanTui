#include "graphics/glyph_run_cache.h"

#include <QThreadStorage>

#include <algorithm>
#include <cmath>
#include <vector>

namespace span::graphics {

namespace {

using Page = GlyphAtlas::Page;

constexpr int kFirstMask = 2048;
constexpr int kLargestMask = 8192;
constexpr int kFirstColor = 512;
constexpr int kLargestColor = 2048;
constexpr qreal kDprQuantizeScale = 10000.0;

qint64 quantizeDpr(qreal dpr)
{
    return qint64(std::llround(std::max<qreal>(1.0, dpr) * kDprQuantizeScale));
}

quint64 packKey(int fontId, quint32 glyphIndex)
{
    return (quint64(quint32(fontId)) << 32) | quint64(glyphIndex);
}

using SharedCacheMap = QHash<qint64, std::weak_ptr<GlyphRunCache>>;

// Owning-thread only (QRawFont affinity; QThreadStorage cleans up before OS thread detach).
std::shared_ptr<SharedCacheMap> &sharedRunCacheRegistry()
{
    static QThreadStorage<std::shared_ptr<SharedCacheMap> *> storage;
    if (!storage.hasLocalData()) {
        storage.setLocalData(new std::shared_ptr<SharedCacheMap>(std::make_shared<SharedCacheMap>()));
    }
    return *storage.localData();
}

} // namespace

GlyphRunCache::GlyphRunCache(qreal devicePixelRatio)
    : m_dpr(std::max<qreal>(1.0, devicePixelRatio)),
      m_atlas(std::make_shared<GlyphAtlas>(kFirstMask, kFirstColor))
{}

GlyphRunCache::~GlyphRunCache() = default;

std::shared_ptr<GlyphRunCache> GlyphRunCache::acquire(qreal devicePixelRatio)
{
    std::shared_ptr<SharedCacheMap> &registry = sharedRunCacheRegistry();
    const qint64 key = quantizeDpr(devicePixelRatio);
    if (const auto found = registry->constFind(key); found != registry->cend()) {
        if (std::shared_ptr<GlyphRunCache> cached = found->lock()) return cached;
    }
    registry->removeIf([](SharedCacheMap::iterator it) { return it->expired(); });
    std::weak_ptr<SharedCacheMap> weakRegistry = registry;
    std::shared_ptr<GlyphRunCache> created(new GlyphRunCache(devicePixelRatio),
                                           [weakRegistry, key](GlyphRunCache *cache) {
                                               delete cache;
                                               if (const std::shared_ptr<SharedCacheMap> map = weakRegistry.lock()) {
                                                   const auto it = map->find(key);
                                                   if (it != map->end() && it->expired()) map->erase(it);
                                               }
                                           });
    registry->insert(key, created);
    return created;
}

int GlyphRunCache::fontIndex(const QRawFont &rawFont)
{
    if (m_lastFont >= 0 && m_lastRawFont == rawFont) return m_lastFont;
    if (const auto found = m_fontIndices.constFind(rawFont); found != m_fontIndices.cend()) {
        m_lastRawFont = rawFont;
        return m_lastFont = *found;
    }
    const int nextId = int(m_fontIndices.size());
    m_fontIndices.insert(rawFont, nextId);
    m_lastRawFont = rawFont;
    return m_lastFont = nextId;
}

const GlyphMetrics &GlyphRunCache::glyph(int fontId, const QRawFont &rawFont, quint32 glyphIndex)
{
    const quint64 key = packKey(fontId, glyphIndex);
    auto found = m_glyphs.find(key);
    if (found == m_glyphs.end()) {
        found = m_glyphs.insert(key, place(m_rasterizer.rasterizeGlyph(rawFont, glyphIndex, m_dpr)));
    }
    found->lastUse = ++m_clock;
    return found->glyph;
}

const GlyphMetrics &GlyphRunCache::glyph(const QRawFont &rawFont, quint32 glyphIndex)
{
    return glyph(fontIndex(rawFont), rawFont, glyphIndex);
}

GlyphRunCache::Entry GlyphRunCache::place(GlyphRaster raster)
{
    Entry entry{raster.glyph, QRect(), 0};
    if (raster.image.isNull()) return entry;
    const Page page = raster.glyph.color ? Page::Color : Page::Mask;
    std::optional<QPoint> position = m_atlas->insert(page, raster.image);
    if (!position) {
        replaceAtlas(page);
        position = m_atlas->insert(page, raster.image);
    }
    if (!position) {
        entry.glyph.texels = QRectF();
        return entry;
    }
    entry.slot = QRect(*position, raster.image.size());
    entry.glyph.texels.translate(*position);
    return entry;
}

void GlyphRunCache::replaceAtlas(Page full)
{
    const std::shared_ptr<const GlyphAtlas> old = m_atlas;
    const auto grown = [&](Page page, int largest) {
        const int size = old->size(page);
        return page == full ? std::min(largest, size * 2) : size;
    };
    m_atlas = std::make_shared<GlyphAtlas>(grown(Page::Mask, kLargestMask), grown(Page::Color, kLargestColor));

    std::vector<Entry *> placed;
    placed.reserve(size_t(m_glyphs.size()));
    for (Entry &entry : m_glyphs) {
        if (!entry.slot.isNull()) placed.push_back(&entry);
    }
    std::sort(placed.begin(), placed.end(),
              [](const Entry *left, const Entry *right) { return left->lastUse > right->lastUse; });
    qint64 room[2] = {qint64(m_atlas->size(Page::Mask)) * m_atlas->size(Page::Mask) / 2,
                      qint64(m_atlas->size(Page::Color)) * m_atlas->size(Page::Color) / 2};
    for (Entry *entry : placed) {
        qint64 &left = room[entry->glyph.color ? 1 : 0];
        left -= qint64(entry->slot.width() + 1) * (entry->slot.height() + 1);
        if (left < 0) entry->lastUse = 0;
    }
    std::stable_sort(placed.begin(), placed.end(),
                     [](const Entry *left, const Entry *right) { return left->slot.height() > right->slot.height(); });
    for (Entry *entry : placed) {
        if (entry->lastUse == 0) continue;
        const Page page = entry->glyph.color ? Page::Color : Page::Mask;
        const std::optional<QPoint> position = m_atlas->copyFrom(*old, page, entry->slot);
        if (!position) {
            entry->lastUse = 0;
            continue;
        }
        entry->glyph.texels.translate(*position - entry->slot.topLeft());
        entry->slot.moveTopLeft(*position);
    }
    m_glyphs.removeIf([](QHash<quint64, Entry>::iterator it) { return it->lastUse == 0; });
}

} // namespace span::graphics
