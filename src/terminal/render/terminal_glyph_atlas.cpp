#include "terminal/render/terminal_glyph_atlas.h"

#include "terminal/render/terminal_drawn_glyphs.h"

#include <QCoreApplication>
#include <QSemaphore>
#include <QSet>
#include <QStringList>
#include <QThread>
#include <QThreadPool>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <vector>

namespace span::terminal {

namespace {

using span::graphics::GlyphAtlas;
using Page = GlyphAtlas::Page;

constexpr int kFirstMask = 2048;
constexpr int kLargestMask = 8192;
constexpr int kFirstColor = 512;
constexpr int kLargestColor = 2048;
constexpr qsizetype kGlyphsPerHelper = 16;
constexpr int kMostHelpers = 3;
constexpr qreal kMetricQuantizeScale = 10000.0;
constexpr char32_t kPrintableAsciiFirst = 0x20u;
constexpr char32_t kPrintableAsciiLast = 0x7eu;
constexpr char32_t kCustomChromeMinCodepoint = 0x2500u;

bool isCustomChromeCodepoint(char32_t cp)
{
    return cp >= kCustomChromeMinCodepoint
        && (TerminalBoxDrawing::supports(cp) || TerminalBlockElements::supports(cp) || TerminalBraille::supports(cp));
}

bool nearlyEqual(qreal left, qreal right)
{
    return std::abs(left - right) <= 0.0001;
}

struct SharedCacheKey {
    QString fontKey;
    QStringList families;
    qint64 dpr = 0;
    qint64 cellWidth = 0;
    qint64 cellHeight = 0;
    qint64 baseline = 0;

    bool operator==(const SharedCacheKey &other) const
    {
        return fontKey == other.fontKey && families == other.families && dpr == other.dpr
            && cellWidth == other.cellWidth && cellHeight == other.cellHeight && baseline == other.baseline;
    }

    friend size_t qHash(const SharedCacheKey &key, size_t seed = 0)
    {
        return qHashMulti(seed, key.fontKey, key.families, key.dpr, key.cellWidth, key.cellHeight, key.baseline);
    }
};

qint64 quantizeMetric(qreal value)
{
    return qint64(std::llround(value * kMetricQuantizeScale));
}

SharedCacheKey sharedCacheKey(const TerminalFontSet &fonts)
{
    const QFont base = fonts.baseFont();
    return {
        base.key(),
        base.families(),
        quantizeMetric(fonts.devicePixelRatio()),
        quantizeMetric(fonts.cellWidth()),
        quantizeMetric(fonts.cellHeight()),
        quantizeMetric(fonts.baseline()),
    };
}

using SharedCacheMap = QHash<SharedCacheKey, std::weak_ptr<TerminalGlyphCache>>;

// Preparation-thread only (no locking).
std::shared_ptr<SharedCacheMap> &sharedCacheRegistry()
{
    static auto registry = std::make_shared<SharedCacheMap>();
    return registry;
}

struct HelperPool {
    std::mutex mutex;
    std::shared_ptr<QThreadPool> pool;
    bool closed = false;
    bool postRoutineRegistered = false;

    ~HelperPool() { shutdown(); }

    std::shared_ptr<QThreadPool> acquire()
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (closed || !QCoreApplication::instance() || QCoreApplication::closingDown()) return {};
        if (!pool) {
            pool = std::make_shared<QThreadPool>();
            pool->setMaxThreadCount(std::clamp(QThread::idealThreadCount() - 1, 1, kMostHelpers));
        }
        if (!postRoutineRegistered) {
            postRoutineRegistered = true;
            qAddPostRoutine(&shutdownShared);
        }
        return pool;
    }

    void shutdown()
    {
        std::shared_ptr<QThreadPool> active;
        {
            std::lock_guard<std::mutex> lock(mutex);
            closed = true;
            postRoutineRegistered = false;
            active = std::move(pool);
        }
        if (active) {
            active->setExpiryTimeout(0);
            active->waitForDone();
        }
    }

    static HelperPool &instance()
    {
        static HelperPool shared;
        return shared;
    }

    static void shutdownShared() { instance().shutdown(); }
};

std::shared_ptr<QThreadPool> sharedHelperPool()
{
    return HelperPool::instance().acquire();
}

// Only pure-CPU QDistanceField math runs on helper threads; font APIs stay on the prepare thread.
template <typename MissList> void rasterizePreparedOutlines(MissList &misses, const std::vector<size_t> &sdfJobs)
{
    if (sdfJobs.empty()) return;
    const int helpers = int(std::min<qsizetype>(kMostHelpers, qsizetype(sdfJobs.size()) / kGlyphsPerHelper - 1));
    std::atomic<size_t> next{0};
    const auto worker = [&misses, &sdfJobs, &next]() {
        for (size_t slot; (slot = next.fetch_add(1, std::memory_order_relaxed)) < sdfJobs.size();) {
            auto &prepared = misses[sdfJobs[slot]].prepared;
            prepared.raster = span::graphics::DistanceFieldRasterizer::rasterizeOutline(prepared.outline);
        }
    };
    const std::shared_ptr<QThreadPool> pool = helpers > 0 ? sharedHelperPool() : nullptr;
    if (!pool) {
        worker();
        return;
    }
    QSemaphore finished;
    int started = 0;
    for (; started < helpers; ++started) {
        const bool running = pool->tryStart([&worker, &finished]() {
            worker();
            finished.release();
        });
        if (!running) break;
    }
    worker();
    finished.acquire(started);
}

} // namespace

TerminalGlyphCache::TerminalGlyphCache() = default;

TerminalGlyphCache::~TerminalGlyphCache() = default;

std::shared_ptr<TerminalGlyphCache> TerminalGlyphCache::acquire(const TerminalFontSet &fonts)
{
    std::shared_ptr<SharedCacheMap> &registry = sharedCacheRegistry();
    const SharedCacheKey key = sharedCacheKey(fonts);
    if (const auto found = registry->constFind(key); found != registry->cend()) {
        if (std::shared_ptr<TerminalGlyphCache> cached = found->lock()) return cached;
    }
    registry->removeIf([](SharedCacheMap::iterator it) { return it->expired(); });
    std::weak_ptr<SharedCacheMap> weakRegistry = registry;
    std::shared_ptr<TerminalGlyphCache> created(new TerminalGlyphCache, [weakRegistry, key](TerminalGlyphCache *cache) {
        delete cache;
        if (const std::shared_ptr<SharedCacheMap> map = weakRegistry.lock()) {
            const auto it = map->find(key);
            if (it != map->end() && it->expired()) map->erase(it);
        }
    });
    created->setFonts(fonts);
    registry->insert(key, created);
    return created;
}

void TerminalGlyphCache::setFonts(const TerminalFontSet &fonts)
{
    if (m_rasterizer && m_fonts.baseFont() == fonts.baseFont()
        && nearlyEqual(m_fonts.devicePixelRatio(), fonts.devicePixelRatio())
        && nearlyEqual(m_fonts.cellWidth(), fonts.cellWidth()) && nearlyEqual(m_fonts.cellHeight(), fonts.cellHeight())
        && nearlyEqual(m_fonts.baseline(), fonts.baseline())) {
        return;
    }
    m_fonts = fonts;
    m_rasterizer.emplace(fonts);
    m_atlas = std::make_shared<GlyphAtlas>(kFirstMask, kFirstColor);
    for (auto &row : m_ascii) {
        for (AsciiEntry &slot : row) slot = {};
    }
    m_codepoints.clear();
    m_glyphs.clear();
    m_chrome.clear();
    m_fontTable.clear();
    m_fontTable.reserve(TerminalFontSet::kStyleVariantCount);
    for (int variant = 0; variant < TerminalFontSet::kStyleVariantCount; ++variant) {
        m_fontTable.push_back(m_fonts.styleFont(variant));
    }
    m_lastFont = -1;
    const qreal dpr = m_fonts.devicePixelRatio();
    m_singleColumnWidthPx = m_rasterizer->deviceWidth(TerminalGlyphGeometry::snap(m_fonts.cellWidth(), dpr));
    m_doubleColumnWidthPx = m_rasterizer->deviceWidth(TerminalGlyphGeometry::snap(2.0 * m_fonts.cellWidth(), dpr));
}

int TerminalGlyphCache::fontIndex(const QFont &font)
{
    if (m_lastFont >= 0 && m_fontTable.at(m_lastFont) == font) return m_lastFont;
    for (int index = 0; index < m_fontTable.size(); ++index) {
        if (m_fontTable.at(index) == font) return m_lastFont = index;
    }
    m_fontTable.push_back(font);
    return m_lastFont = int(m_fontTable.size() - 1);
}

TerminalGlyphCache::GlyphKey TerminalGlyphCache::keyFor(const TerminalGlyphCell &cell)
{
    const int font = cell.styleVariant >= 0 && cell.styleVariant < TerminalFontSet::kStyleVariantCount
        ? cell.styleVariant
        : fontIndex(cell.font);
    return {cell.text, font, m_rasterizer->deviceWidth(cell)};
}

void TerminalGlyphCache::preload(const QVector<Line> &lines, const QVector<qsizetype> &batchRows)
{
    struct Miss {
        enum class Kind : quint8 { Ascii, Codepoint, Text };
        Kind kind = Kind::Ascii;
        char32_t cp = 0;
        int styleVariant = 0;
        int widthPx = 0;
        int columns = 1;
        GlyphKey textKey;
        TerminalGlyphCell textCell;
        TerminalGlyphRasterizer::PreparedGlyph prepared;
    };

    std::vector<Miss> misses;
    std::array<std::array<bool, kAsciiCacheSize>, TerminalFontSet::kStyleVariantCount> seenAscii{};
    QSet<CodepointKey> seenCodepoints;
    QSet<GlyphKey> seenText;

    const qreal cellWidth = m_fonts.cellWidth();
    const qreal cellHeight = m_fonts.cellHeight();
    const qreal dpr = m_fonts.devicePixelRatio();

    for (const qsizetype rowIndex : batchRows) {
        const Line &line = lines.at(rowIndex);
        for (int column = 0; column < line.cells.size(); ++column) {
            const Cell &cell = line.cells.at(column);
            if (cell.continuation() || cell.isEmptyText() || cell.style.conceal()) continue;
            const int variant = TerminalFontSet::styleVariantIndex(cell.style);
            const int span = std::max(1, cell.width());

            if (cell.isSingleCodepoint()) {
                const char32_t cp = cell.codepoint();
                if (cp >= kPrintableAsciiFirst && cp <= kPrintableAsciiLast && span == 1) {
                    if (m_ascii[size_t(variant)][size_t(cp)].valid || seenAscii[size_t(variant)][size_t(cp)]) continue;
                    seenAscii[size_t(variant)][size_t(cp)] = true;
                    Miss miss;
                    miss.kind = Miss::Kind::Ascii;
                    miss.cp = cp;
                    miss.styleVariant = variant;
                    miss.widthPx = m_singleColumnWidthPx;
                    miss.columns = 1;
                    misses.push_back(std::move(miss));
                    continue;
                }
                if (isCustomChromeCodepoint(cp)) continue;
                const int widthPx = span == 1 ? m_singleColumnWidthPx
                    : span == 2               ? m_doubleColumnWidthPx
                                : m_rasterizer->deviceWidth(TerminalGlyphGeometry::snap(span * cellWidth, dpr));
                const CodepointKey key{cp, variant, widthPx};
                if (m_codepoints.contains(key) || seenCodepoints.contains(key)) continue;
                seenCodepoints.insert(key);
                Miss miss;
                miss.kind = Miss::Kind::Codepoint;
                miss.cp = cp;
                miss.styleVariant = variant;
                miss.widthPx = widthPx;
                miss.columns = span;
                misses.push_back(std::move(miss));
                continue;
            }

            const QString cellText = line.cellText(column);
            if (TerminalBoxDrawing::supports(cellText) || TerminalBlockElements::supports(cellText)
                || TerminalBraille::supports(cellText)) {
                continue;
            }
            const qreal spanWidth = TerminalGlyphGeometry::snap(span * cellWidth, dpr);
            TerminalGlyphCell glyphCell{TerminalFontSet::drawableText(cellText), m_fonts.styleFont(variant),
                                        QRectF(0, 0, spanWidth, cellHeight), span, variant};
            GlyphKey key = keyFor(glyphCell);
            if (m_glyphs.contains(key) || seenText.contains(key)) continue;
            seenText.insert(key);
            Miss miss;
            miss.kind = Miss::Kind::Text;
            miss.textKey = std::move(key);
            miss.textCell = std::move(glyphCell);
            misses.push_back(std::move(miss));
        }
    }

    if (qsizetype(misses.size()) < kGlyphsPerHelper * 2) return;

    std::vector<size_t> sdfJobs;
    sdfJobs.reserve(misses.size());
    for (size_t index = 0; index < misses.size(); ++index) {
        Miss &miss = misses[index];
        miss.prepared = miss.kind == Miss::Kind::Text
            ? m_rasterizer->prepareText(miss.textCell)
            : m_rasterizer->prepareCodepoint(miss.cp, miss.styleVariant, miss.widthPx, miss.columns);
        if (miss.prepared.outline.isValid()) {
            sdfJobs.push_back(index);
        }
    }
    rasterizePreparedOutlines(misses, sdfJobs);

    for (Miss &miss : misses) {
        Entry entry = place(std::move(miss.prepared.raster));
        entry.lastUse = ++m_clock;
        if (miss.kind == Miss::Kind::Ascii) {
            m_ascii[size_t(miss.styleVariant)][size_t(miss.cp)] = {true, std::move(entry)};
        } else if (miss.kind == Miss::Kind::Codepoint) {
            m_codepoints.insert({miss.cp, miss.styleVariant, miss.widthPx}, std::move(entry));
        } else {
            m_glyphs.insert(miss.textKey, std::move(entry));
        }
    }
}

void TerminalGlyphCache::load(const QVector<TerminalGlyphCell> &cells)
{
    struct Miss {
        GlyphKey key;
        const TerminalGlyphCell *cell = nullptr;
        TerminalGlyphRasterizer::PreparedGlyph prepared;
    };
    std::vector<Miss> misses;
    QSet<GlyphKey> seen;
    for (const TerminalGlyphCell &cell : cells) {
        GlyphKey key = keyFor(cell);
        if (m_glyphs.contains(key) || seen.contains(key)) continue;
        seen.insert(key);
        misses.push_back({std::move(key), &cell, {}});
    }
    if (qsizetype(misses.size()) < kGlyphsPerHelper * 2) return;

    std::vector<size_t> sdfJobs;
    sdfJobs.reserve(misses.size());
    for (size_t index = 0; index < misses.size(); ++index) {
        misses[index].prepared = m_rasterizer->prepareText(*misses[index].cell);
        if (misses[index].prepared.outline.isValid()) {
            sdfJobs.push_back(index);
        }
    }
    rasterizePreparedOutlines(misses, sdfJobs);

    for (Miss &miss : misses) {
        Entry entry = place(std::move(miss.prepared.raster));
        entry.lastUse = ++m_clock;
        m_glyphs.insert(miss.key, entry);
    }
}

const span::graphics::GlyphMetrics &TerminalGlyphCache::asciiGlyph(char32_t cp, int styleVariant)
{
    if (cp >= char32_t(kAsciiCacheSize)) return codepointGlyph(cp, styleVariant, QRectF(), 1);
    const int variant = std::clamp(styleVariant, 0, TerminalFontSet::kStyleVariantCount - 1);
    AsciiEntry &slot = m_ascii[size_t(variant)][size_t(cp)];
    if (!slot.valid) {
        slot.entry = place(m_rasterizer->codepoint(cp, variant, m_singleColumnWidthPx, 1));
        slot.valid = true;
    }
    slot.entry.lastUse = ++m_clock;
    return slot.entry.glyph;
}

const span::graphics::GlyphMetrics &TerminalGlyphCache::codepointGlyph(char32_t cp, int styleVariant,
                                                                       const QRectF &cell, int columns)
{
    const int variant = std::clamp(styleVariant, 0, TerminalFontSet::kStyleVariantCount - 1);
    const int widthPx = columns == 1 ? m_singleColumnWidthPx
        : columns == 2               ? m_doubleColumnWidthPx
                                     : m_rasterizer->deviceWidth(cell.width());
    const CodepointKey key{cp, variant, widthPx};
    auto found = m_codepoints.find(key);
    if (found == m_codepoints.end()) {
        found = m_codepoints.insert(key, place(m_rasterizer->codepoint(cp, variant, widthPx, columns)));
    }
    found->lastUse = ++m_clock;
    return found->glyph;
}

const span::graphics::GlyphMetrics &TerminalGlyphCache::glyph(const TerminalGlyphCell &cell)
{
    const GlyphKey key = keyFor(cell);
    auto found = m_glyphs.find(key);
    if (found == m_glyphs.end()) found = m_glyphs.insert(key, place(m_rasterizer->text(cell)));
    found->lastUse = ++m_clock;
    return found->glyph;
}

const span::graphics::GlyphMetrics &TerminalGlyphCache::chrome(const TerminalCustomGlyph &glyph)
{
    const std::pair<QString, int> key{glyph.text, int(std::lround(glyph.cell.width() * m_fonts.devicePixelRatio()))};
    auto found = m_chrome.find(key);
    if (found == m_chrome.end()) found = m_chrome.insert(key, place(m_rasterizer->chrome(glyph)));
    found->lastUse = ++m_clock;
    return found->glyph;
}

TerminalGlyphCache::Entry TerminalGlyphCache::place(span::graphics::GlyphRaster raster)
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

void TerminalGlyphCache::replaceAtlas(Page full)
{
    const std::shared_ptr<const GlyphAtlas> old = m_atlas;
    const auto grown = [&](Page page, int largest) {
        const int size = old->size(page);
        return page == full ? std::min(largest, size * 2) : size;
    };
    m_atlas = std::make_shared<GlyphAtlas>(grown(Page::Mask, kLargestMask), grown(Page::Color, kLargestColor));

    std::vector<Entry *> placed;
    for (auto &row : m_ascii) {
        for (AsciiEntry &slot : row) {
            if (slot.valid && !slot.entry.slot.isNull()) placed.push_back(&slot.entry);
        }
    }
    for (Entry &entry : m_codepoints) {
        if (!entry.slot.isNull()) placed.push_back(&entry);
    }
    for (Entry &entry : m_glyphs) {
        if (!entry.slot.isNull()) placed.push_back(&entry);
    }
    for (Entry &entry : m_chrome) {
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
        const std::optional<QPoint> position = m_atlas->insert(page, old->copy(page, entry->slot));
        if (!position) {
            entry->lastUse = 0;
            continue;
        }
        entry->glyph.texels.translate(*position - entry->slot.topLeft());
        entry->slot.moveTopLeft(*position);
    }
    for (auto &row : m_ascii) {
        for (AsciiEntry &slot : row) {
            if (slot.valid && slot.entry.lastUse == 0) slot = {};
        }
    }
    m_codepoints.removeIf([](QHash<CodepointKey, Entry>::iterator it) { return it->lastUse == 0; });
    m_glyphs.removeIf([](QHash<GlyphKey, Entry>::iterator it) { return it->lastUse == 0; });
    m_chrome.removeIf([](QHash<std::pair<QString, int>, Entry>::iterator it) { return it->lastUse == 0; });
}

} // namespace span::terminal
