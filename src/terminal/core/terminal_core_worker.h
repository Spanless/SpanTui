#pragma once

#include "terminal/api/terminal_types.h"
#include "terminal/api/terminal_input_transaction.h"
#include "terminal/core/terminal_presentation_scheduler.h"
#include "terminal/terminal_constants.h"

#include <QByteArray>
#include <QByteArrayView>
#include <QColor>
#include <QSize>
#include <QVector>
#include <QElapsedTimer>
#include <QObject>

#include <deque>
#include <functional>
#include <memory>
#include <optional>

class QTimer;

namespace span::terminal {

class GhosttyEngine;
class TerminalOutputQueue;
class TerminalFrameStore;
class TerminalProcess;

enum class SynchronizedUpdateBoundary : quint8 { None, Begin, End, RedrawBegin };

struct SynchronizedUpdateSpan {
    QByteArrayView bytes;
    SynchronizedUpdateBoundary boundaryAfter = SynchronizedUpdateBoundary::None;
    std::optional<bool> win32InputAfter;
    int modifyOtherKeysAfter = -1;
};

class SynchronizedUpdateParser final {
public:
    using SpanCallback = std::function<void(const SynchronizedUpdateSpan &)>;
    void scan(QByteArrayView bytes, const SpanCallback &callback);
    QByteArray flushPending();

private:
    QByteArray m_candidate;
};

class TerminalCoreWorker final : public QObject {
    Q_OBJECT

public:
    using EngineFactory = std::function<std::unique_ptr<GhosttyEngine>(int, int)>;
    TerminalCoreWorker(QString sessionId,
                       int columns,
                       int rows,
                       int maxScrollback,
                       std::shared_ptr<TerminalOutputQueue> outputQueue,
                       std::shared_ptr<TerminalFrameStore> frameStore,
                       QObject *parent = nullptr, EngineFactory engineFactory = {});
    ~TerminalCoreWorker() override;
    void setInputEpoch(std::shared_ptr<TerminalInputEpoch> epoch);
    void executeInput(const TerminalInputToken &token,
                      const std::function<void(TerminalCoreWorker *)> &operation);

public slots:
    void initialize();
    void shutdown();
    void attachProcess(std::shared_ptr<span::terminal::TerminalProcess> process, int columns, int rows);
    void finishTransport();
    void beginTransportEpoch();
    void drainOutput();
    void settleOutput();
    void setRenderConsumer(bool active, int maximumFramesPerSecond);
    void setDefaultColors(const QColor &foreground, const QColor &background);
    void setAnsiPalette(const QVector<QColor> &palette);
    void setDefaultCursorShape(span::terminal::CursorShape shape);
    void setCellPixelSize(QSize size);
    void resize(int columns, int rows, quint64 viewportEpoch = 0);
    void clearDisplay();
    void sendKeyStroke(const TerminalKeyStroke &stroke);
    void sendText(const QString &text);
    void paste(const QString &text, const span::terminal::TerminalPasteOffer &offer = {});
    void cancelQueuedInput(bool includeProtocol = true);
    void beginPaste(const span::terminal::TerminalPasteOffer &offer = {}, bool hasText = true);
    void endPaste();
    void sendPasteBody(const QString &text);
    void sendMouseMove(int row, int column, int modifiers);
    void sendMouseButton(int button, bool pressed, int row, int column, int modifiers);
    void setFocused(bool focused);

    void scrollViewport(qint64 row, quint64 request);
    void scrollViewportToBottom(quint64 request);
    void scrollToPrompt(int delta);
    void selectionEvent(const span::terminal::TerminalSelectionEvent &event);
    void selectAll();
    void clearSelection();
    void setSearchNeedle(const QString &needle);
    void selectSearchMatch(bool newer);

signals:
    void initializationFinished(bool success);
    void transportEpochFailed();
    void displayCleared();
    void frameAvailable();
    void inputErrorOccurred(const QString &message);
    void outputActivity(const TerminalInputToken &token);
    void titleChanged(const QString &title, const TerminalInputToken &token);
    void clipboardWriteRequested(const QString &text, const TerminalInputToken &token);
    void pasteDeclined(const QString &message);
    void hostEventRequested(const span::terminal::TerminalHostEvent &event,
                            const TerminalInputToken &token);

private:
    void createEngine();
    void processOutput(const QByteArray &bytes);
    qsizetype consumeOutputSlice();
    void finishConsumingOutput(qsizetype processed);
    void handleBoundary(SynchronizedUpdateBoundary boundary);
    qint64 nowMs() const { return m_clock.elapsed(); }
    void markDirty() { m_scheduler.markDirty(nowMs()); }
    void requestPresentation(bool immediate);
    void schedulePresentation(bool publishInline = false);
    void publishSnapshot();
    bool ensureInitialized();
    int frameIntervalMs() const;
    void followInput();
    void scheduleSearchStep(int delayMs = 0);
    void searchStep();
    void autoscrollTick();
    void scheduleSelectionSync(bool restart);
    void syncSelectedText();
    void clearSelectedTextCache();
    void adaptOverscan(bool jumped);
    void writeEngineOutput(const QByteArray &bytes, const TerminalInputToken &token);
    void drainEngineWrites();
    void drainPaste();
    void flushDeferredAfterPaste();

    struct PendingEngineWrite {
        QByteArray bytes;
        TerminalInputToken token;
    };
    struct PendingPaste {
        QString text;
        TerminalPasteOffer offer;
        TerminalInputToken token;
    };
    struct DeferredAfterPaste {
        enum class Kind : quint8 { KeyStroke, Text };
        Kind kind = Kind::Text;
        TerminalKeyStroke stroke;
        QString text;
        TerminalInputToken token;
    };

    QString m_sessionId;
    int m_columns = kDefaultColumns;
    int m_rows = kDefaultRows;
    int m_maxScrollback = kDefaultMaxScrollbackLines;
    int m_maximumFramesPerSecond = kDefaultFrameRate;
    quint64 m_sequence = 0;
    quint64 m_transportEpoch = 1;
    quint64 m_viewportEpoch = 0;
    quint64 m_scrollRequest = 0;
    quint64 m_viewportJump = 0;
    quint64 m_liveFullRefreshRevision = 1;
    quint64 m_lastPublishedFullRefreshRevision = 0;
    std::shared_ptr<TerminalOutputQueue> m_outputQueue;
    std::shared_ptr<TerminalFrameStore> m_frameStore;
    QColor m_defaultForeground;
    QColor m_defaultBackground;
    QSize m_cellPixelSize;
    QVector<QColor> m_ansiPalette;
    CursorShape m_cursorShape = CursorShape::Block;
    QString m_searchNeedle;
    TerminalSearchStatus m_lastSearchStatus;
    bool m_searchRevealPending = false;
    bool m_searchMatchesDirty = false;
    std::unique_ptr<GhosttyEngine> m_engine;
    EngineFactory m_engineFactory;
    std::shared_ptr<TerminalProcess> m_process;
    QTimer *m_presentTimer = nullptr;
    QTimer *m_searchTimer = nullptr;
    QTimer *m_autoscrollTimer = nullptr;
    QTimer *m_compressTimer = nullptr;
    QTimer *m_overscanTimer = nullptr;
    QTimer *m_pasteTimer = nullptr;
    QTimer *m_engineWriteTimer = nullptr;
    QTimer *m_selectionSyncTimer = nullptr;
    QElapsedTimer m_clock;
    QElapsedTimer m_activityClock;
    std::optional<qint64> m_lastBackgroundActivityMs;
    qint64 m_lastCompressActivityMs = -1;
    TerminalPresentationScheduler m_scheduler;
    SynchronizedUpdateParser m_protocolParser;
    bool m_initialized = false;
    bool m_initializationFailed = false;
    bool m_shuttingDown = false;
    bool m_rendererActive = false;
    bool m_backgroundImmediateRequested = false;
    bool m_selectionCacheActive = false;
    bool m_selectionTextDirty = false;
    int m_viewportTraceFrames = 8;
    quint64 m_receivedOutputBytes = 0;
    quint64 m_forcedCuts = 0;
    bool m_pendingForcedCut = false;
    bool m_pasteActive = false;
    bool m_pasteBracketed = false;
    std::deque<PendingEngineWrite> m_pendingEngineWrites;
    qsizetype m_pendingEngineWriteBytes = 0;
    std::deque<PendingPaste> m_pastes;
    std::deque<DeferredAfterPaste> m_deferredAfterPaste;
    qsizetype m_pendingPasteUnits = 0;
    int m_pasteOffset = 0;
    bool m_pasteOpen = false;
    TerminalInputToken m_inputToken;
};

} // namespace span::terminal
