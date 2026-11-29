#include "terminal/core/terminal_core_worker.h"

#include "terminal/api/terminal_process.h"
#include "terminal/shared/terminal_output_queue.h"
#include "terminal/shared/terminal_frame_store.h"
#include "terminal/core/ghostty_engine.h"
#include "terminal/core/terminal_viewport_trace.h"
#include "terminal/terminal_constants.h"

#include <QCoreApplication>
#include <QLoggingCategory>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include <stdexcept>

namespace span::terminal {

namespace {
constexpr qsizetype kWorkerOutputSliceBytes = 16 * 1024;
constexpr qsizetype kWorkerOutputBudgetBytes = 64 * 1024;
constexpr qint64 kWorkerOutputBudgetMs = 2;
constexpr qint64 kActivitySignalIntervalMs = 250;
constexpr qsizetype kMaximumObservedCsiBytes = 256;
// Selection drag past the viewport edge: one row per tick.
constexpr int kAutoscrollIntervalMs = 50;
// History pages are compressed once output has been quiet this long.
constexpr int kCompressIdleMs = 10'000;
// Scroll jumps this long apart count as one drag; the overscan stays narrow.
constexpr int kOverscanSettleMs = 150;
constexpr int kPasteUtf16UnitsPerSlice = 4096;
constexpr qsizetype kPasteQueueResumeBytes = 768 * 1024;
constexpr int kMaximumPendingPasteUtf16Units = 16 * 1024 * 1024;
// The answer to a paste event's read carries the whole pasted image, base64
// encoded (4/3) and framed in OSC 5522 chunks, in one engine turn, far past
// what the process backend takes at once. The backlog holds the largest image
// the session offers, with room for the framing.
constexpr qsizetype kMaximumPendingEngineWriteBytes = kPasteImageMaxBytes * 3 / 2;
// Queued engine output goes to the backend in slices it can take whole; it
// refuses any single write past its own 1 MiB budget.
constexpr qsizetype kEngineWriteSliceBytes = 64 * 1024;
// Retry delays while the process is starting or backed up.
constexpr int kEngineWriteRetryMs = 16;
constexpr int kPasteRetryMs = 5;
Q_LOGGING_CATEGORY(terminalProtocolLog, "span.terminal.protocol", QtWarningMsg)

bool isCsiFinal(char byte) {
    const uchar value = uchar(byte);
    return value >= 0x40 && value <= 0x7e;
}

bool isCsiBody(char byte) {
    const uchar value = uchar(byte);
    return value >= 0x20 && value <= 0x3f;
}

bool parseUnsignedParam(QByteArrayView token, int *value) noexcept
{
    if (token.isEmpty()) return false;
    int result = 0;
    for (char ch : token) {
        if (ch < '0' || ch > '9') return false;
        const int digit = ch - '0';
        if (result > (std::numeric_limits<int>::max() - digit) / 10) return false;
        result = result * 10 + digit;
    }
    *value = result;
    return true;
}

bool hasObservedEvent(const SynchronizedUpdateSpan &span) noexcept
{
    return span.boundaryAfter != SynchronizedUpdateBoundary::None || span.win32InputAfter.has_value()
        || span.modifyOtherKeysAfter >= 0;
}

// What the worker needs to know about one complete CSI.
void observeCsi(QByteArrayView csi, SynchronizedUpdateSpan *span)
{
    if (csi == QByteArrayView("\x1b[3J")) {
        span->boundaryAfter = SynchronizedUpdateBoundary::RedrawBegin;
        return;
    }
    if (csi.size() < 4 || csi[0] != '\x1b' || csi[1] != '[') return;
    const char final = csi.back();
    const QByteArrayView params = csi.sliced(3, csi.size() - 4);
    if (csi[2] == '?' && (final == 'h' || final == 'l')) {
        const bool set = final == 'h';
        qsizetype start = 0;
        while (start <= params.size()) {
            const qsizetype sep = params.indexOf(';', start);
            const qsizetype end = sep < 0 ? params.size() : sep;
            int param = 0;
            if (parseUnsignedParam(params.sliced(start, end - start), &param)) {
                if (param == 2026) {
                    span->boundaryAfter = set ? SynchronizedUpdateBoundary::Begin : SynchronizedUpdateBoundary::End;
                } else if (param == 9001) {
                    span->win32InputAfter = set;
                }
            }
            if (sep < 0) break;
            start = sep + 1;
        }
        return;
    }
    // XTMODKEYS: CSI > 4 ; n m sets modifyOtherKeys, CSI > 4 m and
    // CSI > 4 n reset it.
    if (csi[2] == '>' && (final == 'm' || final == 'n')) {
        const qsizetype firstSep = params.indexOf(';');
        const QByteArrayView firstToken = firstSep < 0 ? params : params.sliced(0, firstSep);
        int firstParam = 0;
        if (!parseUnsignedParam(firstToken, &firstParam) || firstParam != 4) return;
        int level = 0;
        if (final == 'm' && firstSep >= 0) {
            const qsizetype secondStart = firstSep + 1;
            const qsizetype secondSep = params.indexOf(';', secondStart);
            const QByteArrayView secondToken =
                secondSep < 0 ? params.sliced(secondStart) : params.sliced(secondStart, secondSep - secondStart);
            int parsed = 0;
            if (parseUnsignedParam(secondToken, &parsed)) level = std::max(0, parsed);
        }
        span->modifyOtherKeysAfter = level;
    }
}

} // namespace

void SynchronizedUpdateParser::scan(QByteArrayView bytes, const SpanCallback &callback)
{
    if (bytes.isEmpty()) return;

    qsizetype pos = 0;
    while (pos < bytes.size() && !m_candidate.isEmpty()) {
        const char byte = bytes[pos];
        if (m_candidate.size() == 1) {
            if (byte == '[') {
                m_candidate.append(byte);
                ++pos;
            } else {
                const QByteArray aborted = std::exchange(m_candidate, {});
                callback(SynchronizedUpdateSpan{aborted});
            }
            continue;
        }

        if (isCsiFinal(byte)) {
            m_candidate.append(byte);
            ++pos;
            const QByteArray completed = std::exchange(m_candidate, {});
            SynchronizedUpdateSpan span;
            span.bytes = completed;
            observeCsi(completed, &span);
            callback(span);
        } else if (isCsiBody(byte) && m_candidate.size() < kMaximumObservedCsiBytes) {
            m_candidate.append(byte);
            ++pos;
        } else {
            // Malformed or pathologically long CSI: preserve it verbatim,
            // then reconsider this byte as a possible new ESC sequence.
            const QByteArray aborted = std::exchange(m_candidate, {});
            callback(SynchronizedUpdateSpan{aborted});
        }
    }

    if (pos >= bytes.size()) return;

    qsizetype spanStart = pos;
    while (pos < bytes.size()) {
        const qsizetype escPos = bytes.indexOf('\x1b', pos);
        if (escPos < 0) break;

        if (escPos + 1 == bytes.size()) {
            if (escPos > spanStart) callback(SynchronizedUpdateSpan{bytes.sliced(spanStart, escPos - spanStart)});
            m_candidate = bytes.sliced(escPos).toByteArray();
            return;
        }
        if (bytes[escPos + 1] != '[') {
            pos = escPos + 1;
            continue;
        }

        qsizetype scanPos = escPos + 2;
        const qsizetype maxBodyEnd = std::min(bytes.size(), escPos + kMaximumObservedCsiBytes);
        while (scanPos < maxBodyEnd && isCsiBody(bytes[scanPos])) {
            ++scanPos;
        }
        if (scanPos == bytes.size()) {
            if (escPos > spanStart) callback(SynchronizedUpdateSpan{bytes.sliced(spanStart, escPos - spanStart)});
            m_candidate = bytes.sliced(escPos).toByteArray();
            return;
        }
        if (isCsiFinal(bytes[scanPos])) {
            const qsizetype csiEnd = scanPos + 1;
            SynchronizedUpdateSpan span;
            observeCsi(bytes.sliced(escPos, csiEnd - escPos), &span);
            if (hasObservedEvent(span)) {
                span.bytes = bytes.sliced(spanStart, csiEnd - spanStart);
                callback(span);
                spanStart = csiEnd;
            }
            pos = csiEnd;
        } else {
            // Malformed or pathologically long CSI: keep in current span and
            // reconsider the terminating byte as a possible new ESC sequence.
            pos = scanPos;
        }
    }

    if (spanStart < bytes.size()) {
        callback(SynchronizedUpdateSpan{bytes.sliced(spanStart)});
    }
}

QByteArray SynchronizedUpdateParser::flushPending() {
    return std::exchange(m_candidate, {});
}

TerminalCoreWorker::TerminalCoreWorker(QString sessionId,
                                       int columns,
                                       int rows,
                                       int maxScrollback,
                                       std::shared_ptr<TerminalOutputQueue> outputQueue,
                                       std::shared_ptr<TerminalFrameStore> frameStore,
                                       QObject *parent, EngineFactory engineFactory)
    : QObject(parent),
      m_sessionId(std::move(sessionId)),
      m_columns(std::max(1, columns)),
      m_rows(std::max(1, rows)),
      m_maxScrollback(maxScrollback),
      m_outputQueue(std::move(outputQueue)),
      m_frameStore(std::move(frameStore)),
      m_engineFactory(std::move(engineFactory)) {
    m_clock.start();
}

TerminalCoreWorker::~TerminalCoreWorker() = default;

bool TerminalCoreWorker::ensureInitialized() {
    if (m_shuttingDown || m_initializationFailed) return false;
    if (!m_initialized) initialize();
    return m_initialized;
}

void TerminalCoreWorker::initialize() {
    if (m_initialized || m_initializationFailed || m_shuttingDown) return;
    try {
        createEngine();
    } catch (...) {
        m_initializationFailed = true;
        emit initializationFinished(false);
        return;
    }

    m_presentTimer = new QTimer(this);
    m_presentTimer->setSingleShot(true);
    m_presentTimer->setTimerType(Qt::PreciseTimer);
    connect(m_presentTimer, &QTimer::timeout, this, [this]() { schedulePresentation(true); });
    m_searchTimer = new QTimer(this);
    m_searchTimer->setSingleShot(true);
    connect(m_searchTimer, &QTimer::timeout, this, &TerminalCoreWorker::searchStep);
    m_autoscrollTimer = new QTimer(this);
    m_autoscrollTimer->setInterval(kAutoscrollIntervalMs);
    connect(m_autoscrollTimer, &QTimer::timeout, this, &TerminalCoreWorker::autoscrollTick);
    m_compressTimer = new QTimer(this);
    m_compressTimer->setSingleShot(true);
    m_compressTimer->setInterval(kCompressIdleMs);
    connect(m_compressTimer, &QTimer::timeout, this, [this]() {
        // A session nobody watches will not scroll back soon: compress all.
        if (m_engine) m_engine->compressHistory(!m_rendererActive);
    });
    m_overscanTimer = new QTimer(this);
    m_overscanTimer->setSingleShot(true);
    m_overscanTimer->setInterval(kOverscanSettleMs);
    connect(m_overscanTimer, &QTimer::timeout, this, [this]() {
        // The drag stopped: the next frame brings the overscan smooth
        // scrolling draws from.
        if (!m_engine) return;
        m_engine->setWideOverscan(true);
        requestPresentation(false);
    });
    m_pasteTimer = new QTimer(this);
    m_pasteTimer->setSingleShot(true);
    connect(m_pasteTimer, &QTimer::timeout, this, &TerminalCoreWorker::drainPaste);
    m_engineWriteTimer = new QTimer(this);
    m_engineWriteTimer->setSingleShot(true);
    connect(m_engineWriteTimer, &QTimer::timeout, this, &TerminalCoreWorker::drainEngineWrites);
    m_scheduler.setFrameIntervalMs(frameIntervalMs());
    markDirty();
    m_initialized = true;
    emit initializationFinished(true);
}

void TerminalCoreWorker::createEngine() {
    std::unique_ptr<GhosttyEngine> engine =
        m_engineFactory ? m_engineFactory(m_columns, m_rows) : std::make_unique<GhosttyEngine>(m_columns, m_rows);
    if (!engine) throw std::runtime_error("Terminal engine factory returned null");
    if (!engine->isReady()) {
        throw std::runtime_error("Terminal engine failed to create its terminal");
    }
    engine->setMaxScrollback(m_maxScrollback);
    engine->setDefaultColors(m_defaultForeground, m_defaultBackground);
    engine->setAnsiPalette(m_ansiPalette);
    engine->setDefaultCursorShape(m_cursorShape);
    engine->setCellPixelSize(m_cellPixelSize);
    engine->setOutputCallback([this](const QByteArray &bytes) { writeEngineOutput(bytes, m_inputToken); });
    engine->setTitleCallback([this](const QString &title) { emit titleChanged(title, m_inputToken); });
    engine->setClipboardCallback([this](const QString &text) { emit clipboardWriteRequested(text, m_inputToken); });
    engine->setHostEventCallback(
        [this](const TerminalHostEvent &event) { emit hostEventRequested(event, m_inputToken); });
    engine->setSearchNeedle(m_searchNeedle);
    m_engine = std::move(engine);
}

void TerminalCoreWorker::setDefaultColors(const QColor &foreground, const QColor &background) {
    m_defaultForeground = foreground;
    m_defaultBackground = background;
    if (!m_initialized || !m_engine) {
        return;
    }
    m_engine->setDefaultColors(m_defaultForeground, m_defaultBackground);
    requestPresentation(false);
}

void TerminalCoreWorker::setCellPixelSize(QSize size) {
    m_cellPixelSize = size;
    if (m_engine) m_engine->setCellPixelSize(m_cellPixelSize);
}

void TerminalCoreWorker::setAnsiPalette(const QVector<QColor> &palette) {
    if (palette.size() != 16) {
        return;
    }
    m_ansiPalette = palette;
    if (!m_initialized || !m_engine) {
        return;
    }
    m_engine->setAnsiPalette(m_ansiPalette);
    requestPresentation(false);
}

void TerminalCoreWorker::setDefaultCursorShape(CursorShape shape)
{
    m_cursorShape = shape;
    if (!m_initialized || !m_engine) return;
    m_engine->setDefaultCursorShape(shape);
    requestPresentation(true);
}

void TerminalCoreWorker::shutdown() {
    m_shuttingDown = true;
    m_process.reset();
    cancelQueuedInput(true);
    clearSelectedTextCache();
    if (!m_initialized) return;
    m_presentTimer->stop();
    m_searchTimer->stop();
    m_autoscrollTimer->stop();
    m_compressTimer->stop();
    m_overscanTimer->stop();
    QByteArray bytes;
    while (m_outputQueue && m_outputQueue->take(&bytes, kWorkerOutputSliceBytes)) {
        processOutput(bytes);
    }
    const QByteArray pendingProtocol = m_protocolParser.flushPending();
    if (!pendingProtocol.isEmpty() && m_engine) m_engine->feed(pendingProtocol);
    m_engine.reset();
    m_initialized = false;
}

void TerminalCoreWorker::attachProcess(std::shared_ptr<TerminalProcess> process, int columns, int rows)
{
    m_process = std::move(process);
    if (m_process && (columns != m_columns || rows != m_rows)) {
        // The view moved on while the child started.
        m_scheduler.repaintExpected(nowMs());
        m_process->requestResize(m_columns, m_rows);
    }
    drainEngineWrites();
    drainPaste();
}

void TerminalCoreWorker::finishTransport() {
    m_process.reset();
    cancelQueuedInput(true);
    if (!ensureInitialized()) {
        return;
    }

    // The producer has already stopped, so this reaches a stable queue tail
    // and also releases a wake reservation left by the final PTY callback.
    QByteArray bytes;
    while (m_outputQueue && m_outputQueue->take(&bytes, kWorkerOutputSliceBytes)) {
        processOutput(bytes);
    }
    if (m_outputQueue) {
        m_outputQueue->finishWake();
    }

    const QByteArray incompleteControl = m_protocolParser.flushPending();
    if (!incompleteControl.isEmpty()) {
        // Show the received bytes, then cancel the incomplete escape.
        m_engine->feed(incompleteControl);
        m_engine->feed(QByteArrayView("\x18", 1)); // CAN
        if (m_selectionCacheActive) {
            m_selectionTextDirty = true;
        }
    }

    // A dead transport can never complete a 2026 transaction or a reprint;
    // present its final state.
    m_scheduler.resetProtocol();
    requestPresentation(true);
}

void TerminalCoreWorker::beginTransportEpoch() {
    if (!ensureInitialized())
        return;

    m_presentTimer->stop();
    m_searchTimer->stop();
    m_autoscrollTimer->stop();
    m_compressTimer->stop();
    m_overscanTimer->stop();
    cancelQueuedInput(true);

    std::unique_ptr<GhosttyEngine> previous = std::move(m_engine);
    try {
        createEngine();
    } catch (...) {
        // A missing engine would look live and drop every keystroke.
        m_engine = std::move(previous);
        emit transportEpochFailed();
        return;
    }
    previous.reset();
    ++m_transportEpoch;
    m_protocolParser = {};
    m_pasteActive = false;
    m_pasteBracketed = false;
    m_scheduler.resetProtocol();
    ++m_liveFullRefreshRevision;
    ++m_viewportJump;
    markDirty();
    if (m_frameStore)
        m_frameStore->discardNotification();
    clearSelectedTextCache();
    emit titleChanged(QString(), m_inputToken);
    // Before returning: the old child's snapshot would pass for a ready
    // prompt, and early input would land at its cursor.
    publishSnapshot();
    scheduleSearchStep();
}

void TerminalCoreWorker::drainOutput() {
    if (!ensureInitialized()) return;
    QElapsedTimer budget;
    budget.start();
    qsizetype processed = 0;
    while (processed < kWorkerOutputBudgetBytes && budget.elapsed() < kWorkerOutputBudgetMs) {
        const qsizetype slice = consumeOutputSlice();
        if (slice == 0) break;
        processed += slice;
    }
    finishConsumingOutput(processed);
    if (m_outputQueue && m_outputQueue->finishWake()) {
        QMetaObject::invokeMethod(this, &TerminalCoreWorker::drainOutput, Qt::QueuedConnection);
    }
}

void TerminalCoreWorker::settleOutput()
{
    if (!ensureInitialized()) return;
    // Unbudgeted: everything queued now is parsed before this returns. A wake
    // reservation stays with the drainOutput() already posted for it.
    qsizetype processed = 0;
    while (const qsizetype slice = consumeOutputSlice()) processed += slice;
    finishConsumingOutput(processed);
}

qsizetype TerminalCoreWorker::consumeOutputSlice()
{
    QByteArray bytes;
    bool endsWrite = false;
    if (!m_outputQueue || !m_outputQueue->take(&bytes, kWorkerOutputSliceBytes, &endsWrite)) return 0;
    processOutput(bytes);
    // Only the end of a producer write is a cut point; evaluating per chunk
    // publishes there instead of wherever a slice or timer lands.
    m_scheduler.outputConsumed(nowMs(), endsWrite);
    schedulePresentation();
    return bytes.size();
}

void TerminalCoreWorker::finishConsumingOutput(qsizetype processed)
{
    if (processed == 0) return;
    scheduleSearchStep();
    m_compressTimer->start();
}

void TerminalCoreWorker::processOutput(const QByteArray &bytes) {
    if (!m_engine || bytes.isEmpty()) return;
    m_receivedOutputBytes += quint64(bytes.size());
    m_protocolParser.scan(bytes, [this](const SynchronizedUpdateSpan &span) {
        if (!span.bytes.isEmpty()) {
            m_engine->feed(span.bytes);
            if (m_selectionCacheActive) {
                m_selectionTextDirty = true;
            }
            // Only records the change; presentation is decided at the next
            // cut point. Rows that did not change are reused by the frame.
            markDirty();
        }
        if (span.win32InputAfter) m_engine->setWin32InputMode(*span.win32InputAfter);
        if (span.modifyOtherKeysAfter >= 0) m_engine->setModifyOtherKeys(span.modifyOtherKeysAfter);
        handleBoundary(span.boundaryAfter);
    });
    if (!m_activityClock.isValid() || m_activityClock.elapsed() >= kActivitySignalIntervalMs) {
        m_activityClock.restart();
        emit outputActivity(m_inputToken);
    }
}

void TerminalCoreWorker::handleBoundary(SynchronizedUpdateBoundary boundary) {
    switch (boundary) {
    case SynchronizedUpdateBoundary::None:
        return;
    case SynchronizedUpdateBoundary::RedrawBegin:
        // ED3 starts a whole-transcript reprint (omp/pi-tui, without 2026).
        m_scheduler.redrawBegin(nowMs());
        break;
    case SynchronizedUpdateBoundary::Begin:
        m_scheduler.synchronizedBegin(nowMs());
        break;
    case SynchronizedUpdateBoundary::End:
        // The application's frame is complete exactly here, even when the
        // producer's write continues with the next transaction; publish it
        // before those bytes are parsed.
        m_scheduler.synchronizedEnd(nowMs());
        schedulePresentation(true);
        return;
    }
    schedulePresentation();
}

int TerminalCoreWorker::frameIntervalMs() const {
    const int interactive = std::max(
        1, int(std::ceil(1000.0 / std::clamp(m_maximumFramesPerSecond, 30, 360))));
    if (!m_rendererActive) {
        return std::max(interactive, 100);
    }
    return interactive;
}

void TerminalCoreWorker::requestPresentation(bool immediate) {
    markDirty();
    if (immediate) m_scheduler.requestImmediate();
    schedulePresentation();
}

void TerminalCoreWorker::schedulePresentation(bool publishInline) {
    // Publishes without a consumer too (at a lower rate): a reattaching view
    // must find background output in latest().
    if (!m_initialized || m_shuttingDown || !m_presentTimer) return;
    const qint64 now = nowMs();
    const bool outputPending = m_outputQueue && m_outputQueue->size() > 0;
    const TerminalPresentationScheduler::Decision decision = m_scheduler.evaluate(now, outputPending);
    if (decision.released == TerminalPresentationScheduler::Release::SynchronizedStall) {
        // ratatui apps wrap every frame in 2026; a lost end must not freeze
        // all later redraws.
        qCWarning(terminalProtocolLog) << "PTY synchronized update received no bytes for" << kSynchronizedStallMs
                                       << "ms before its reset; releasing presentation";
    }
    if (decision.publish && !publishInline && outputPending) {
        // Writes already queued behind this one coalesce into the frame; the
        // timer re-evaluates, so a cut point lost meanwhile is waited for.
        m_presentTimer->start(0);
        return;
    }
    if (decision.publish) {
        m_pendingForcedCut = decision.forcedCut;
        if (decision.forcedCut) ++m_forcedCuts;
        m_presentTimer->stop();
        publishSnapshot();
        return;
    }
    if (decision.recheckAtMs < 0) {
        m_presentTimer->stop();
        return;
    }
    m_presentTimer->start(int(std::clamp<qint64>(decision.recheckAtMs - now, 0, 60'000)));
}

void TerminalCoreWorker::publishSnapshot() {
    if (!ensureInitialized() || !m_scheduler.dirty() || m_scheduler.deferred()) {
        return;
    }

    // The engine pairs the cursor, selection and search highlights with the
    // exact rows of one terminal state; only a protocol-declared CSI ?2026
    // transaction may defer that state.
    TerminalFrameSnapshot snapshot;
    snapshot.frame = m_engine->frame();
    if (!snapshot.frame.hasSelection) {
        if (m_selectionCacheActive) {
            clearSelectedTextCache();
        }
        m_selectionTextDirty = false;
    } else if (m_selectionTextDirty || !m_selectionCacheActive) {
        syncSelectedText();
        m_selectionCacheActive = true;
    }
    snapshot.search = m_engine->searchStatus();
    snapshot.graphicsRevision = m_engine->graphicsRevision();
    snapshot.transportEpoch = m_transportEpoch;
    snapshot.viewportEpoch = m_viewportEpoch;
    snapshot.scrollRequest = m_scrollRequest;
    snapshot.viewportJump = m_viewportJump;
    const quint64 fullRevision = m_liveFullRefreshRevision;
    snapshot.sequence = ++m_sequence;
    snapshot.mouseMode = m_engine->mouseTracking() ? 1 : 0;
    snapshot.synchronizedUpdateActive = m_scheduler.synchronizedActive();
    snapshot.fullRefresh = fullRevision != m_lastPublishedFullRefreshRevision;

    QJsonObject traceDetails;
    const bool traceFrame = m_viewportTraceFrames > 0 && TerminalViewportTrace::enabled();
    if (traceFrame) {
        --m_viewportTraceFrames;
        traceDetails = TerminalViewportTrace::describeFrame(snapshot.frame);
        traceDetails.insert(QStringLiteral("epoch"), qint64(snapshot.viewportEpoch));
        traceDetails.insert(QStringLiteral("sequence"), qint64(snapshot.sequence));
        traceDetails.insert(QStringLiteral("fullRefresh"), snapshot.fullRefresh);
        traceDetails.insert(QStringLiteral("historyLines"), m_engine->scrollbackRows());
        traceDetails.insert(QStringLiteral("outputBytes"), qint64(m_receivedOutputBytes));
        traceDetails.insert(QStringLiteral("queuedBytes"), m_outputQueue ? qint64(m_outputQueue->size()) : 0);
        traceDetails.insert(QStringLiteral("forcedCut"), m_pendingForcedCut);
        traceDetails.insert(QStringLiteral("forcedCuts"), qint64(m_forcedCuts));
    }
    const bool needsNotification = m_frameStore->publish(std::move(snapshot));
    if (traceFrame) {
        traceDetails.insert(QStringLiteral("notify"), needsNotification);
        traceDetails.insert(QStringLiteral("rendererActive"), m_rendererActive);
        TerminalViewportTrace::record(m_sessionId, QStringLiteral("core-frame"), traceDetails);
    }
    m_lastPublishedFullRefreshRevision = fullRevision;
    m_scheduler.published(nowMs());
    m_pendingForcedCut = false;
    if (!needsNotification) {
        return;
    }
    if (m_rendererActive) {
        if (!m_frameStore || !m_frameStore->deliverDirect()) {
            emit frameAvailable();
        }
    } else {
        // Release the reservation so the next attach gets notified.
        if (m_frameStore) {
            m_frameStore->discardNotification();
        }
    }
}

void TerminalCoreWorker::setRenderConsumer(bool active, int maximumFramesPerSecond) {
    if (active && !ensureInitialized()) return;
    const bool wasActive = m_rendererActive;
    const int previousRate = m_maximumFramesPerSecond;
    m_rendererActive = active;
    m_maximumFramesPerSecond = std::clamp(maximumFramesPerSecond, 30, 360);
    m_scheduler.setFrameIntervalMs(frameIntervalMs());
    TerminalViewportTrace::record(m_sessionId, QStringLiteral("core-consumer"),
        {{QStringLiteral("active"), active}, {QStringLiteral("wasActive"), wasActive},
         {QStringLiteral("snapshotDirty"), m_scheduler.dirty()},
         {QStringLiteral("epoch"), qint64(m_viewportEpoch)},
         {QStringLiteral("sequence"), qint64(m_sequence)}});
    if (!active) {
        if (m_frameStore) m_frameStore->discardNotification();
        schedulePresentation();
        return;
    }
    if (!wasActive) {
        // A new consumer has no prepared rows to reuse.
        ++m_liveFullRefreshRevision;
        requestPresentation(true);
        return;
    }
    if (previousRate != m_maximumFramesPerSecond) schedulePresentation();
}

void TerminalCoreWorker::resize(int columns, int rows, quint64 viewportEpoch) {
    if (!ensureInitialized()) return;
    m_viewportTraceFrames = 8;
    TerminalViewportTrace::record(m_sessionId, QStringLiteral("core-resize"),
        {{QStringLiteral("oldColumns"), m_columns}, {QStringLiteral("oldRows"), m_rows},
         {QStringLiteral("columns"), columns}, {QStringLiteral("rows"), rows},
         {QStringLiteral("epoch"), qint64(viewportEpoch)},
         {QStringLiteral("outputBytes"), qint64(m_receivedOutputBytes)}});
    columns = std::max(1, columns);
    rows = std::max(1, rows);
    const bool viewportEpochChanged = m_viewportEpoch != viewportEpoch;
    m_viewportEpoch = viewportEpoch;
    if (columns == m_columns && rows == m_rows) {
        if (viewportEpochChanged) {
            ++m_liveFullRefreshRevision;
            requestPresentation(true);
        }
        return;
    }
    m_columns = columns;
    m_rows = rows;
    if (TerminalViewportTrace::enabled()) {
        auto details = TerminalViewportTrace::describeFrame(m_engine->frame());
        details.insert(QStringLiteral("epoch"), qint64(viewportEpoch));
        details.insert(QStringLiteral("historyLines"), m_engine->scrollbackRows());
        TerminalViewportTrace::record(m_sessionId, QStringLiteral("core-before-resize"), details);
    }
    // Reflow moves the viewport; the view takes the new position.
    m_engine->resize(columns, rows);
    if (m_selectionCacheActive) {
        syncSelectedText();
    }
    ++m_liveFullRefreshRevision;
    ++m_viewportJump;
    requestPresentation(true);
    m_scheduler.repaintExpected(nowMs());
    if (m_process) m_process->requestResize(columns, rows);
}

void TerminalCoreWorker::clearDisplay() {
    if (!ensureInitialized()) return;
    m_engine->clearDisplay();
    if (m_selectionCacheActive) {
        syncSelectedText();
    }
    ++m_viewportJump;
    requestPresentation(true);
    scheduleSearchStep();
    emit displayCleared();
}

void TerminalCoreWorker::setInputEpoch(std::shared_ptr<TerminalInputEpoch> epoch) {
    cancelQueuedInput(true);
    m_inputToken = {std::move(epoch), 0, TerminalInputKind::Protocol};
}

void TerminalCoreWorker::executeInput(
    const TerminalInputToken &token,
    const std::function<void(TerminalCoreWorker *)> &operation) {
    if (!token.valid()) return;
    const TerminalInputToken previous = m_inputToken;
    m_inputToken = token;
    operation(this);
    m_inputToken = previous;
}

void TerminalCoreWorker::followInput()
{
    if (m_engine->scrollbar().atBottom()) return;
    m_engine->scrollViewportToBottom();
    ++m_viewportJump;
    requestPresentation(true);
}

void TerminalCoreWorker::sendKeyStroke(const TerminalKeyStroke &stroke) {
    if (!ensureInitialized()) return;
    if (!m_pastes.empty()) {
        m_deferredAfterPaste.push_back({DeferredAfterPaste::Kind::KeyStroke, stroke, {}, m_inputToken});
        return;
    }
    if (stroke.event != TerminalKeyEvent::Release && (stroke.key || !stroke.text.isEmpty())) {
        followInput();
    }
    m_engine->sendKeyStroke(stroke);
}
void TerminalCoreWorker::sendText(const QString &text) {
    if (!ensureInitialized() || text.isEmpty()) return;
    if (!m_pastes.empty()) {
        m_deferredAfterPaste.push_back({DeferredAfterPaste::Kind::Text, {}, text, m_inputToken});
        return;
    }
    followInput();
    m_engine->sendText(text);
}

void TerminalCoreWorker::writeEngineOutput(const QByteArray &bytes, const TerminalInputToken &token)
{
    if (!token.valid() || bytes.isEmpty()) return;
    if (m_pendingEngineWrites.empty() && m_process && bytes.size() <= kEngineWriteSliceBytes
        && m_process->write(bytes, token.kind)) {
        return;
    }
    if (m_pendingEngineWriteBytes + bytes.size() > kMaximumPendingEngineWriteBytes) {
        emit inputErrorOccurred(QCoreApplication::translate("span::terminal::TerminalSession",
                                                            "Terminal input backlog is full; input was dropped."));
        return;
    }
    for (qsizetype offset = 0; offset < bytes.size(); offset += kEngineWriteSliceBytes)
        m_pendingEngineWrites.push_back({bytes.mid(offset, kEngineWriteSliceBytes), token});
    m_pendingEngineWriteBytes += bytes.size();
    if (m_process && m_engineWriteTimer && !m_engineWriteTimer->isActive()) {
        drainEngineWrites();
    }
}

void TerminalCoreWorker::drainEngineWrites()
{
    if (!m_inputToken.epoch || !m_inputToken.epoch->active.load(std::memory_order_acquire)) {
        cancelQueuedInput(true);
        return;
    }
    if (!m_process) return;
    while (!m_pendingEngineWrites.empty()) {
        const auto &write = m_pendingEngineWrites.front();
        if (write.token.valid()) {
            if (m_process->pendingWriteBytes() > kPasteQueueResumeBytes
                || !m_process->write(write.bytes, write.token.kind)) {
                if (m_engineWriteTimer) m_engineWriteTimer->start(kEngineWriteRetryMs);
                return;
            }
        }
        m_pendingEngineWriteBytes -= write.bytes.size();
        m_pendingEngineWrites.pop_front();
    }
}

void TerminalCoreWorker::paste(const QString &text, const TerminalPasteOffer &offer)
{
    if (!ensureInitialized() || !m_inputToken.valid()) return;
    if (m_pendingPasteUnits >= kMaximumPendingPasteUtf16Units) {
        emit inputErrorOccurred(QCoreApplication::translate(
            "span::terminal::TerminalSession", "Paste buffer is full; remaining clipboard text was dropped."));
        return;
    }
    QString chunk = text;
    if (m_pendingPasteUnits + chunk.size() > kMaximumPendingPasteUtf16Units) {
        chunk.truncate(kMaximumPendingPasteUtf16Units - m_pendingPasteUnits);
        emit inputErrorOccurred(
            QCoreApplication::translate("span::terminal::TerminalSession", "Paste truncated to %1 characters.")
                .arg(kMaximumPendingPasteUtf16Units));
    }
    if (chunk.isEmpty() && offer.representations.isEmpty()) {
        return;
    }
    m_pendingPasteUnits += chunk.size();
    m_pastes.push_back({std::move(chunk), offer, m_inputToken});
    if (m_pasteTimer && !m_pasteTimer->isActive()) {
        drainPaste();
    }
}

void TerminalCoreWorker::drainPaste()
{
    if (!m_inputToken.epoch || !m_inputToken.epoch->active.load(std::memory_order_acquire)) {
        cancelQueuedInput(true);
        return;
    }
    while (!m_pastes.empty() && !m_pastes.front().token.valid()) {
        if (m_pasteOpen) {
            const TerminalInputToken closeToken{m_inputToken.epoch,
                                                m_inputToken.epoch->userSerial.load(std::memory_order_acquire),
                                                TerminalInputKind::PasteEnd};
            executeInput(closeToken, [](TerminalCoreWorker *core) { core->endPaste(); });
            m_pasteOpen = false;
        }
        m_pendingPasteUnits -= m_pastes.front().text.size();
        m_pastes.pop_front();
        m_pasteOffset = 0;
    }
    if (m_pastes.empty()) {
        flushDeferredAfterPaste();
        return;
    }
    if (!m_process) {
        return;
    }
    if (m_process->pendingWriteBytes() > kPasteQueueResumeBytes) {
        if (m_pasteTimer) m_pasteTimer->start(kPasteRetryMs);
        return;
    }
    const PendingPaste &paste = m_pastes.front();
    const TerminalInputToken savedToken = m_inputToken;
    if (!m_pasteOpen) {
        m_inputToken = paste.token;
        m_inputToken.kind = TerminalInputKind::PasteBegin;
        beginPaste(paste.offer, !paste.text.isEmpty());
        m_pasteOpen = true;
    }
    const int remaining = int(paste.text.size()) - m_pasteOffset;
    if (remaining > 0) {
        int count = std::min(kPasteUtf16UnitsPerSlice, remaining);
        if (count < remaining && paste.text.at(m_pasteOffset + count - 1).isHighSurrogate()
            && paste.text.at(m_pasteOffset + count).isLowSurrogate()) {
            --count;
        }
        const QString chunk = paste.text.mid(m_pasteOffset, count);
        m_inputToken = paste.token;
        m_inputToken.kind = TerminalInputKind::User;
        sendPasteBody(chunk);
        m_pasteOffset += count;
    }
    // The last slice closes the bracket in the same turn, so a paste that
    // fits one slice is complete before the next key arrives.
    if (m_pasteOffset >= paste.text.size()) {
        m_inputToken = paste.token;
        m_inputToken.kind = TerminalInputKind::PasteEnd;
        endPaste();
        m_pendingPasteUnits -= paste.text.size();
        m_pastes.pop_front();
        m_pasteOffset = 0;
        m_pasteOpen = false;
    }
    m_inputToken = savedToken;
    if (m_pastes.empty()) {
        flushDeferredAfterPaste();
    } else if (m_pasteTimer) {
        m_pasteTimer->start(0);
    }
}

void TerminalCoreWorker::flushDeferredAfterPaste()
{
    if (!m_pastes.empty() || m_deferredAfterPaste.empty()) {
        return;
    }
    const TerminalInputToken savedToken = m_inputToken;
    while (!m_deferredAfterPaste.empty() && m_pastes.empty()) {
        DeferredAfterPaste entry = std::move(m_deferredAfterPaste.front());
        m_deferredAfterPaste.pop_front();
        if (!entry.token.valid()) {
            continue;
        }
        m_inputToken = entry.token;
        if (entry.kind == DeferredAfterPaste::Kind::KeyStroke) {
            sendKeyStroke(entry.stroke);
        } else {
            sendText(entry.text);
        }
    }
    m_inputToken = savedToken;
}

void TerminalCoreWorker::cancelQueuedInput(bool includeProtocol)
{
    if (m_pasteTimer) m_pasteTimer->stop();
    if (m_engineWriteTimer) m_engineWriteTimer->stop();
    const bool wasPasteOpen = std::exchange(m_pasteOpen, false);
    m_pastes.clear();
    m_deferredAfterPaste.clear();
    m_pendingPasteUnits = 0;
    m_pasteOffset = 0;
    m_pendingEngineWrites.erase(std::remove_if(m_pendingEngineWrites.begin(), m_pendingEngineWrites.end(),
                                               [includeProtocol](const PendingEngineWrite &write) {
                                                   return includeProtocol
                                                       || write.token.kind != TerminalInputKind::Protocol;
                                               }),
                                m_pendingEngineWrites.end());
    m_pendingEngineWriteBytes = 0;
    for (const auto &write : m_pendingEngineWrites) m_pendingEngineWriteBytes += write.bytes.size();
    if (wasPasteOpen) {
        // Close the engine-side bracketed-paste context using the live user
        // serial so the closing sequence is not dropped after interrupt().
        const TerminalInputToken closeToken{
            m_inputToken.epoch, m_inputToken.epoch ? m_inputToken.epoch->userSerial.load(std::memory_order_acquire) : 0,
            TerminalInputKind::PasteEnd};
        executeInput(closeToken, [](TerminalCoreWorker *core) { core->endPaste(); });
    }
    if (!m_pendingEngineWrites.empty() && m_process && m_engineWriteTimer && !m_engineWriteTimer->isActive()) {
        m_engineWriteTimer->start(0);
    }
}
void TerminalCoreWorker::beginPaste(const TerminalPasteOffer &offer, bool hasText)
{
    if (!ensureInitialized() || m_pasteActive) return;
    m_pasteActive = true;
    m_pasteBracketed = false;
    followInput();
    if (!offer.representations.isEmpty()) {
        // The event is a request the child answers, not the opening of a
        // bracket the transport must close on interrupt.
        const TerminalInputKind kind = std::exchange(m_inputToken.kind, TerminalInputKind::User);
        const bool taken = m_engine->pasteEvent(offer.representations);
        m_inputToken.kind = kind;
        if (taken) return;
        if (!hasText && !offer.declinedMessage.isEmpty()) emit pasteDeclined(offer.declinedMessage);
    }
    if (hasText) {
        m_pasteBracketed = true;
        m_engine->beginPaste();
    }
}
void TerminalCoreWorker::endPaste() {
    if (!ensureInitialized() || !m_pasteActive) return;
    m_pasteActive = false;
    if (std::exchange(m_pasteBracketed, false)) m_engine->endPaste();
}
void TerminalCoreWorker::sendPasteBody(const QString &text) {
    if (ensureInitialized() && m_pasteBracketed && !text.isEmpty()) {
        m_engine->sendPasteBody(text);
    }
}
void TerminalCoreWorker::sendMouseMove(int row, int column, int modifiers) {
    if (ensureInitialized()) {
        m_engine->sendMouseMove(row, column, Qt::KeyboardModifiers(modifiers));
    }
}
void TerminalCoreWorker::sendMouseButton(int button, bool pressed, int row, int column, int modifiers) {
    if (ensureInitialized() && button >= int(TerminalMouseButton::Left) &&
        button <= int(TerminalMouseButton::WheelRight)) {
        m_engine->sendMouseButton(TerminalMouseButton(button), pressed, row, column,
                                  Qt::KeyboardModifiers(modifiers));
    }
}
void TerminalCoreWorker::setFocused(bool focused) {
    if (ensureInitialized()) m_engine->setFocused(focused);
}

void TerminalCoreWorker::scrollViewport(qint64 row, quint64 request)
{
    if (!ensureInitialized()) return;
    const qint64 previous = m_engine->scrollbar().offset;
    m_engine->scrollViewportTo(row);
    adaptOverscan(std::abs(row - previous) > m_rows);
    m_scrollRequest = std::max(m_scrollRequest, request);
    requestPresentation(true);
}

void TerminalCoreWorker::adaptOverscan(bool jumped)
{
    if (jumped) {
        m_engine->setWideOverscan(false);
        m_overscanTimer->start();
    } else {
        m_overscanTimer->stop();
        m_engine->setWideOverscan(true);
    }
}

void TerminalCoreWorker::scrollViewportToBottom(quint64 request)
{
    if (!ensureInitialized()) return;
    adaptOverscan(false);
    m_engine->scrollViewportToBottom();
    m_scrollRequest = std::max(m_scrollRequest, request);
    requestPresentation(true);
}

void TerminalCoreWorker::scrollToPrompt(int delta)
{
    if (!ensureInitialized() || delta == 0) return;
    m_engine->scrollViewportByPrompts(delta);
    ++m_viewportJump;
    requestPresentation(true);
}

void TerminalCoreWorker::selectionEvent(const TerminalSelectionEvent &event)
{
    if (!ensureInitialized()) return;
    const bool autoscroll = m_engine->selectionEvent(event);
    syncSelectedText();
    if (autoscroll && !m_autoscrollTimer->isActive()) m_autoscrollTimer->start();
    if (!autoscroll) m_autoscrollTimer->stop();
    requestPresentation(true);
}

void TerminalCoreWorker::autoscrollTick()
{
    if (!m_engine || !m_engine->selectionAutoscrollTick()) {
        m_autoscrollTimer->stop();
        return;
    }
    syncSelectedText();
    ++m_viewportJump;
    requestPresentation(true);
}

void TerminalCoreWorker::selectAll()
{
    if (!ensureInitialized()) return;
    m_engine->selectAll();
    syncSelectedText();
    requestPresentation(true);
}

void TerminalCoreWorker::clearSelection()
{
    if (!ensureInitialized()) return;
    m_autoscrollTimer->stop();
    m_engine->clearSelection();
    clearSelectedTextCache();
    requestPresentation(true);
}

void TerminalCoreWorker::syncSelectedText()
{
    m_selectionTextDirty = false;
    if (!m_frameStore) return;
    QString text = m_initialized && m_engine ? m_engine->selectedText() : QString();
    const bool hasText = !text.isEmpty();
    if (!hasText && !m_selectionCacheActive) return;
    m_selectionCacheActive = hasText;
    m_frameStore->setSelectedText(std::move(text));
}

void TerminalCoreWorker::clearSelectedTextCache()
{
    m_selectionCacheActive = false;
    m_selectionTextDirty = false;
    if (m_frameStore) {
        m_frameStore->setSelectedText(QString());
    }
}

void TerminalCoreWorker::setSearchNeedle(const QString &needle)
{
    m_searchNeedle = needle;
    // A new needle scrolls to its newest match once the first one is found.
    m_searchRevealPending = !needle.isEmpty();
    if (!ensureInitialized()) return;
    m_engine->setSearchNeedle(needle);
    requestPresentation(true);
    scheduleSearchStep();
}

void TerminalCoreWorker::selectSearchMatch(bool newer)
{
    if (!ensureInitialized() || m_searchNeedle.isEmpty()) return;
    // Matches beyond what has been counted so far are not selectable yet.
    m_searchRevealPending = false;
    m_engine->advanceSearch();
    m_engine->selectSearchMatch(newer);
    syncSelectedText();
    ++m_viewportJump;
    requestPresentation(true);
    scheduleSearchStep();
}

void TerminalCoreWorker::scheduleSearchStep()
{
    if (m_searchNeedle.isEmpty() || !m_searchTimer || m_searchTimer->isActive()) return;
    // A zero timer lets queued output and input run between steps.
    m_searchTimer->start(0);
}

void TerminalCoreWorker::searchStep()
{
    if (!m_engine || m_searchNeedle.isEmpty()) return;
    const bool more = m_engine->advanceSearch();
    if (m_searchRevealPending) {
        const TerminalSearchStatus status = m_engine->searchStatus();
        if (status.total > 0) {
            // With nothing selected, the older-ward step selects the newest match.
            m_searchRevealPending = false;
            m_engine->selectSearchMatch(false);
            syncSelectedText();
            ++m_viewportJump;
        } else if (!more) {
            m_searchRevealPending = false;
        }
    }
    requestPresentation(false);
    if (more) m_searchTimer->start(0);
}

} // namespace span::terminal
