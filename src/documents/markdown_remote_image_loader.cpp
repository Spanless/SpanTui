#include "documents/markdown_remote_image_loader.h"

#include <QBuffer>
#include <QDateTime>
#include <QFutureWatcher>
#include <QHostInfo>
#include <QImageReader>
#include <QNetworkReply>
#include <QSharedPointer>
#include <QtConcurrent>

#include <algorithm>
#include <limits>
#include <utility>

namespace {
constexpr qint64 kMaximumRemoteImageBytes = 10 * 1024 * 1024;
constexpr qint64 kMaximumDecodedImageBytes = 64 * 1024 * 1024;
constexpr qint64 kMaximumImageCacheBytes = 64 * 1024 * 1024;
constexpr qsizetype kMaximumCachedImages = 32;
constexpr int kMaximumImageDimension = 8192;
constexpr int kMaximumImagePixels = 16 * 1024 * 1024;
constexpr int kMaximumConcurrentImageRequests = 3;
constexpr int kMaximumImageRedirects = 3;
constexpr qint64 kFailureRetryCooldownMs = 30'000;

bool isSvgFormat(const QByteArray &format)
{
    return format.compare("svg", Qt::CaseInsensitive) == 0 || format.compare("svgz", Qt::CaseInsensitive) == 0;
}

bool looksLikeSvgPayload(const QByteArray &bytes)
{
    QBuffer buffer;
    buffer.setData(bytes);
    if (!buffer.open(QIODevice::ReadOnly)) return false;
    QImageReader reader(&buffer);
    reader.setDecideFormatFromContent(true);
    return isSvgFormat(reader.format());
}

QImage decodeImage(const QByteArray &bytes, bool allowSvg)
{
    QBuffer buffer;
    buffer.setData(bytes);
    if (!buffer.open(QIODevice::ReadOnly)) return {};
    QImageReader reader(&buffer);
    reader.setDecideFormatFromContent(true);
    if (!allowSvg && isSvgFormat(reader.format())) return {};
    const QSize size = reader.size();
    if (!size.isValid() || size.width() <= 0 || size.height() <= 0 || size.width() > kMaximumImageDimension
        || size.height() > kMaximumImageDimension || qint64(size.width()) * size.height() > kMaximumImagePixels) {
        return {};
    }
    QImage decoded = reader.read();
    if (decoded.isNull() || qint64(decoded.sizeInBytes()) > kMaximumDecodedImageBytes) return {};
    return decoded;
}
}

MarkdownRemoteImageLoader::MarkdownRemoteImageLoader(QObject *parent)
    : QObject(parent),
      m_network(this),
      m_maximumCachedImages(kMaximumCachedImages),
      m_liveGeneration(std::make_shared<std::atomic<quint64>>(0))
{}

MarkdownRemoteImageLoader::~MarkdownRemoteImageLoader()
{
    m_liveGeneration->store(m_generation + 1, std::memory_order_release);
}

void MarkdownRemoteImageLoader::setNetworkPolicyForTesting(NetworkPolicy policy) {
    m_policy = std::move(policy);
}

void MarkdownRemoteImageLoader::setMaximumCachedImagesForTesting(qsizetype count) {
    m_maximumCachedImages = count;
}

int MarkdownRemoteImageLoader::pendingCount() const { return m_pending.size(); }
int MarkdownRemoteImageLoader::totalCount() const { return m_current.size(); }
int MarkdownRemoteImageLoader::failedCount() const { return m_failed.size(); }

void MarkdownRemoteImageLoader::request(const QSet<QUrl> &urls) {
    const QSet<QUrl> previous = m_current;
    m_current = urls;
    m_failed.intersect(urls);
    for (auto iterator = m_failedAt.begin(); iterator != m_failedAt.end();) {
        if (!urls.contains(iterator.key()))
            iterator = m_failedAt.erase(iterator);
        else
            ++iterator;
    }
    for (auto iterator = m_pending.begin(); iterator != m_pending.end();) {
        if (!urls.contains(*iterator))
            iterator = m_pending.erase(iterator);
        else
            ++iterator;
    }
    for (const QUrl &url : urls) {
        if (m_pending.contains(url))
            continue;
        if (m_inFlight.contains(url)) {
            m_pending.insert(url);
            continue;
        }
        if (m_failed.contains(url)) {
            if (failedRetryBlocked(url))
                continue;
            m_failed.remove(url);
            m_failedAt.remove(url);
        }
        if (m_cache.contains(url)) {
            touch(url);
            if (!previous.contains(url))
                emit imageReady(url, m_cache.value(url));
            continue;
        }
        if (!m_policy.urlAllowed(url)) {
            markFailed(url, true);
            continue;
        }
        m_pending.insert(url);
        m_queue.enqueue(url);
    }
    emit progressChanged();
    pump();
}

void MarkdownRemoteImageLoader::cancel() {
    const bool hadRequests = !m_current.isEmpty() || !m_pending.isEmpty() || !m_inFlight.isEmpty();
    ++m_generation;
    m_liveGeneration->store(m_generation, std::memory_order_release);
    m_current.clear();
    m_queue.clear();
    m_pending.clear();
    m_inFlight.clear();
    m_failed.clear();
    m_failedAt.clear();
    const auto replies = m_network.findChildren<QNetworkReply *>();
    for (QNetworkReply *reply : replies)
        reply->abort();
    if (hadRequests)
        emit cancelled();
    emit progressChanged();
}

void MarkdownRemoteImageLoader::pump() {
    while (m_activeRequests < kMaximumConcurrentImageRequests && !m_queue.isEmpty()) {
        const QUrl url = m_queue.dequeue();
        if (!m_current.contains(url) || !m_pending.contains(url) || m_inFlight.contains(url)) continue;
        m_inFlight.insert(url);
        ++m_activeRequests;
        resolve(url, url, 0, m_generation);
    }
}

void MarkdownRemoteImageLoader::resolve(const QUrl &originalUrl,
                                        const QUrl &requestUrl,
                                        int redirectCount,
                                        quint64 generation) {
    if (generation != m_generation
        || !m_policy.urlAllowed(requestUrl)) {
        finish(originalUrl, {}, generation);
        return;
    }
    QHostAddress literal;
    if (literal.setAddress(requestUrl.host())) {
        if (!m_policy.addressAllowed(literal)) {
            finish(originalUrl, {}, generation);
            return;
        }
        startRequest(originalUrl, requestUrl, redirectCount, literal, generation);
        return;
    }
    QHostInfo::lookupHost(
        requestUrl.host(), this,
        [this, originalUrl, requestUrl, redirectCount,
         generation](const QHostInfo &hostInfo) {
            if (generation != m_generation) {
                finish(originalUrl, {}, generation);
                return;
            }
            if (hostInfo.error() != QHostInfo::NoError || hostInfo.addresses().isEmpty()) {
                finish(originalUrl, {}, generation);
                return;
            }
            QHostAddress pinned;
            for (const QHostAddress &address : hostInfo.addresses()) {
                if (!m_policy.addressAllowed(address)) {
                    finish(originalUrl, {}, generation);
                    return;
                }
                if (pinned.isNull())
                    pinned = address;
            }
            if (pinned.isNull()) {
                finish(originalUrl, {}, generation);
                return;
            }
            // Connect to resolved IP to prevent DNS rebinding to private addresses.
            startRequest(originalUrl, requestUrl, redirectCount, pinned, generation);
        });
}

void MarkdownRemoteImageLoader::startRequest(const QUrl &originalUrl,
                                             const QUrl &requestUrl,
                                             int redirectCount,
                                             const QHostAddress &pinnedAddress,
                                             quint64 generation) {
    if (generation != m_generation) {
        finish(originalUrl, {}, generation);
        return;
    }
    QUrl connectUrl = requestUrl;
    connectUrl.setHost(pinnedAddress.toString());
    QNetworkRequest request(connectUrl);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(15000);
    request.setRawHeader("User-Agent", "SpanTui-MarkdownPreview/1");
    // Preserve original Host/SNI while connecting by pinned IP.
    request.setRawHeader("Host", requestUrl.adjusted(QUrl::RemoveUserInfo).authority(QUrl::FullyEncoded).toUtf8());
    if (requestUrl.scheme() == QStringLiteral("https")) request.setPeerVerifyName(requestUrl.host(QUrl::FullyEncoded));
    QNetworkReply *reply = m_network.get(request);
    auto bytes = QSharedPointer<QByteArray>::create();
    auto rejected = QSharedPointer<bool>::create(false);
    const auto consumeAvailable = [reply, bytes, rejected]() {
        if (*rejected || !reply->isOpen()) return;
        const QByteArray chunk = reply->readAll();
        if (bytes->size() + chunk.size() > kMaximumRemoteImageBytes) {
            *rejected = true;
            bytes->clear();
            reply->abort();
            return;
        }
        bytes->append(chunk);
    };
    connect(reply, &QNetworkReply::metaDataChanged, this,
            [reply, rejected]() {
                const QVariant contentLength =
                    reply->header(QNetworkRequest::ContentLengthHeader);
                if (contentLength.isValid()
                    && contentLength.toLongLong() > kMaximumRemoteImageBytes) {
                    *rejected = true;
                    reply->abort();
                }
            });
    connect(reply, &QIODevice::readyRead, this, consumeAvailable);
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, originalUrl, requestUrl, redirectCount, bytes,
             rejected, consumeAvailable, generation]() {
                consumeAvailable();
                const QVariant redirect =
                    reply->attribute(QNetworkRequest::RedirectionTargetAttribute);
                const QNetworkReply::NetworkError error = reply->error();
                reply->deleteLater();
                if (!*rejected && redirect.isValid()
                    && redirectCount < kMaximumImageRedirects) {
                    const QUrl redirected = requestUrl.resolved(redirect.toUrl());
                    if (requestUrl.scheme() == QStringLiteral("https")
                        && redirected.scheme() != QStringLiteral("https")) {
                        finish(originalUrl, {}, generation);
                        return;
                    }
                    if (!m_policy.urlAllowed(redirected)) {
                        finish(originalUrl, {}, generation);
                        return;
                    }
                    resolve(originalUrl, redirected, redirectCount + 1, generation);
                    return;
                }
                if (generation == m_generation && !*rejected && error == QNetworkReply::NoError && !redirect.isValid()
                    && !bytes->isEmpty()) {
                    QByteArray payload = std::move(*bytes);
                    // QSvgIOHandler invokes QPainter/QFont, which must run on the GUI thread.
                    if (looksLikeSvgPayload(payload)) {
                        finish(originalUrl, decodeImage(payload, true), generation);
                        return;
                    }
                    auto *watcher = new QFutureWatcher<QImage>(this);
                    connect(watcher, &QFutureWatcher<QImage>::finished, this,
                            [this, watcher, originalUrl, generation]() {
                                const QImage image = watcher->result();
                                watcher->deleteLater();
                                finish(originalUrl, image, generation);
                            });
                    const std::shared_ptr<std::atomic<quint64>> liveGeneration = m_liveGeneration;
                    watcher->setFuture(QtConcurrent::run([payload = std::move(payload), liveGeneration, generation]() {
                        if (liveGeneration->load(std::memory_order_acquire) != generation) return QImage{};
                        return decodeImage(payload, false);
                    }));
                    return;
                }
                finish(originalUrl, {}, generation);
            });
}

void MarkdownRemoteImageLoader::finish(const QUrl &url, const QImage &image,
                                       quint64 generation) {
    m_activeRequests = std::max(0, m_activeRequests - 1);
    if (generation != m_generation) {
        pump();
        return;
    }
    m_inFlight.remove(url);
    m_pending.remove(url);
    if (image.isNull()) {
        if (m_current.contains(url)) markFailed(url, false);
    } else {
        cache(url, image);
        if (m_current.contains(url))
            emit imageReady(url, image);
    }
    emit progressChanged();
    pump();
}

void MarkdownRemoteImageLoader::markFailed(const QUrl &url, bool permanent)
{
    m_failed.insert(url);
    m_failedAt.insert(url, permanent ? std::numeric_limits<qint64>::max()
                                     : QDateTime::currentMSecsSinceEpoch());
}

bool MarkdownRemoteImageLoader::failedRetryBlocked(const QUrl &url) const
{
    const qint64 failedAt = m_failedAt.value(url, 0);
    if (failedAt == std::numeric_limits<qint64>::max()) {
        return true;
    }
    return QDateTime::currentMSecsSinceEpoch() - failedAt
        < kFailureRetryCooldownMs;
}

void MarkdownRemoteImageLoader::cache(const QUrl &url, const QImage &image) {
    if (image.isNull() || qint64(image.sizeInBytes()) > kMaximumImageCacheBytes)
        return;
    if (m_cache.contains(url))
        m_cacheBytes -= qint64(m_cache.value(url).sizeInBytes());
    m_cache.insert(url, image);
    m_cacheBytes += qint64(image.sizeInBytes());
    touch(url);
    while ((m_cacheBytes > kMaximumImageCacheBytes
            || m_cacheOrder.size() > m_maximumCachedImages)
           && !m_cacheOrder.isEmpty()) {
        const QUrl evicted = m_cacheOrder.takeFirst();
        const auto iterator = m_cache.find(evicted);
        if (iterator == m_cache.end())
            continue;
        m_cacheBytes -= qint64(iterator.value().sizeInBytes());
        m_cache.erase(iterator);
        emit imageEvicted(evicted);
    }
}

void MarkdownRemoteImageLoader::touch(const QUrl &url) {
    m_cacheOrder.removeAll(url);
    m_cacheOrder.push_back(url);
}
