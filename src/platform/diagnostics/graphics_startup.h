#pragma once

#include <QObject>
#include <QPointer>
#include <QString>

class QQuickWindow;

namespace span::platform::diagnostics {

// Call before the first QQuickWindow exists (requests Direct3D WARP).
void preferSoftwareRendering();

void configurePipelineCache(QQuickWindow *window, const QString &cacheFile, bool save);

struct RendererFacts {
    QString api;
    QString device;
    bool software = false;
};

class GraphicsStartupWatch final : public QObject {
    Q_OBJECT

public:
    explicit GraphicsStartupWatch(QString markerPath, QObject *parent = nullptr);
    ~GraphicsStartupWatch() override;

    bool previousStartInterrupted() const;
    void begin();
    void watch(QQuickWindow *window, bool softwarePreferred);

    RendererFacts renderer() const { return m_renderer; }

signals:
    void rendererReady();

private:
    void finish();

    QString m_markerPath;
    bool m_markerWritten = false;
    bool m_ready = false;
    bool m_failed = false;
    QPointer<QQuickWindow> m_window;
    RendererFacts m_renderer;
};

} // namespace span::platform::diagnostics
