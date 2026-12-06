#pragma once

#include "documents/markdown_network_policy.h"

#include <QHash>
#include <QHostAddress>
#include <QImage>
#include <QList>
#include <QNetworkAccessManager>
#include <QQueue>
#include <QSet>
#include <QUrl>

#include <atomic>
#include <functional>
#include <memory>

class MarkdownRemoteImageLoader final : public QObject {
    Q_OBJECT

public:
    struct NetworkPolicy {
        std::function<bool(const QUrl &)> urlAllowed = MarkdownNetworkPolicy::isUrlAllowed;
        std::function<bool(const QHostAddress &)> addressAllowed =
            MarkdownNetworkPolicy::isPublicAddress;
    };

    explicit MarkdownRemoteImageLoader(QObject *parent = nullptr);
    ~MarkdownRemoteImageLoader() override;

    void setNetworkPolicyForTesting(NetworkPolicy policy);
    void setMaximumCachedImagesForTesting(qsizetype count);

    int pendingCount() const;
    int totalCount() const;
    int failedCount() const;
    void request(const QSet<QUrl> &urls);
    void cancel();

signals:
    void imageReady(const QUrl &url, const QImage &image);
    void imageEvicted(const QUrl &url);
    void progressChanged();
    void cancelled();

private:
    void pump();
    void resolve(const QUrl &originalUrl, const QUrl &requestUrl,
                 int redirectCount, quint64 generation);
    void startRequest(const QUrl &originalUrl, const QUrl &requestUrl,
                      int redirectCount, const QHostAddress &pinnedAddress,
                      quint64 generation);
    void finish(const QUrl &url, const QImage &image, quint64 generation);
    void cache(const QUrl &url, const QImage &image);
    void touch(const QUrl &url);
    bool failedRetryBlocked(const QUrl &url) const;
    void markFailed(const QUrl &url, bool permanent);

    NetworkPolicy m_policy;
    QNetworkAccessManager m_network;
    QSet<QUrl> m_pending;
    QSet<QUrl> m_inFlight;
    QSet<QUrl> m_failed;
    QHash<QUrl, qint64> m_failedAt;
    QSet<QUrl> m_current;
    QQueue<QUrl> m_queue;
    QHash<QUrl, QImage> m_cache;
    QList<QUrl> m_cacheOrder;
    qint64 m_cacheBytes = 0;
    qsizetype m_maximumCachedImages;
    int m_activeRequests = 0;
    quint64 m_generation = 0;
    std::shared_ptr<std::atomic<quint64>> m_liveGeneration;
};
