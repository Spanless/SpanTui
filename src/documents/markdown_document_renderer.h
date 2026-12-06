#pragma once

#include "documents/markdown_gfm_adapter.h"
#include "documents/markdown_remote_image_loader.h"

#include <QHash>
#include <QImage>
#include <QPointer>
#include <QSet>
#include <QTimer>

class QTextDocument;

class MarkdownDocumentRenderer : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString source READ source WRITE setSource NOTIFY sourceChanged FINAL)
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged FINAL)
    Q_PROPERTY(bool rendering READ rendering NOTIFY renderingChanged FINAL)
    Q_PROPERTY(bool dark READ dark WRITE setDark NOTIFY darkChanged FINAL)
    Q_PROPERTY(qreal maximumImageWidth READ maximumImageWidth WRITE setMaximumImageWidth FINAL)
    Q_PROPERTY(int pendingRemoteImageCount READ pendingRemoteImageCount NOTIFY remoteImageProgressChanged FINAL)
    Q_PROPERTY(int remoteImageTotal READ remoteImageTotal NOTIFY remoteImageProgressChanged FINAL)
    Q_PROPERTY(int remoteImageFailedCount READ remoteImageFailedCount NOTIFY remoteImageProgressChanged FINAL)
    Q_PROPERTY(int remoteImageCount READ remoteImageCount NOTIFY remoteImagesChanged FINAL)
    Q_PROPERTY(bool remoteImagesAllowed READ remoteImagesAllowed NOTIFY remoteImagesChanged FINAL)

public:
    explicit MarkdownDocumentRenderer(QObject *parent = nullptr);

    QString source() const;
    void setSource(const QString &source);
    bool active() const;
    void setActive(bool active);
    bool rendering() const;
    bool dark() const;
    void setDark(bool dark);
    qreal maximumImageWidth() const;
    void setMaximumImageWidth(qreal width);
    int pendingRemoteImageCount() const;
    int remoteImageTotal() const;
    int remoteImageFailedCount() const;
    int remoteImageCount() const;
    bool remoteImagesAllowed() const;

    Q_INVOKABLE void attach(QObject *quickTextDocument);
    Q_INVOKABLE void setDocumentFont(const QFont &font);
    Q_INVOKABLE int anchorPosition(const QString &href) const;
    Q_INVOKABLE void allowRemoteImages();

    void attachDocument(QTextDocument *document);
    void setNetworkPolicyForTesting(MarkdownRemoteImageLoader::NetworkPolicy policy);

signals:
    void sourceChanged();
    void activeChanged();
    void renderingChanged();
    void renderingStarted();
    void renderingFinished();
    void renderingCancelled();
    void darkChanged();
    void remoteImageProgressChanged();
    void remoteImageCancelled();
    void remoteImagesChanged();

private:
    void rebuild();
    void renderAttachedDocument();
    void scheduleDecorations();
    void scheduleContentsDirty();
    void flushContentsDirty();
    void applyDecorations();
    void resetRemoteImages();
    void cancelRemoteImages();

    QString m_source;
    QString m_renderedMarkdown;
    bool m_active = true;
    bool m_rendering = false;
    quint64 m_renderGeneration = 0;
    bool m_dark = true;
    qreal m_maximumImageWidth = 0;
    QSet<int> m_centeredBlocks;
    QHash<QString, qreal> m_imageWidths;
    QPointer<QTextDocument> m_document;
    MarkdownRemoteImageLoader m_imageLoader;
    QSet<QUrl> m_remoteImageUrls;
    bool m_remoteImagesAllowed = false;
    bool m_remoteImagesNeedRequest = false;
    QTimer m_rebuildTimer;
    QTimer m_decorationsTimer;
    QTimer m_dirtyTimer;
    bool m_pendingContentsDirty = false;
    bool m_hasImages = false;
    bool m_hasCenterBlocks = false;
    bool m_applyingDecorations = false;
    QMetaObject::Connection m_contentsConnection;
};
