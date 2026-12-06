#include "terminal/api/terminal_process.h"
#include "terminal/core/terminal_color.h"
#include "terminal/core/terminal_core_worker.h"
#include "terminal/render/terminal_ime_anchor_resolver.h"
#include "terminal/shared/terminal_frame_store.h"
#include "terminal/shared/terminal_output_queue.h"

#include <QTest>

#include <cmath>
#include <memory>
#include <utility>

using namespace span::terminal;

namespace {

struct ProtocolEvent {
    qsizetype offset = 0;
    SynchronizedUpdateBoundary boundary = SynchronizedUpdateBoundary::None;
    std::optional<bool> win32Input;
    int modifyOtherKeys = -1;

    bool operator==(const ProtocolEvent &other) const
    {
        return offset == other.offset && boundary == other.boundary && win32Input == other.win32Input
            && modifyOtherKeys == other.modifyOtherKeys;
    }
};

struct ScannerTrace {
    QByteArray bytes;
    QVector<ProtocolEvent> events;

    bool operator==(const ScannerTrace &other) const { return bytes == other.bytes && events == other.events; }
};

ScannerTrace scanPieces(const QList<QByteArray> &pieces)
{
    SynchronizedUpdateParser parser;
    ScannerTrace trace;
    for (const QByteArray &piece : pieces) {
        parser.scan(piece, [&](const SynchronizedUpdateSpan &span) {
            if (!span.bytes.isEmpty()) {
                trace.bytes.append(span.bytes.data(), span.bytes.size());
            }
            if (span.boundaryAfter != SynchronizedUpdateBoundary::None || span.win32InputAfter.has_value()
                || span.modifyOtherKeysAfter >= 0) {
                trace.events.push_back(
                    {trace.bytes.size(), span.boundaryAfter, span.win32InputAfter, span.modifyOtherKeysAfter});
            }
        });
    }
    trace.bytes += parser.flushPending();
    return trace;
}

ScannerTrace scanWhole(const QByteArray &bytes)
{
    return scanPieces({bytes});
}

QList<QByteArray> singleBytePieces(const QByteArray &bytes)
{
    QList<QByteArray> pieces;
    pieces.reserve(bytes.size());
    for (qsizetype index = 0; index < bytes.size(); ++index) {
        pieces.append(bytes.mid(index, 1));
    }
    return pieces;
}

constexpr qsizetype kBackendBudgetBytes = 1024 * 1024;

TerminalPasteOffer textOffer(const QByteArray &text)
{
    return {{{QByteArrayLiteral("text/plain"), text}}, {}};
}

class StallableProcess final : public TerminalProcess {
public:
    bool start(const StartOptions &, OutputCallback, ExitCallback, QString *) override { return true; }
    bool write(const QByteArray &bytes, TerminalInputKind = TerminalInputKind::User) override
    {
        if (!m_acceptWrites || m_unread.size() + bytes.size() > kBackendBudgetBytes) return false;
        m_unread += bytes;
        written += std::exchange(m_unread, {});
        return true;
    }
    bool cancelPendingWritesAndInterrupt() override
    {
        m_unread.clear();
        written.append(char(0x03));
        return true;
    }
    void requestResize(int, int) override {}
    void stop() override {}
    bool isRunning() const override { return true; }
    qsizetype pendingWriteBytes() const override { return m_unread.size(); }
    quint32 processId() const override { return 42; }
    QList<quint32> jobProcessIds() const override { return {}; }

    void setAcceptWrites(bool accept) { m_acceptWrites = accept; }

    QByteArray written;

private:
    QByteArray m_unread;
    bool m_acceptWrites = true;
};

class CoreInputHarness final {
public:
    CoreInputHarness() : worker(QStringLiteral("input"), 40, 5, 100, m_queue, std::make_shared<TerminalFrameStore>())
    {
        m_queue->open();
        worker.setInputEpoch(m_epoch);
        worker.initialize();
        worker.attachProcess(process, 40, 5);
        QObject::connect(&worker, &TerminalCoreWorker::pasteDeclined,
                         [this](const QString &message) { errors.append(message); });
        QObject::connect(&worker, &TerminalCoreWorker::inputErrorOccurred,
                         [this](const QString &message) { errors.append(message); });
    }
    ~CoreInputHarness() { worker.shutdown(); }

    void childWrites(const QByteArray &bytes)
    {
        m_queue->append(bytes);
        worker.drainOutput();
    }

    void type(const QString &text)
    {
        worker.executeInput({m_epoch, m_epoch->userSerial.load(), TerminalInputKind::User},
                            [text](TerminalCoreWorker *core) { core->sendText(text); });
    }

    void pressKey(const QString &text)
    {
        const TerminalKeyStroke stroke = TerminalKeyStroke::character(text, Qt::NoModifier, TerminalKeyEvent::Press);
        worker.executeInput({m_epoch, m_epoch->userSerial.load(), TerminalInputKind::User},
                            [stroke](TerminalCoreWorker *core) { core->sendKeyStroke(stroke); });
    }

    void paste(const QString &text, const TerminalPasteOffer &offer = {})
    {
        worker.executeInput({m_epoch, m_epoch->userSerial.load(), TerminalInputKind::User},
                            [text, offer](TerminalCoreWorker *core) { core->paste(text, offer); });
    }

    void interrupt()
    {
        m_epoch->userSerial.fetch_add(1, std::memory_order_acq_rel);
        worker.cancelQueuedInput(false);
        process->cancelPendingWritesAndInterrupt();
    }

    QByteArray &written() { return process->written; }

    std::shared_ptr<StallableProcess> process = std::make_shared<StallableProcess>();
    QStringList errors;

private:
    std::shared_ptr<TerminalOutputQueue> m_queue = std::make_shared<TerminalOutputQueue>();
    std::shared_ptr<TerminalInputEpoch> m_epoch = std::make_shared<TerminalInputEpoch>();

public:
    TerminalCoreWorker worker;
};

} // namespace

class TerminalCoreWorkerTest final : public QObject {
    Q_OBJECT

private slots:
    void forceEndsStalledSynchronizedUpdateSoLaterFramesPublish();
    void keysTypedDuringMultiSlicePasteFollowClosingBracket();
    void interruptRevokesBackedUpUserWritesWithoutDroppingProtocolReplies();
    void protocolScannerMatchesChunkedAndWholeStreams();
    void backgroundWorkerDefersStreamingSnapshotsUntilIdleOrReattach();
    void backgroundWorkerPublishesInitialDirtyStateWithoutStalling();
    void selectionSyncsWithPublishedFrameAndTracksUpdates();
    void cursorResolverSplitsVisualCursorFromReverseVideoImeAnchor();
    void colorLuminanceLutMatchesFormulaAndPreservesContrastFloor();
    void outputQueueChunkedTakePreservesWriteBoundariesAndBackpressureHysteresis();
    void searchStepPublishesMatchesAcrossStreamingOutput();
};

void TerminalCoreWorkerTest::forceEndsStalledSynchronizedUpdateSoLaterFramesPublish()
{
    auto queue = std::make_shared<TerminalOutputQueue>();
    auto store = std::make_shared<TerminalFrameStore>();
    QVERIFY(queue->open() || queue->size() == 0);

    TerminalCoreWorker worker(QStringLiteral("stalled-sync"), 20, 4, 64, queue, store);
    worker.initialize();
    worker.setRenderConsumer(true, 60);
    QTRY_VERIFY_WITH_TIMEOUT(store->latest().sequence > 0, 2000);
    const quint64 baseline = store->latest().sequence;
    QVERIFY(store->acknowledgeNotification(baseline) == FrameNotificationDisposition::Released);

    const QByteArray braille = QString::fromUtf8(u8"⣿").toUtf8();
    queue->append(QByteArrayLiteral("\x1b[?2026h\x1b[H\x1b[38;2;10;20;30m") + braille);
    worker.drainOutput();

    QTRY_VERIFY_WITH_TIMEOUT(store->latest().sequence > baseline, 2000);
    QCOMPARE(store->latest().frame.lines.first().cells.first().style.foreground.toQColor(), QColor(10, 20, 30));

    QTest::failOnWarning("PTY sent synchronized-update end without a begin");
    queue->append(QByteArrayLiteral("\x1b[?2026l"));
    worker.drainOutput();

    const quint64 afterForce = store->latest().sequence;
    QVERIFY(store->acknowledgeNotification(afterForce) == FrameNotificationDisposition::Released);
    queue->append(QByteArrayLiteral("\x1b[?2026h\x1b[H\x1b[38;2;200;100;50m") + braille
                  + QByteArrayLiteral("\x1b[?2026l"));
    worker.drainOutput();
    QTRY_VERIFY_WITH_TIMEOUT(store->latest().sequence > afterForce, 2000);
    QCOMPARE(store->latest().frame.lines.first().cells.first().style.foreground.toQColor(), QColor(200, 100, 50));
    worker.shutdown();
}

void TerminalCoreWorkerTest::keysTypedDuringMultiSlicePasteFollowClosingBracket()
{
    CoreInputHarness harness;
    harness.childWrites("\x1b[?2004h");

    const QString largePaste(5000, QLatin1Char('A'));
    harness.paste(largePaste, textOffer(largePaste.toUtf8()));
    harness.pressKey(QStringLiteral("1"));
    harness.type(QStringLiteral("23"));
    harness.pressKey(QStringLiteral("4"));
    QVERIFY(!harness.written().contains("\x1b[201~"));
    QVERIFY(!harness.written().contains('1'));

    const QByteArray expected =
        QByteArrayLiteral("\x1b[200~") + QByteArray(5000, 'A') + QByteArrayLiteral("\x1b[201~1234");
    QTRY_COMPARE_WITH_TIMEOUT(harness.written(), expected, 2000);
    QCOMPARE(harness.errors, QStringList());
}

void TerminalCoreWorkerTest::interruptRevokesBackedUpUserWritesWithoutDroppingProtocolReplies()
{
    CoreInputHarness harness;
    harness.process->setAcceptWrites(false);

    harness.type(QStringLiteral("backed-up-old"));
    harness.childWrites("\x1b[5n");
    QCOMPARE(harness.written(), QByteArray());

    harness.interrupt();
    harness.process->setAcceptWrites(true);

    QTRY_VERIFY_WITH_TIMEOUT(harness.written().contains("\x1b[0n"), 1000);
    QVERIFY(harness.written().startsWith(QByteArray(1, char(0x03))));
    QVERIFY(!harness.written().contains("old"));

    harness.type(QStringLiteral("new"));
    QVERIFY(harness.written().endsWith("new"));
}

void TerminalCoreWorkerTest::protocolScannerMatchesChunkedAndWholeStreams()
{
    const QByteArray sample = QByteArrayLiteral("plain\x1b[31mred\x1b[3J\x1b[?2026hbody\x1b[?2026l\x1b[?1004;2026h"
                                                "\x1b[?9001h\x1b[?9001l\x1b[>4;2m\x1b[>4m\x1b[?\x07\x1b[\x1b[?2026l");
    const ScannerTrace whole = scanWhole(sample);
    QCOMPARE(whole.bytes, sample);
    QCOMPARE(whole.events.size(), 9);
    QCOMPARE(whole.events.at(0).boundary, SynchronizedUpdateBoundary::RedrawBegin);
    QCOMPARE(whole.events.at(1).boundary, SynchronizedUpdateBoundary::Begin);
    QCOMPARE(whole.events.at(2).boundary, SynchronizedUpdateBoundary::End);
    QCOMPARE(whole.events.at(3).boundary, SynchronizedUpdateBoundary::Begin);
    QVERIFY(whole.events.at(4).win32Input.has_value());
    QCOMPARE(*whole.events.at(4).win32Input, true);
    QVERIFY(whole.events.at(5).win32Input.has_value());
    QCOMPARE(*whole.events.at(5).win32Input, false);
    QCOMPARE(whole.events.at(6).modifyOtherKeys, 2);
    QCOMPARE(whole.events.at(7).modifyOtherKeys, 0);
    QCOMPARE(whole.events.at(8).boundary, SynchronizedUpdateBoundary::End);
    QCOMPARE(scanPieces(singleBytePieces(sample)), whole);
}

void TerminalCoreWorkerTest::backgroundWorkerDefersStreamingSnapshotsUntilIdleOrReattach()
{
    auto queue = std::make_shared<TerminalOutputQueue>();
    auto store = std::make_shared<TerminalFrameStore>();
    QVERIFY(queue->open() || queue->size() == 0);

    TerminalCoreWorker worker(QStringLiteral("background"), 20, 4, 64, queue, store);
    worker.initialize();

    queue->append(QByteArrayLiteral("row\r\n").repeated(12));
    worker.drainOutput();
    QCOMPARE(store->latest().sequence, quint64(0));

    QTRY_VERIFY_WITH_TIMEOUT(store->latest().sequence > 0, 1500);
    const TerminalFrameSnapshot idleSnapshot = store->latest();
    QVERIFY(idleSnapshot.frame.lines.size() <= idleSnapshot.frame.rows + 2);

    queue->append(QByteArrayLiteral("more\r\n"));
    worker.drainOutput();
    QCOMPARE(store->latest().sequence, idleSnapshot.sequence);

    worker.setRenderConsumer(true, 60);
    const TerminalFrameSnapshot attachedSnapshot = store->latest();
    QVERIFY(attachedSnapshot.sequence > idleSnapshot.sequence);
    QVERIFY(attachedSnapshot.frame.lines.size() > attachedSnapshot.frame.rows + 2);
    worker.shutdown();
}

void TerminalCoreWorkerTest::backgroundWorkerPublishesInitialDirtyStateWithoutStalling()
{
    auto queue = std::make_shared<TerminalOutputQueue>();
    auto store = std::make_shared<TerminalFrameStore>();
    QVERIFY(queue->open() || queue->size() == 0);

    TerminalCoreWorker worker(QStringLiteral("background-initial"), 20, 4, 64, queue, store);
    worker.initialize();
    worker.setRenderConsumer(false, 60);
    QTRY_VERIFY_WITH_TIMEOUT(store->latest().sequence > 0, 500);
    worker.shutdown();
}

void TerminalCoreWorkerTest::selectionSyncsWithPublishedFrameAndTracksUpdates()
{
    auto queue = std::make_shared<TerminalOutputQueue>();
    auto store = std::make_shared<TerminalFrameStore>();
    QVERIFY(queue->open() || queue->size() == 0);

    TerminalCoreWorker worker(QStringLiteral("selection"), 20, 4, 64, queue, store);
    worker.initialize();
    worker.setCellPixelSize(QSize(10, 20));
    worker.setRenderConsumer(true, 60);
    queue->append(QByteArrayLiteral("alpha beta\r\n"));
    worker.drainOutput();
    QTRY_VERIFY_WITH_TIMEOUT(store->latest().sequence > 1, 1000);

    TerminalSelectionEvent press;
    press.kind = TerminalSelectionEvent::Kind::Press;
    press.row = 0;
    press.column = 0;
    press.offset = 0;
    press.x = 2.5;
    press.y = 10.0;
    press.timeMs = 100;
    worker.selectionEvent(press);

    TerminalSelectionEvent drag = press;
    drag.kind = TerminalSelectionEvent::Kind::Drag;
    drag.column = 5;
    drag.x = 52.5;
    drag.timeMs = 110;
    worker.selectionEvent(drag);
    if (!store->latest().frame.hasSelection) {
        QCOMPARE(store->selectedText(), QString());
    }
    QTRY_VERIFY_WITH_TIMEOUT(store->latest().frame.hasSelection, 1000);
    QCOMPARE(store->selectedText(), QStringLiteral("alpha"));

    const quint64 afterFirstDrag = store->latest().sequence;
    TerminalSelectionEvent extend = drag;
    extend.column = 10;
    extend.x = 102.5;
    extend.timeMs = 115;
    worker.selectionEvent(extend);
    QTRY_VERIFY_WITH_TIMEOUT(store->latest().sequence > afterFirstDrag, 1000);
    QCOMPARE(store->selectedText(), QStringLiteral("alpha beta"));

    TerminalSelectionEvent release = extend;
    release.kind = TerminalSelectionEvent::Kind::Release;
    release.timeMs = 120;
    worker.selectionEvent(release);
    QCOMPARE(store->selectedText(), QStringLiteral("alpha beta"));

    worker.selectAll();
    QVERIFY(store->selectedText().contains(QStringLiteral("alpha beta")));

    worker.clearSelection();
    QCOMPARE(store->selectedText(), QString());
    worker.shutdown();
}

void TerminalCoreWorkerTest::cursorResolverSplitsVisualCursorFromReverseVideoImeAnchor()
{
    Frame frame;
    frame.columns = 6;
    frame.rows = 3;
    frame.viewportRow = 0;
    frame.cursor.row = 0;
    frame.cursor.column = 2;
    frame.cursor.visible = false;
    frame.lines.resize(3);
    frame.lines[0].cells.resize(6);
    frame.lines[1].cells.resize(6);
    frame.lines[2].cells.resize(6);
    frame.lines[1].cells[3].style.setReverse(true);

    QVERIFY(!TerminalCursorResolver::resolveVisualCursor(frame, 1, true).has_value());
    const TerminalImeAnchor reverseAnchor = TerminalCursorResolver::resolveImeAnchor(frame, 1, true);
    QCOMPARE(reverseAnchor.source, TerminalImeAnchorSource::ReverseVideoCell);
    QCOMPARE(reverseAnchor.cursor.row, 1);
    QCOMPARE(reverseAnchor.cursor.column, 3);

    frame.cursor.row = -1;
    frame.cursor.column = -1;
    const TerminalImeAnchor offscreenHiddenAnchor = TerminalCursorResolver::resolveImeAnchor(frame, 1, true);
    QCOMPARE(offscreenHiddenAnchor.source, TerminalImeAnchorSource::ReverseVideoCell);
    QCOMPARE(offscreenHiddenAnchor.cursor.row, 1);
    QCOMPARE(offscreenHiddenAnchor.cursor.column, 3);
    frame.cursor.row = 0;
    frame.cursor.column = 2;

    frame.lines[2].cells[4].style.setReverse(true);
    QVERIFY(!TerminalCursorResolver::resolveImeAnchor(frame, 1, true).isValid());

    frame.cursor.visible = true;
    const std::optional<Cursor> visual = TerminalCursorResolver::resolveVisualCursor(frame, 1, true);
    QVERIFY(visual.has_value());
    QCOMPARE(visual->row, 0);
    QCOMPARE(visual->column, 2);
    const TerminalImeAnchor protocolAnchor = TerminalCursorResolver::resolveImeAnchor(frame, 1, true);
    QCOMPARE(protocolAnchor.source, TerminalImeAnchorSource::ProtocolCursor);
    QCOMPARE(protocolAnchor.cursor.row, 0);
    QCOMPARE(protocolAnchor.cursor.column, 2);
}

void TerminalCoreWorkerTest::colorLuminanceLutMatchesFormulaAndPreservesContrastFloor()
{
    QCOMPARE(relativeLuminance(QColor(0, 0, 0)), 0.0);
    QCOMPARE(relativeLuminance(QColor(255, 255, 255)), 1.0);

    const QColor darkSample(10, 5, 0);
    const qreal expectedDark =
        0.2126 * (qreal(darkSample.redF()) / 12.92) + 0.7152 * (qreal(darkSample.greenF()) / 12.92);
    QCOMPARE(relativeLuminance(darkSample), expectedDark);

    const QColor midSample(128, 64, 192);
    const qreal expectedMid = 0.2126 * std::pow((qreal(midSample.redF()) + 0.055) / 1.055, 2.4)
        + 0.7152 * std::pow((qreal(midSample.greenF()) + 0.055) / 1.055, 2.4)
        + 0.0722 * std::pow((qreal(midSample.blueF()) + 0.055) / 1.055, 2.4);
    QCOMPARE(relativeLuminance(midSample), expectedMid);

    const QColor adjusted = ensureMinimumContrast(QColor(30, 30, 30), QColor(20, 20, 20));
    QVERIFY(contrastRatio(adjusted, QColor(20, 20, 20)) >= kMinimumReadableContrast);
}

void TerminalCoreWorkerTest::outputQueueChunkedTakePreservesWriteBoundariesAndBackpressureHysteresis()
{
    TerminalOutputQueue queue;
    QVERIFY(!queue.open());
    QVERIFY(queue.append(QByteArrayLiteral("abc"), false));
    QVERIFY(queue.append(QByteArrayLiteral("def"), true));
    QVERIFY(queue.append(QByteArrayLiteral("ghij"), true));
    QCOMPARE(queue.size(), qsizetype(10));

    QByteArray taken;
    bool endsWrite = true;
    QVERIFY(queue.take(&taken, 4, &endsWrite));
    QCOMPARE(taken, QByteArrayLiteral("abcd"));
    QVERIFY(!endsWrite);

    QVERIFY(queue.take(&taken, 10, &endsWrite));
    QCOMPARE(taken, QByteArrayLiteral("ef"));
    QVERIFY(endsWrite);

    QVERIFY(queue.take(&taken, 10, &endsWrite));
    QCOMPARE(taken, QByteArrayLiteral("ghij"));
    QVERIFY(endsWrite);
    QCOMPARE(queue.size(), qsizetype(0));

    int spaceNotifications = 0;
    queue.setSpaceCallback([&spaceNotifications]() { ++spaceNotifications; });
    const qsizetype half = kOutputQueueMaximumBytes / 2;
    bool backpressured = true;
    QVERIFY(queue.tryAppend(QByteArray(half, 'a'), false, &backpressured));
    QVERIFY(!backpressured);
    QVERIFY(!queue.isBackpressured());

    QVERIFY(queue.tryAppend(QByteArray(half + 128, 'b'), true, &backpressured));
    QVERIFY(backpressured);
    QVERIFY(queue.isBackpressured());

    QVERIFY(queue.take(&taken, 64, &endsWrite));
    QCOMPARE(taken.size(), qsizetype(64));
    QVERIFY(queue.isBackpressured());
    QCOMPARE(spaceNotifications, 0);

    QVERIFY(queue.take(&taken, half + 64, &endsWrite));
    QCOMPARE(queue.size(), half);
    QVERIFY(!queue.isBackpressured());
    QCOMPARE(spaceNotifications, 1);

    queue.clearSpaceCallback();
    queue.close();
}

void TerminalCoreWorkerTest::searchStepPublishesMatchesAcrossStreamingOutput()
{
    auto queue = std::make_shared<TerminalOutputQueue>();
    auto store = std::make_shared<TerminalFrameStore>();
    QVERIFY(queue->open() || queue->size() == 0);

    TerminalCoreWorker worker(QStringLiteral("search"), 20, 4, 64, queue, store);
    worker.initialize();
    worker.setRenderConsumer(true, 60);
    queue->append(QByteArrayLiteral("alpha one\r\nbeta\r\n"));
    worker.drainOutput();
    QTRY_VERIFY_WITH_TIMEOUT(store->latest().sequence > 1, 1000);

    worker.setSearchNeedle(QStringLiteral("alpha"));
    QTRY_VERIFY_WITH_TIMEOUT(store->latest().search.complete && store->latest().search.total == 1, 1000);
    QCOMPARE(store->latest().frame.searchMatches.size(), 1);
    QCOMPARE(store->latest().frame.searchMatches.first().startColumn, 0);

    const quint64 afterFirst = store->latest().sequence;
    queue->append(QByteArrayLiteral("gamma\r\n"));
    worker.drainOutput();
    QTRY_VERIFY_WITH_TIMEOUT(store->latest().sequence > afterFirst, 1000);
    QCOMPARE(store->latest().search.total, 1);

    const quint64 afterGamma = store->latest().sequence;
    queue->append(QByteArrayLiteral("\x1b[1;1H   alpha  "));
    worker.drainOutput();
    QTRY_VERIFY_WITH_TIMEOUT(store->latest().sequence > afterGamma, 1000);
    QTRY_VERIFY_WITH_TIMEOUT(store->latest().frame.searchMatches.size() == 1
                                 && store->latest().frame.searchMatches.first().startColumn == 3,
                             1000);
    QCOMPARE(store->latest().search.total, 1);

    queue->append(QByteArrayLiteral("\x1b[4;1Halpha two\r\n"));
    worker.drainOutput();
    QTRY_COMPARE_WITH_TIMEOUT(store->latest().search.total, 2, 1000);
    worker.shutdown();
}

std::unique_ptr<QObject> createTerminalCoreWorkerTest()
{
    return std::make_unique<TerminalCoreWorkerTest>();
}

#include "terminal_core_worker_test.moc"
