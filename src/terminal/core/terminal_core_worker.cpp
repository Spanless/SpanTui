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
constexpr qsizetype kWorkerOutputSliceBytes = 32 * 1024;
constexpr qsizetype kWorkerOutputBudgetBytes = 512 * 1024;
constexpr qint64 kWorkerOutputBudgetMs = 2;
constexpr qint64 kActivitySignalIntervalMs = 250;
constexpr qsizetype kMaximumObservedCsiBytes = 256;
constexpr int kAutoscrollIntervalMs = 50;
constexpr int kCompressIdleMs = 10'000;
constexpr int kOverscanSettleMs = 150;
constexpr int kBackgroundPublishIdleMs = 250;
constexpr int kSelectionSyncDebounceMs = 150;
constexpr int kSearchThrottleMs = 50;
constexpr qint64 kMaxPresentDelayMs = 60'000;
constexpr int kPasteUtf16UnitsPerSlice = 4096;
constexpr qsizetype kPasteQueueResumeBytes = 768 * 1024;
constexpr int kMaximumPendingPasteUtf16Units = 16 * 1024 * 1024;
// Holds largest base64 OSC 5522 pasted image plus framing.
constexpr qsizetype kMaximumPendingEngineWriteBytes = kPasteImageMaxBytes * 3 / 2;
// Slice engine writes below backend's 1 MiB per-write cap.
constexpr qsizetype kEngineWriteSliceBytes = 64 * 1024;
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
            // Malformed/oversized CSI: emit verbatim and re-scan terminating byte as potential ESC.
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
    m_presentTimer->setTimerType(m_rendererActive ? Qt::PreciseTimer : Qt::CoarseTimer);
    connect(m_presentTimer, &QTimer::timeout, this, [this]() { schedulePresentation(true); });
    m_searchTimer = new QTimer(this);
    m_searchTimer->setSingleShot(true);
    connect(m_searchTimer, &QTimer::timeout, this, &TerminalCoreWorker::searchStep);
    m_autoscrollTimer = new QTimer(this);
    m_autoscrollTimer->setInterval(kAutoscrollIntervalMs);
    connect(m_autoscrollTimer, &QTimer::timeout, this, &TerminalCoreWorker::autoscrollTick);
    m_compressTimer = new QTimer(this);
    m_compressTimer->setSingleShot(true);
    m_compressTimer->setTimerType(Qt::CoarseTimer);
    connect(m_compressTimer, &QTimer::timeout, this, [this]() {
        if (!m_engine) return;
        const qint64 elapsed = m_lastCompressActivityMs >= 0 ? nowMs() - m_lastCompressActivityMs : kCompressIdleMs;
        if (elapsed < kCompressIdleMs) {
            m_compressTimer->start(int(kCompressIdleMs - elapsed));
            return;
        }
        m_engine->compressHistory(!m_rendererActive);
    });
    m_overscanTimer = new QTimer(this);
    m_overscanTimer->setSingleShot(true);
    m_overscanTimer->setInterval(kOverscanSettleMs);
    connect(m_overscanTimer, &QTimer::timeout, this, [this]() {
        if (!m_engine || !m_rendererActive) return;
        m_engine->setWideOverscan(true);
        requestPresentation(false);
    });
    m_pasteTimer = new QTimer(this);
    m_pasteTimer->setSingleShot(true);
    connect(m_pasteTimer, &QTimer::timeout, this, &TerminalCoreWorker::drainPaste);
    m_engineWriteTimer = new QTimer(this);
    m_engineWriteTimer->setSingleShot(true);
    connect(m_engineWriteTimer, &QTimer::timeout, this, &TerminalCoreWorker::drainEngineWrites);
    m_selectionSyncTimer = new QTimer(this);
    m_selectionSyncTimer->setSingleShot(true);
    m_selectionSyncTimer->setTimerType(Qt::CoarseTimer);
    connect(m_selectionSyncTimer, &QTimer::timeout, this, [this]() {
        if (m_selectionTextDirty) {
            syncSelectedText();
        }
    });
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
    engine->setWideOverscan(m_rendererActive);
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

void TerminalCoreWorker::shutdown()
{
    m_shuttingDown = true;
    m_backgroundImmediateRequested = false;
    m_lastBackgroundActivityMs.reset();
    m_lastCompressActivityMs = -1;
    m_searchMatchesDirty = false;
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

    // Producer already stopped; drains remaining tail and releases final wake reservation.
    QByteArray bytes;
    while (m_outputQueue && m_outputQueue->take(&bytes, kWorkerOutputSliceBytes)) {
        processOutput(bytes);
    }
    if (m_outputQueue) {
        m_outputQueue->finishWake();
    }

    const QByteArray incompleteControl = m_protocolParser.flushPending();
    if (!incompleteControl.isEmpty()) {
        // Flush incomplete control bytes and cancel with CAN (0x18).
        m_engine->feed(incompleteControl);
        m_engine->feed(QByteArrayView("\x18", 1));
        if (m_selectionCacheActive || m_selectionTextDirty) {
            m_selectionTextDirty = true;
        }
    }
    if (m_selectionTextDirty) {
        syncSelectedText();
    }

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
        // Restore previous engine on failure so session doesn't silently drop input.
        m_engine = std::move(previous);
        emit transportEpochFailed();
        return;
    }
    previous.reset();
    ++m_transportEpoch;
    m_protocolParser = {};
    m_pasteActive = false;
    m_pasteBracketed = false;
    m_backgroundImmediateRequested = false;
    m_lastBackgroundActivityMs.reset();
    m_lastCompressActivityMs = -1;
    m_lastSearchStatus = {};
    m_searchMatchesDirty = false;
    m_scheduler.resetProtocol();
    ++m_liveFullRefreshRevision;
    ++m_viewportJump;
    markDirty();
    if (m_frameStore)
        m_frameStore->discardNotification();
    clearSelectedTextCache();
    emit titleChanged(QString(), m_inputToken);
    // Publish blank frame immediately so stale snapshot doesn't accept early input.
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
    // Unbudgeted drain so queued host events emit before later posts.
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
    m_scheduler.outputConsumed(nowMs(), endsWrite);
    return bytes.size();
}

void TerminalCoreWorker::finishConsumingOutput(qsizetype processed)
{
    if (processed == 0) return;
    schedulePresentation();
    if (!m_searchNeedle.isEmpty()) m_searchMatchesDirty = true;
    scheduleSearchStep(kSearchThrottleMs);
    m_lastCompressActivityMs = nowMs();
    if (m_compressTimer && !m_compressTimer->isActive()) {
        m_compressTimer->start(kCompressIdleMs);
    }
}

void TerminalCoreWorker::processOutput(const QByteArray &bytes)
{
    if (!m_engine || bytes.isEmpty()) return;
    m_receivedOutputBytes += quint64(bytes.size());
    m_lastBackgroundActivityMs = nowMs();
    m_protocolParser.scan(bytes, [this](const SynchronizedUpdateSpan &span) {
        if (!span.bytes.isEmpty()) {
            m_engine->feed(span.bytes);
            if (m_selectionCacheActive || m_selectionTextDirty) {
                m_selectionTextDirty = true;
                scheduleSelectionSync(false);
            }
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

void TerminalCoreWorker::handleBoundary(SynchronizedUpdateBoundary boundary)
{
    switch (boundary) {
    case SynchronizedUpdateBoundary::None:
        return;
    case SynchronizedUpdateBoundary::RedrawBegin:
        // ED3 starts a whole-transcript reprint (e.g. omp/pi-tui without DEC 2026).
        m_scheduler.redrawBegin(nowMs());
        return;
    case SynchronizedUpdateBoundary::Begin: m_scheduler.synchronizedBegin(nowMs()); return;
    case SynchronizedUpdateBoundary::End:
        // Publish inline at 2026 end before parsing subsequent bytes in the same write.
        m_scheduler.synchronizedEnd(nowMs());
        schedulePresentation(true);
        return;
    }
}

int TerminalCoreWorker::frameIntervalMs() const
{
    const int interactive = std::max(
        1, int(std::ceil(1000.0 / std::clamp(m_maximumFramesPerSecond, kMinimumFrameRate, kMaximumFrameRate))));
    if (!m_rendererActive) {
        return std::max(interactive, kBackgroundPublishIdleMs);
    }
    return interactive;
}

void TerminalCoreWorker::requestPresentation(bool immediate)
{
    markDirty();
    if (immediate) {
        m_backgroundImmediateRequested = true;
        m_scheduler.requestImmediate();
    } else if (!m_rendererActive) {
        m_lastBackgroundActivityMs = nowMs();
    }
    schedulePresentation();
}

void TerminalCoreWorker::schedulePresentation(bool publishInline)
{
    if (!m_initialized || m_shuttingDown || !m_presentTimer) return;
    const qint64 now = nowMs();
    const bool outputPending = m_outputQueue && m_outputQueue->size() > 0;
    const TerminalPresentationScheduler::Decision decision = m_scheduler.evaluate(now, outputPending);
    if (decision.released == TerminalPresentationScheduler::Release::SynchronizedStall) {
        // Unclosed DEC 2026 must not stall later frames.
        qCWarning(terminalProtocolLog) << "PTY synchronized update received no bytes for" << kSynchronizedStallMs
                                       << "ms before its reset; releasing presentation";
    }
    if (decision.publish && !m_rendererActive && !m_backgroundImmediateRequested) {
        // Pause background snapshot extraction during streaming; publish once after brief idle.
        if (outputPending) m_lastBackgroundActivityMs = now;
        const qint64 idleAt = m_lastBackgroundActivityMs ? *m_lastBackgroundActivityMs + kBackgroundPublishIdleMs : now;
        if (now < idleAt) {
            if (!m_presentTimer->isActive()) {
                m_presentTimer->start(int(std::clamp<qint64>(idleAt - now, 1, kBackgroundPublishIdleMs)));
            }
            return;
        }
    }
    if (decision.publish && !publishInline && outputPending) {
        // Defer via zero-timer to coalesce queued writes into one frame.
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
    m_presentTimer->start(int(std::clamp<qint64>(decision.recheckAtMs - now, 0, kMaxPresentDelayMs)));
}

void TerminalCoreWorker::publishSnapshot()
{
    if (!ensureInitialized() || !m_scheduler.dirty() || m_scheduler.deferred()) {
        return;
    }

    TerminalFrameSnapshot snapshot;
    snapshot.frame = m_engine->frame();
    if (!snapshot.frame.hasSelection) {
        if (m_selectionCacheActive || m_selectionTextDirty) {
            clearSelectedTextCache();
        }
    } else if (m_selectionTextDirty || !m_selectionCacheActive) {
        syncSelectedText();
    }
    snapshot.search = m_engine->searchStatus();
    m_lastSearchStatus = snapshot.search;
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
    m_backgroundImmediateRequested = false;
    m_lastBackgroundActivityMs.reset();
    m_pendingForcedCut = false;
    if (!needsNotification) {
        return;
    }
    if (m_rendererActive) {
        if (!m_frameStore || !m_frameStore->deliverDirect()) {
            emit frameAvailable();
        }
    } else {
        if (m_frameStore) {
            m_frameStore->discardNotification();
        }
    }
}

void TerminalCoreWorker::setRenderConsumer(bool active, int maximumFramesPerSecond)
{
    if (active && !ensureInitialized()) return;
    const bool wasActive = m_rendererActive;
    const int previousRate = m_maximumFramesPerSecond;
    m_rendererActive = active;
    m_maximumFramesPerSecond = std::clamp(maximumFramesPerSecond, kMinimumFrameRate, kMaximumFrameRate);
    m_scheduler.setFrameIntervalMs(frameIntervalMs());
    if (m_presentTimer) {
        m_presentTimer->setTimerType(active ? Qt::PreciseTimer : Qt::CoarseTimer);
    }
    TerminalViewportTrace::record(m_sessionId, QStringLiteral("core-consumer"),
        {{QStringLiteral("active"), active}, {QStringLiteral("wasActive"), wasActive},
         {QStringLiteral("snapshotDirty"), m_scheduler.dirty()},
         {QStringLiteral("epoch"), qint64(m_viewportEpoch)},
         {QStringLiteral("sequence"), qint64(m_sequence)}});
    if (!active) {
        if (m_presentTimer) m_presentTimer->stop();
        if (m_overscanTimer) m_overscanTimer->stop();
        if (m_engine) m_engine->setWideOverscan(false);
        if (wasActive) m_lastBackgroundActivityMs = nowMs();
        if (m_frameStore) m_frameStore->discardNotification();
        schedulePresentation();
        return;
    }
    if (!wasActive) {
        if (m_overscanTimer) m_overscanTimer->stop();
        if (m_engine) m_engine->setWideOverscan(true);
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
    // Resize core engine BEFORE requestResize(process) so child repaints parse on the new grid.
    m_engine->resize(columns, rows);
    if (m_selectionCacheActive || m_selectionTextDirty) {
        m_selectionTextDirty = true;
        scheduleSelectionSync(true);
    }
    ++m_liveFullRefreshRevision;
    ++m_viewportJump;
    requestPresentation(true);
    m_scheduler.repaintExpected(nowMs());
    if (m_process) m_process->requestResize(columns, rows);
}

void TerminalCoreWorker::clearDisplay()
{
    if (!ensureInitialized()) return;
    m_engine->clearDisplay();
    if (m_selectionCacheActive || m_selectionTextDirty) {
        syncSelectedText();
    }
    ++m_viewportJump;
    requestPresentation(true);
    if (!m_searchNeedle.isEmpty()) m_searchMatchesDirty = true;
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
        // Close bracketed paste with live userSerial so interrupt() doesn't drop the closing marker.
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
        // Mode 5522 paste event is a request, not a bracket to close on interrupt.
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
    if (!m_rendererActive) {
        m_overscanTimer->stop();
        m_engine->setWideOverscan(false);
        return;
    }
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
    if (event.kind == TerminalSelectionEvent::Kind::Drag) {
        m_selectionTextDirty = true;
        scheduleSelectionSync(true);
    } else {
        syncSelectedText();
    }
    if (autoscroll && !m_autoscrollTimer->isActive()) m_autoscrollTimer->start();
    if (!autoscroll) m_autoscrollTimer->stop();
    requestPresentation(event.kind != TerminalSelectionEvent::Kind::Drag);
}

void TerminalCoreWorker::autoscrollTick()
{
    if (!m_engine || !m_engine->selectionAutoscrollTick()) {
        m_autoscrollTimer->stop();
        return;
    }
    m_selectionTextDirty = true;
    scheduleSelectionSync(false);
    ++m_viewportJump;
    requestPresentation(true);
}

void TerminalCoreWorker::scheduleSelectionSync(bool restart)
{
    if (!m_selectionSyncTimer) return;
    if (restart || !m_selectionSyncTimer->isActive()) {
        m_selectionSyncTimer->start(kSelectionSyncDebounceMs);
    }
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
    if (m_selectionSyncTimer) {
        m_selectionSyncTimer->stop();
    }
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
    if (m_selectionSyncTimer) {
        m_selectionSyncTimer->stop();
    }
    if (m_frameStore) {
        m_frameStore->setSelectedText(QString());
    }
}

void TerminalCoreWorker::setSearchNeedle(const QString &needle)
{
    m_searchNeedle = needle;
    m_searchRevealPending = !needle.isEmpty();
    m_searchMatchesDirty = false;
    m_lastSearchStatus = {};
    if (needle.isEmpty() && m_searchTimer) m_searchTimer->stop();
    if (!ensureInitialized()) return;
    m_engine->setSearchNeedle(needle);
    requestPresentation(true);
    scheduleSearchStep(0);
}

void TerminalCoreWorker::selectSearchMatch(bool newer)
{
    if (!ensureInitialized() || m_searchNeedle.isEmpty()) return;
    m_searchRevealPending = false;
    m_engine->advanceSearch();
    m_engine->selectSearchMatch(newer);
    syncSelectedText();
    ++m_viewportJump;
    requestPresentation(true);
    scheduleSearchStep(0);
}

void TerminalCoreWorker::scheduleSearchStep(int delayMs)
{
    if (m_searchNeedle.isEmpty() || !m_searchTimer) return;
    if (delayMs == 0) {
        m_searchTimer->start(0);
    } else if (!m_searchTimer->isActive()) {
        m_searchTimer->start(delayMs);
    }
}

void TerminalCoreWorker::searchStep()
{
    if (!m_engine || m_searchNeedle.isEmpty()) return;
    const bool more = m_engine->advanceSearch();
    bool revealed = false;
    TerminalSearchStatus status = m_engine->searchStatus();
    if (m_searchRevealPending) {
        if (status.total > 0) {
            m_searchRevealPending = false;
            m_engine->selectSearchMatch(false);
            syncSelectedText();
            ++m_viewportJump;
            revealed = true;
            status = m_engine->searchStatus();
        } else if (!more) {
            m_searchRevealPending = false;
        }
    }
    const bool statusChanged = status.needle != m_lastSearchStatus.needle || status.total != m_lastSearchStatus.total
        || status.selected != m_lastSearchStatus.selected || status.complete != m_lastSearchStatus.complete;
    const bool matchesRefreshed = !more && std::exchange(m_searchMatchesDirty, false);
    if (revealed || statusChanged || matchesRefreshed) {
        m_lastSearchStatus = std::move(status);
        requestPresentation(false);
    }
    if (more) m_searchTimer->start(0);
}

} // namespace span::terminal
