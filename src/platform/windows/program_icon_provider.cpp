#include "platform/program_icon_provider.h"

#include <QCache>
#include <QDir>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QPair>
#include <QUrl>

#include <windows.h>

namespace {

constexpr int kMinEdge = 16;
constexpr int kMaxEdge = 256;
constexpr int kIconCacheCapacity = 64;

using IconCacheKey = QPair<QString, int>;

struct IconCache {
    QMutex mutex;
    QCache<IconCacheKey, QImage> entries{kIconCacheCapacity};
};

IconCache &iconCache()
{
    static IconCache cache;
    return cache;
}

} // namespace

ProgramIconProvider::ProgramIconProvider() : QQuickImageProvider(QQuickImageProvider::Image) {}

QImage ProgramIconProvider::requestImage(const QString &id, QSize *size,
                                         const QSize &requestedSize)
{
    const QString decoded = QUrl::fromPercentEncoding(id.toUtf8());
    const QString path = QDir::toNativeSeparators(decoded);
    const int edge = qBound(kMinEdge, qMax(requestedSize.width(), requestedSize.height()), kMaxEdge);
    QImage image;
    if (!path.isEmpty()) {
        const IconCacheKey key(QDir::cleanPath(decoded).toCaseFolded(), edge);
        IconCache &cache = iconCache();
        {
            QMutexLocker lock(&cache.mutex);
            if (const QImage *cached = cache.entries.object(key)) {
                image = *cached;
                if (size) {
                    *size = image.size();
                }
                return image;
            }
        }
        HICON icon = nullptr;
        if (PrivateExtractIconsW(reinterpret_cast<LPCWSTR>(path.utf16()), 0, edge, edge, &icon, nullptr, 1, 0) == 1
            && icon) {
            image = QImage::fromHICON(icon);
            DestroyIcon(icon);
        }
        if (!image.isNull() || QFileInfo(path).isFile()) {
            QMutexLocker lock(&cache.mutex);
            cache.entries.insert(key, new QImage(image));
        }
    }
    if (size) {
        *size = image.size();
    }
    return image;
}
