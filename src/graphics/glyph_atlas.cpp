#include "graphics/glyph_atlas.h"

#include <QMutexLocker>
#include <QVarLengthArray>

#include <algorithm>
#include <cstring>
#include <functional>

namespace span::graphics {

namespace {

constexpr int kSolidBlock = 3;
constexpr qsizetype kLogLimit = 4096;
constexpr int kMaxHorizontalCoalesceGap = 8;
constexpr qint64 kCoalesceAreaNumerator = 5;
constexpr qint64 kCoalesceAreaDenominator = 4;

} // namespace

GlyphAtlas::GlyphAtlas(int maskSize, int colorSize)
{
    Sheet &mask = sheet(Page::Mask);
    mask.size = maskSize;
    mask.image = QImage(maskSize, maskSize, QImage::Format_Alpha8);
    mask.cleared = std::min(maskSize, kSolidBlock + 1);
    uchar *bits = mask.image.bits();
    const qsizetype stride = mask.image.bytesPerLine();
    for (int y = 0; y < mask.cleared; ++y) {
        uchar *line = bits + qsizetype(y) * stride;
        std::memset(line, 0, size_t(stride));
        if (y < kSolidBlock) std::memset(line, 0xff, size_t(std::min(kSolidBlock, maskSize)));
    }
    mask.shelfX = kSolidBlock + 1;
    mask.shelfHeight = kSolidBlock + 1;
    mask.revision.store(1, std::memory_order_relaxed);

    Sheet &color = sheet(Page::Color);
    color.size = colorSize;
    color.revision.store(0, std::memory_order_relaxed);
}

std::optional<QPoint> GlyphAtlas::allocateSlot(Sheet &target, int width, int height)
{
    if (width <= 0 || height <= 0 || width + 1 > target.size || height + 1 > target.size) return std::nullopt;
    int shelfX = target.shelfX;
    int shelfY = target.shelfY;
    int shelfHeight = target.shelfHeight;
    if (shelfX + width + 1 > target.size) {
        shelfY += shelfHeight;
        shelfX = 0;
        shelfHeight = 0;
    }
    if (shelfY + height + 1 > target.size) return std::nullopt;
    const QPoint position(shelfX, shelfY);
    // 1px transparent gutter prevents bilinear bleed between neighbors.
    target.shelfX = shelfX + width + 1;
    target.shelfY = shelfY;
    target.shelfHeight = std::max(shelfHeight, height + 1);
    return position;
}

void GlyphAtlas::ensureImage(Sheet &target, Page page)
{
    if (!target.image.isNull()) return;
    target.image = QImage(target.size, target.size,
                          page == Page::Color ? QImage::Format_RGBA8888_Premultiplied : QImage::Format_Alpha8);
}

void GlyphAtlas::commitPixels(Sheet &target, QPoint position, const uchar *srcBits, qsizetype srcStride, int width,
                              int height)
{
    const int left = std::max(0, position.x() - 1);
    const int top = std::max(0, position.y() - 1);
    const QRect placed(QPoint(left, top), QPoint(position.x() + width, position.y() + height));
    uchar *dstBits = target.image.bits();
    const qsizetype dstStride = target.image.bytesPerLine();
    for (; target.cleared <= placed.bottom(); ++target.cleared) {
        std::memset(dstBits + qsizetype(target.cleared) * dstStride, 0, size_t(dstStride));
    }
    const int depth = target.image.depth() / 8;
    const size_t rowBytes = size_t(width) * depth;
    for (int y = 0; y < height; ++y) {
        std::memcpy(dstBits + qsizetype(position.y() + y) * dstStride + qsizetype(position.x()) * depth,
                    srcBits + qsizetype(y) * srcStride, rowBytes);
    }
    const quint64 nextRevision = target.revision.load(std::memory_order_relaxed) + 1;
    target.log.push_back({nextRevision, placed});
    if (target.log.size() > kLogLimit) target.log.remove(0, kLogLimit / 2);
    target.revision.store(nextRevision, std::memory_order_release);
}

std::optional<QPoint> GlyphAtlas::insert(Page page, const QImage &image)
{
    Q_ASSERT(image.depth() == (page == Page::Color ? 32 : 8));
    const int width = image.width();
    const int height = image.height();
    Sheet &target = sheet(page);
    if (width <= 0 || height <= 0 || width + 1 > target.size || height + 1 > target.size) return std::nullopt;

    QMutexLocker lock(&m_mutex);
    const std::optional<QPoint> position = allocateSlot(target, width, height);
    if (!position) return std::nullopt;
    ensureImage(target, page);
    commitPixels(target, *position, image.constBits(), image.bytesPerLine(), width, height);
    return position;
}

std::optional<QPoint> GlyphAtlas::copyFrom(const GlyphAtlas &source, Page page, const QRect &sourceRect)
{
    const int width = sourceRect.width();
    const int height = sourceRect.height();
    Sheet &target = sheet(page);
    if (width <= 0 || height <= 0 || width + 1 > target.size || height + 1 > target.size) return std::nullopt;
    if (&source == this) {
        const QImage snapshot = copy(page, sourceRect);
        return snapshot.isNull() ? std::nullopt : insert(page, snapshot);
    }

    const bool thisFirst = std::less<const GlyphAtlas *>{}(this, &source);
    QMutexLocker lockFirst(thisFirst ? &m_mutex : &source.m_mutex);
    QMutexLocker lockSecond(thisFirst ? &source.m_mutex : &m_mutex);

    const Sheet &src = source.sheet(page);
    if (src.image.isNull() || !src.image.rect().contains(sourceRect)) return std::nullopt;
    const std::optional<QPoint> position = allocateSlot(target, width, height);
    if (!position) return std::nullopt;
    ensureImage(target, page);
    const int depth = src.image.depth() / 8;
    const qsizetype srcStride = src.image.bytesPerLine();
    const uchar *srcOrigin =
        src.image.constBits() + qsizetype(sourceRect.top()) * srcStride + qsizetype(sourceRect.left()) * depth;
    commitPixels(target, *position, srcOrigin, srcStride, width, height);
    return position;
}

QImage GlyphAtlas::copy(Page page, const QRect &rect) const
{
    QMutexLocker lock(&m_mutex);
    const Sheet &source = sheet(page);
    if (source.image.isNull()) return {};
    return source.image.copy(rect);
}

qreal GlyphAtlas::usage(Page page) const
{
    QMutexLocker lock(&m_mutex);
    const Sheet &target = sheet(page);
    return target.size > 0 ? qreal(target.shelfY + target.shelfHeight) / target.size : 0.0;
}

QVector<GlyphAtlas::Upload> GlyphAtlas::takeUploads(Page page, quint64 &revision) const
{
    const Sheet &source = sheet(page);
    if (revision >= source.revision.load(std::memory_order_acquire)) return {};

    QMutexLocker lock(&m_mutex);
    const quint64 current = source.revision.load(std::memory_order_relaxed);
    if (revision >= current) return {};

    QVector<Upload> uploads;
    if (source.image.isNull()) {
        revision = current;
        return uploads;
    }
    if (revision == 0 || source.log.isEmpty() || source.log.constFirst().revision > revision + 1) {
        if (source.cleared > 0) uploads.push_back({QPoint(), source.image.copy(0, 0, source.size, source.cleared)});
    } else {
        const auto first = std::upper_bound(
            source.log.cbegin(), source.log.cend(), revision,
            [](quint64 targetRevision, const Placed &entry) { return targetRevision < entry.revision; });
        QVarLengthArray<QRect, 16> strips;
        for (auto it = first; it != source.log.cend(); ++it) {
            const QRect &rect = it->rect;
            if (!strips.isEmpty() && rect.top() == strips.back().top() && rect.left() >= strips.back().left()
                && rect.left() <= strips.back().right() + 1 + kMaxHorizontalCoalesceGap) {
                strips.back() = strips.back().united(rect);
            } else {
                strips.push_back(rect);
            }
        }
        QVarLengthArray<QRect, 16> merged;
        for (const QRect &strip : strips) {
            if (!merged.isEmpty()) {
                const QRect combined = merged.back().united(strip);
                const qint64 prevArea = qint64(merged.back().width()) * merged.back().height();
                const qint64 stripArea = qint64(strip.width()) * strip.height();
                const qint64 combinedArea = qint64(combined.width()) * combined.height();
                if (combinedArea * kCoalesceAreaDenominator <= (prevArea + stripArea) * kCoalesceAreaNumerator) {
                    merged.back() = combined;
                    continue;
                }
            }
            merged.push_back(strip);
        }
        uploads.reserve(merged.size());
        for (const QRect &rect : merged) {
            uploads.push_back({rect.topLeft(), source.image.copy(rect)});
        }
    }
    revision = current;
    return uploads;
}

} // namespace span::graphics
