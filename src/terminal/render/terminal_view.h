#pragma once

#include "terminal/api/terminal_types.h"
#include "terminal/render/terminal_font_set.h"
#include "terminal/render/terminal_frame_preparer.h"
#include "terminal/render/terminal_ime_composition_state.h"
#include "terminal/render/terminal_scroll_model.h"
#include "terminal/render/terminal_viewport_lifecycle.h"
#include "terminal/terminal_constants.h"

#include <QColor>
#include <QElapsedTimer>
#include <QFont>
#include <QHash>
#include <QJsonObject>
#include <QMetaObject>
#include <QQuickItem>
#include <QSet>
#include <QTimer>
#include <QVector>

#include <atomic>
#include <memory>
#include <optional>
#include <QVariantList>
#include <QVariantMap>

class QMimeData;

namespace span::terminal {

class TerminalSession;

class TerminalView : public QQuickItem {
    Q_OBJECT
    // Namespace-qualified so the QML type registrar resolves the type.
    Q_PROPERTY(span::terminal::TerminalSession *session READ session WRITE setSession NOTIFY sessionChanged FINAL)
    Q_PROPERTY(QFont font READ font WRITE setFont NOTIFY fontChanged FINAL)
    Q_PROPERTY(QColor foregroundColor READ foregroundColor WRITE setForegroundColor NOTIFY colorsChanged FINAL)
    Q_PROPERTY(QColor backgroundColor READ backgroundColor WRITE setBackgroundColor NOTIFY colorsChanged FINAL)
    Q_PROPERTY(QColor cursorColor READ cursorColor WRITE setCursorColor NOTIFY colorsChanged FINAL)
    Q_PROPERTY(QColor selectionColor READ selectionColor WRITE setSelectionColor NOTIFY colorsChanged FINAL)
    Q_PROPERTY(QColor searchMatchColor READ searchMatchColor WRITE setSearchMatchColor NOTIFY colorsChanged FINAL)
    Q_PROPERTY(QColor searchCurrentColor READ searchCurrentColor WRITE setSearchCurrentColor NOTIFY colorsChanged FINAL)
    Q_PROPERTY(QVariantList ansiPalette READ ansiPalette WRITE setAnsiPalette NOTIFY colorsChanged FINAL)
    Q_PROPERTY(bool unreadOutput READ unreadOutput NOTIFY unreadOutputChanged FINAL)
    Q_PROPERTY(bool hasSelection READ hasSelection NOTIFY selectionChanged FINAL)
    Q_PROPERTY(qreal scrollOffset READ scrollOffset NOTIFY scrollChanged FINAL)
    Q_PROPERTY(int scrollbackLines READ scrollbackLines NOTIFY scrollChanged FINAL)
    Q_PROPERTY(bool smoothScrolling READ smoothScrolling WRITE setSmoothScrolling NOTIFY smoothScrollingChanged FINAL)
    Q_PROPERTY(qreal cellWidth READ cellWidth NOTIFY metricsChanged FINAL)
    Q_PROPERTY(qreal cellHeight READ cellHeight NOTIFY metricsChanged FINAL)
    Q_PROPERTY(
        int presentationState READ presentationState WRITE setPresentationState NOTIFY presentationStateChanged FINAL)
    Q_PROPERTY(QString cursorStyle READ cursorStyle WRITE setCursorStyle NOTIFY cursorStyleChanged FINAL)
    Q_PROPERTY(
        int maximumFrameRate READ maximumFrameRate WRITE setMaximumFrameRate NOTIFY maximumFrameRateChanged FINAL)
    Q_PROPERTY(bool cursorAnimationEnabled READ cursorAnimationEnabled WRITE setCursorAnimationEnabled NOTIFY
                   cursorAnimationEnabledChanged FINAL)
    Q_PROPERTY(QVariantMap shortcutBindings READ shortcutBindings WRITE setShortcutBindings NOTIFY
                   shortcutBindingsChanged FINAL)
    Q_PROPERTY(QVariantMap applicationBindings READ applicationBindings WRITE setApplicationBindings NOTIFY
                   applicationBindingsChanged FINAL)
    Q_PROPERTY(bool searchActive READ searchActive NOTIFY searchChanged FINAL)
    Q_PROPERTY(int searchMatchCount READ searchMatchCount NOTIFY searchChanged FINAL)
    Q_PROPERTY(int searchCurrentIndex READ searchCurrentIndex NOTIFY searchChanged FINAL)
    Q_PROPERTY(bool searchPending READ searchPending NOTIFY searchChanged FINAL)

public:
    explicit TerminalView(QQuickItem *parent = nullptr);
    ~TerminalView() override;

    TerminalSession *session() const;
    void setSession(TerminalSession *session);
    QFont font() const;
    void setFont(const QFont &font);
    QColor foregroundColor() const;
    void setForegroundColor(const QColor &color);
    QColor backgroundColor() const;
    void setBackgroundColor(const QColor &color);
    QColor cursorColor() const;
    void setCursorColor(const QColor &color);
    QColor selectionColor() const;
    void setSelectionColor(const QColor &color);
    QColor searchMatchColor() const { return m_searchMatchColor; }
    void setSearchMatchColor(const QColor &color);
    QColor searchCurrentColor() const { return m_searchCurrentColor; }
    void setSearchCurrentColor(const QColor &color);
    bool searchActive() const { return !m_searchNeedle.isEmpty(); }
    int searchMatchCount() const;
    int searchCurrentIndex() const;
    bool searchPending() const;
    QVariantList ansiPalette() const;
    void setAnsiPalette(const QVariantList &palette);
    bool unreadOutput() const;
    bool hasSelection() const;
    qreal scrollOffset() const;
    int scrollbackLines() const;
    bool smoothScrolling() const { return m_smoothScrolling; }
    void setSmoothScrolling(bool enabled);
    qreal cellWidth() const;
    qreal cellHeight() const;
    int presentationState() const;
    void setPresentationState(int state);
    QString cursorStyle() const;
    void setCursorStyle(const QString &style);
    int maximumFrameRate() const;
    void setMaximumFrameRate(int framesPerSecond);
    bool cursorAnimationEnabled() const;
    void setCursorAnimationEnabled(bool enabled);
    QVariantMap shortcutBindings() const { return m_shortcutBindings; }
    void setShortcutBindings(const QVariantMap &bindings);
    QVariantMap applicationBindings() const { return m_applicationBindings; }
    void setApplicationBindings(const QVariantMap &bindings);

    Q_INVOKABLE void copySelection();
    Q_INVOKABLE QString selectedText() const;
    Q_INVOKABLE void setSearch(const QString &query);
    Q_INVOKABLE void findNext(bool backwards);
    Q_INVOKABLE void clearSearch();
    Q_INVOKABLE void copyText(const QString &text);
    Q_INVOKABLE void pasteClipboard();
    Q_INVOKABLE void scrollToBottom();
    Q_INVOKABLE void setScrollOffset(qreal offset);
    void revealPrompt(int direction);
    QString linkAtCell(int row, int column) const;
    Q_INVOKABLE void commitViewport();

signals:
    void sessionChanged();
    void fontChanged();
    void colorsChanged();
    void unreadOutputChanged();
    void selectionChanged();
    void scrollChanged();
    void contextMenuRequested(qreal x, qreal y, const QString &link);
    void linkActivated(const QString &link);
    void metricsChanged();
    void presentationStateChanged();
    void cursorStyleChanged();
    void maximumFrameRateChanged();
    void cursorAnimationEnabledChanged();
    void smoothScrollingChanged();
    void shortcutBindingsChanged();
    void applicationBindingsChanged();
    void shortcutActivated(const QString &id);
    void searchChanged();

protected:
    bool event(QEvent *event) override;
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *) override;
    void updatePolish() override;
    void geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) override;
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseUngrabEvent() override;
    void wheelEvent(QWheelEvent *event) override;
    void inputMethodEvent(QInputMethodEvent *event) override;
    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;
    void hoverMoveEvent(QHoverEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    struct GridPoint {
        qint64 row = 0;
        int column = 0;
    };

    struct DrawnRows {
        qint64 firstLine = 0;
        qint64 firstIndex = 0;
        qsizetype count = 0;
        qreal fraction = 0;
        int liveRow = 0;
        int missing = 0;
    };

    void invalidateAll();
    void scheduleFrameUpdate();
    const Frame &frame() const;
    const Line *lineAt(qint64 row) const;
    DrawnRows drawnRows() const;
    DrawnRows rowsFrom(double top) const;
    static QVector<TerminalHighlight> drawnHighlights(const QVector<TerminalHighlight> &highlights,
                                                      const DrawnRows &drawn);
    void syncScroll(const TerminalFrameSnapshot *previous);
    bool adoptFrameViewport();
    void handleScrollMoved();
    void requestCoreScroll();
    void advanceScrollAnimation();
    bool hasBlinkingText() const;
    void publishRenderStyle();
    void requestPreparation();
    void handleFrameReady(quint64 sequence);
    void handleTransportEpochChanged();
    void resetViewportForLiveSession();
    void syncRenderConsumer();
    void updateDirectFrameConsumer(bool enabled);
    bool ownsRenderConsumer() const;
    bool acceptsDrop(const QMimeData *mime) const;
    void refreshViewportMetrics();
    std::optional<Cursor> resolveVisualCursor() const;
    TerminalImeAnchor resolveImeAnchor() const;
    std::optional<Cursor> inputMethodCursor() const;
    QRectF compositionCursorRectangle() const;
    bool reanchorComposition();
    void clearImeComposition(bool resetPlatform);
    void finishImeComposition();
    void updateInputMethodQueries(
        Qt::InputMethodQueries queries = Qt::ImQueryInput
            | Qt::ImInputItemClipRectangle | Qt::ImAbsolutePosition) const;
    GridPoint pointAt(const QPointF &position) const;
    TerminalViewportCell liveCellAt(const QPointF &position) const;
    void clearSelection();
    void cancelSelectionGesture();
    void sendSelectionEvent(TerminalSelectionEvent::Kind kind, QMouseEvent *event);
    bool useLocalMouse(const QInputEvent *event) const;
    void forwardMouse(QMouseEvent *event, bool pressed);
    QString linkAt(const GridPoint &point) const;
    void updateCursorAnimation();
    bool resetCursorAnimation();
    void noteCursorHoldRestart();
    bool handleShortcut(QKeyEvent *event);
    const TerminalSearchStatus *searchStatus() const;
    CursorShape defaultCursorShape() const;
    void sampleContentFrameRate();
    void startFrameRateSampling();
    void syncFrameRateSampling();
    void resetContentFrameRate();
    TerminalSession *m_session = nullptr;
    quint64 m_renderConsumerToken = 0;
    QFont m_font;
    QColor m_foreground = QColor(QStringLiteral("#202020"));
    QColor m_background = Qt::transparent;
    QColor m_cursor = QColor(QStringLiteral("#a71930"));
    QColor m_selection = QColor(167, 25, 48, 80);
    QVector<QColor> m_ansiPalette;
    TerminalFontSet m_fontSet;
    TerminalRenderStyle m_renderStyle;
    std::unique_ptr<TerminalFramePreparer> m_preparer;
    std::shared_ptr<const TerminalFrameSnapshot> m_submittedSnapshot;
    std::shared_ptr<const TerminalPreparedFrame> m_presented;
    bool m_selecting = false;
    QTimer m_textBlinkTimer;
    QTimer m_cursorAnimationTimer;
    QTimer m_cursorHoldTimer;
    QTimer m_frameRateTimer;
    QElapsedTimer m_cursorAnimationClock;
    QElapsedTimer m_cursorHoldClock;
    QElapsedTimer m_frameRateClock;
    TerminalScrollModel m_scroll;
    QElapsedTimer m_scrollClock;
    static constexpr qint64 kBottomRow = -1;
    static constexpr qint64 kNoRow = -2;
    qint64 m_requestedRow = kNoRow;
    quint64 m_scrollRequest = 0;
    quint64 m_viewportJump = 0;
    bool m_smoothScrolling = true;
    quint64 m_lastSnapshotSequence = 0;
    quint64 m_renderTransportEpoch = 0;
    quint64 m_graphicsRevision = 0;
    quint64 m_contentPresentationSequence = 0;
    QString m_viewportTraceSession;
    int m_viewportTraceFrames = 8;
    int m_viewportTracePaints = 8;
    void traceViewport(const QString &stage, QJsonObject details) const;
    qreal m_wheelStepRemainder = 0;
    qreal m_protocolWheelStepRemainder = 0;
    qreal m_protocolWheelColumnRemainder = 0;
    QElapsedTimer m_wheelVelocityClock;
    qreal m_wheelVelocity = 1.0;
    qreal m_lastWheelDirection = 0.0;
    bool m_textBlinkLit = true;
    bool m_cursorDiscreteLit = true;
    bool m_unreadOutput = false;
    TerminalViewportLifecycle m_viewportLifecycle;
    quint64 m_viewportEpoch = 0;
    QSet<quint32> m_forwardedKeys;
    QVariantMap m_shortcutBindings;
    QColor m_searchMatchColor = QColor(255, 196, 0, 90);
    QColor m_searchCurrentColor = QColor(255, 140, 0, 170);
    QString m_searchNeedle;
    QHash<int, QStringList> m_shortcutTable;
    QVariantMap m_applicationBindings;
    QHash<int, QStringList> m_applicationTable;
    QString m_pressedLink;
    QPointF m_linkPressPosition;
    struct HoverLinkCache {
        bool valid = false;
        qint64 row = 0;
        int column = 0;
        TerminalRowId lineId;
        quint64 lineRevision = 0;
        quint64 snapshotSequence = 0;
        quint64 sceneGeneration = 0;
        bool hasLink = false;
    };
    HoverLinkCache m_hoverLinkCache;
    Qt::CursorShape m_hoverCursorShape = Qt::IBeamCursor;
    bool m_altGrActive = false;
    QString m_cursorStyle = kCursorStyleBlock;
    int m_maximumFrameRate = kDefaultFrameRate;
    qreal m_cursorOpacity = 1.0;
    bool m_cursorAnimationEnabled = true;
    quint64 m_sessionBindingGeneration = 0;
    quint64 m_sceneGeneration = 0;
    bool m_renderConsumerActive = false;
    // Shared with render-thread afterRendering lambda, which can outlive the view.
    struct ContentFrameCounter {
        std::atomic<quint64> frames{0};
        std::atomic_bool pending{false};
    };
    int m_terminalContentFps = 0;
    quint64 m_sampledContentFrames = 0;
    const std::shared_ptr<ContentFrameCounter> m_contentFrames =
        std::make_shared<ContentFrameCounter>();
    struct WindowBinding {
        QVector<QMetaObject::Connection> connections;
        quint64 generation = 0;

        void reset() {
            ++generation;
            for (const auto &connection : std::as_const(connections)) {
                QObject::disconnect(connection);
            }
            connections.clear();
        }

        ~WindowBinding() { reset(); }
    };
    WindowBinding m_windowBinding;
    TerminalImeCompositionState m_imeComposition;
    QFont m_isolatedPreeditFont;
    bool m_resettingInputMethod = false;
};

} // namespace span::terminal
