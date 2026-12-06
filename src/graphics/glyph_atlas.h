#pragma once

#include <QImage>
#include <QMutex>
#include <QPoint>
#include <QPointF>
#include <QRect>
#include <QVector>

#include <atomic>
#include <optional>

namespace span::graphics {

class GlyphAtlas final {
public:
    enum class Page { Mask, Color };

    struct Upload {
        QPoint position;
        QImage image;
    };

    GlyphAtlas(int maskSize, int colorSize);

    int size(Page page) const { return sheet(page).size; }
    quint64 revision(Page page) const noexcept { return sheet(page).revision.load(std::memory_order_acquire); }
    static QPointF solidTexel() { return {1.5, 1.5}; }

    std::optional<QPoint> insert(Page page, const QImage &image);
    std::optional<QPoint> copyFrom(const GlyphAtlas &source, Page page, const QRect &sourceRect);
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
        std::atomic<quint64> revision{0};
        QVector<Placed> log;
        int cleared = 0;
        int shelfX = 0;
        int shelfY = 0;
        int shelfHeight = 0;
    };

    static std::optional<QPoint> allocateSlot(Sheet &target, int width, int height);
    static void ensureImage(Sheet &target, Page page);
    static void commitPixels(Sheet &target, QPoint position, const uchar *srcBits, qsizetype srcStride, int width,
                             int height);

    const Sheet &sheet(Page page) const { return m_sheets[page == Page::Color ? 1 : 0]; }
    Sheet &sheet(Page page) { return m_sheets[page == Page::Color ? 1 : 0]; }

    mutable QMutex m_mutex;
    Sheet m_sheets[2];
};

} // namespace span::graphics
