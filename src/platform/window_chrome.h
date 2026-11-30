#pragma once

#include <QAbstractNativeEventFilter>
#include <QObject>
#include <QPointer>
#include <QRect>
#include <QRectF>
#include <QVector>

#include <memory>

class QQuickItem;
class QQuickWindow;
class QWindow;

class WindowChrome final : public QObject, public QAbstractNativeEventFilter {
    Q_OBJECT
    Q_PROPERTY(bool maximized READ maximized NOTIFY maximizedChanged FINAL)
    Q_PROPERTY(bool systemCaptionButtons READ systemCaptionButtons CONSTANT FINAL)
    Q_PROPERTY(QRectF captionButtonsRect READ captionButtonsRect NOTIFY captionButtonsRectChanged FINAL)

public:
    explicit WindowChrome(QObject *parent = nullptr);
    ~WindowChrome() override;

    // Call after the QML window exists and before show().
    void attach(QQuickWindow *window);
    void observeTransitions(QQuickWindow *window);

    QRect normalGeometry() const;

    bool maximized() const;
    bool effectivelyMaximized() const;

    bool systemCaptionButtons() const;
    QRectF captionButtonsRect() const { return m_captionButtonsRect; }

    static bool nativeMoveOrResizeHeld(const QWindow *window);

    Q_INVOKABLE void minimize();
    Q_INVOKABLE void toggleMaximize();
    Q_INVOKABLE void requestClose();
    Q_INVOKABLE void setDarkFrame(bool dark);
    Q_INVOKABLE void setTitleBarHeight(int logicalHeight);

    Q_INVOKABLE void addInteractiveItem(QQuickItem *item);

    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) override;

signals:
    void maximizedChanged();
    void captionButtonsRectChanged();
    void interactiveResizeStarted();
    void interactiveResizeEnded();
    // Uses WM_SIZE codes on all platforms: 0 restored, 1 minimized, 2 maximized.
    void nativeWindowStateChanged(int nativeState);
    void devicePixelRatioChanged();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void setMaximized(bool value);
    void setCaptionButtonsRect(const QRectF &rect)
    {
        if (m_captionButtonsRect != rect) {
            m_captionButtonsRect = rect;
            emit captionButtonsRectChanged();
        }
    }
    void syncMaximizedFromNative();
    void trackNormalGeometry();

    QPointer<QQuickWindow> m_window;
    QVector<QPointer<QQuickItem>> m_interactiveItems;
    QRect m_normalGeometry;
    QRectF m_captionButtonsRect;
    int m_titleBarHeight = 48;
    bool m_maximized = false;
    bool m_transitionFactsOnly = false;
    struct Native;
    std::unique_ptr<Native> m_native;
};
