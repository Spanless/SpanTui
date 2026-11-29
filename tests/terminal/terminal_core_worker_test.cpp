#include "terminal/api/terminal_process.h"
#include "terminal/core/terminal_core_worker.h"
#include "terminal/shared/terminal_frame_store.h"
#include "terminal/shared/terminal_output_queue.h"
#include "property_check.h"
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTest>

#include <algorithm>
#include <utility>

using namespace span::terminal;

namespace {
QString frameText(const Frame &frame) {
    QString result;
    for (const Line &line : frame.lines) {
        for (int col = 0; col < line.cells.size(); ++col) {
            const Cell &cell = line.cells.at(col);
            if (cell.continuation()) {
                continue;
            }
            if (cell.isEmptyText()) {
                result += QLatin1Char(' ');
            } else {
                line.appendCellText(col, result);
            }
        }
        result += QLatin1Char('\n');
    }
    return result;
}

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
    bool operator!=(const ProtocolEvent &other) const { return !(*this == other); }
};

struct ScannerTrace {
    QByteArray bytes;
    QVector<ProtocolEvent> events;

    bool operator==(const ScannerTrace &other) const { return bytes == other.bytes && events == other.events; }
    bool operator!=(const ScannerTrace &other) const { return !(*this == other); }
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

const QList<QByteArray> &protocolAlphabet()
{
    static const QList<QByteArray> alphabet{
        QByteArrayLiteral("hello"),
        QByteArrayLiteral(" world\r\n"),
        QByteArrayLiteral("\x1b[0m"),
        QByteArrayLiteral("\x1b[38;2;10;20;30m"),
        QByteArrayLiteral("\x1b[3J"),
        QByteArrayLiteral("\x1b[?2026h"),
        QByteArrayLiteral("\x1b[?2026l"),
        QByteArrayLiteral("\x1b[?1004;2026h"),
        QByteArrayLiteral("\x1b[?9001h"),
        QByteArrayLiteral("\x1b[?9001l"),
        QByteArrayLiteral("\x1b[>4;2m"),
        QByteArrayLiteral("\x1b[>4m"),
        QByteArrayLiteral("\x1b[>4n"),
        QByteArrayLiteral("\x1b"),
        QByteArrayLiteral("\x1b["),
        QByteArrayLiteral("\x1b[?\x07"),
        QByteArrayLiteral("\x1b[") + QByteArray(80, '1') + QByteArrayLiteral("h"),
        QByteArrayLiteral("\x1b[?") + QByteArray(80, '2') + QByteArrayLiteral("h"),
    };
    return alphabet;
}

struct ScannerCase {
    QByteArray stream;
    QList<qsizetype> cuts;
};

ScannerCase generateScannerCase(QRandomGenerator &random)
{
    const QByteArray stream = span::tests::tokenString(random, protocolAlphabet(), 24);
    const QList<qsizetype> cuts = span::tests::randomCuts(random, stream.size(), 16);
    return {stream, cuts};
}

bool scannerCaseHolds(const ScannerCase &input)
{
    const ScannerTrace whole = scanWhole(input.stream);
    if (whole.bytes != input.stream) {
        return false;
    }
    const ScannerTrace chunked = scanPieces(span::tests::piecesAt(input.stream, input.cuts));
    return chunked == whole;
}

QString describeScannerCase(const ScannerCase &input)
{
    QStringList cutStrings;
    for (qsizetype cut : input.cuts) {
        cutStrings.append(QString::number(cut));
    }
    return QStringLiteral("cuts=[%1] bytes=%2")
        .arg(cutStrings.join(QLatin1Char(',')), span::tests::hexOf(input.stream));
}

// "line <n>\r\n" for n in [0, count), with " needle" after line `needleLine`.
QByteArray numberedLines(int count, int needleLine)
{
    QByteArray bytes;
    for (int index = 0; index < count; ++index)
        bytes += "line " + QByteArray::number(index)
            + (index == needleLine ? QByteArrayLiteral(" needle") : QByteArray()) + "\r\n";
    return bytes;
}

// Mirrors the process backends' budget for bytes the child has not read.
constexpr qsizetype kBackendBudgetBytes = 1024 * 1024;

TerminalPasteOffer textOffer(const QByteArray &text)
{
    return {{{QByteArrayLiteral("text/plain"), text}}, {}};
}

QByteArray patternedImage(qsizetype size)
{
    QByteArray image(size, Qt::Uninitialized);
    for (qsizetype index = 0; index < image.size(); ++index) {
        image[index] = char(index * 131 % 251);
    }
    return image;
}

QByteArray decodeOsc5522Data(const QByteArray &written)
{
    QByteArray received;
    const QRegularExpression chunk(
        QStringLiteral("\\x1b\\]5522;type=read:status=DATA[^;]*;([A-Za-z0-9+/=]*)(?:\\x1b\\\\|\\x07)"));
    for (const QRegularExpressionMatch &match : chunk.globalMatch(QString::fromLatin1(written))) {
        received += QByteArray::fromBase64(match.captured(1).toLatin1());
    }
    return received;
}

class StallableProcess final : public TerminalProcess {
public:
    bool start(const StartOptions &, OutputCallback, ExitCallback, QString *) override { return true; }
    bool write(const QByteArray &bytes, TerminalInputKind = TerminalInputKind::User) override
    {
        if (!m_acceptWrites || m_unread.size() + bytes.size() > kBackendBudgetBytes) return false;
        m_unread += bytes;
        if (m_childReading) childReads();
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

    void stallChild() { m_childReading = false; }
    void setAcceptWrites(bool accept) { m_acceptWrites = accept; }
    void childReads() { written += std::exchange(m_unread, {}); }

    QByteArray written;

private:
    QByteArray m_unread;
    bool m_childReading = true;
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
    void stallChild() { process->stallChild(); }
    void childReads() { process->childReads(); }

    std::shared_ptr<StallableProcess> process = std::make_shared<StallableProcess>();
    QStringList errors;

private:
    std::shared_ptr<TerminalOutputQueue> m_queue = std::make_shared<TerminalOutputQueue>();
    std::shared_ptr<TerminalInputEpoch> m_epoch = std::make_shared<TerminalInputEpoch>();

public:
    TerminalCoreWorker worker;
};

struct DirectFrameRecorder {
    QVector<quint64> sequences;

    TerminalFrameStore::DirectConsumer callback()
    {
        return [this](std::shared_ptr<const TerminalFrameSnapshot> snapshot) {
            if (snapshot) {
                sequences.push_back(snapshot->sequence);
            }
        };
    }
};

TerminalSelectionEvent selectionAt(TerminalSelectionEvent::Kind kind, int row, int column, qreal x, qint64 timeMs = 0)
{
    TerminalSelectionEvent event;
    event.kind = kind;
    event.row = row;
    event.column = column;
    event.x = x;
    event.y = row * 20 + 10;
    event.timeMs = timeMs;
    return event;
}
}

class TerminalCoreWorkerTest final : public QObject {
    Q_OBJECT

private slots:
    void searchesHistoryOffThreadAndRevealsLines();
    void keepsUserEchoCursorVisible();
    void forceEndsStalledSynchronizedUpdateSoLaterFramesPublish();
    void directFrameConsumerReceivesSnapshotsAndFallsBackWhenCleared();
    void frameStoreCachesSelectedTextAcrossSelectionLifecycle();
    void consecutivePastesEachArriveInTheirOwnBracket();
    void keyTypedAfterAPasteReachesTheChildAfterIt();
    void keysTypedDuringMultiSlicePasteFollowClosingBracket();
    void childThatTakesPasteEventsGetsAnEventForEveryPaste();
    void declinedTextlessOfferReportsItsMessage();
    void childThatIsSlowToReadGetsAWholePastedImage();
    void interruptRevokesBackedUpUserWritesWithoutDroppingProtocolReplies();
    void protocolScannerMatchesChunkedAndWholeStreams();
};

void TerminalCoreWorkerTest::searchesHistoryOffThreadAndRevealsLines() {
    auto queue = std::make_shared<TerminalOutputQueue>();
    QVERIFY(queue->open() || queue->size() == 0);
    auto store = std::make_shared<TerminalFrameStore>();
    TerminalCoreWorker worker(QStringLiteral("search"), 20, 4, 100, queue, store);
    worker.initialize();
    worker.setRenderConsumer(true, 60);

    queue->append(numberedLines(12, 2));
    worker.drainOutput();
    QTRY_VERIFY_WITH_TIMEOUT(frameText(store->latest().frame).contains(QStringLiteral("line 11")), 2000);

    const quint64 jumpBefore = store->latest().viewportJump;
    QVERIFY(store->latest().frame.scrollbar.atBottom());

    // Matching ignores ASCII case. The first count reveals the newest match:
    // the row is in history, so the core scrolls to it and says so.
    worker.setSearchNeedle(QStringLiteral("NEEDLE"));
    QTRY_VERIFY_WITH_TIMEOUT(store->latest().search.complete && store->latest().search.total == 1
                                 && store->latest().viewportJump != jumpBefore,
                             5000);
    const TerminalFrameSnapshot found = store->latest();
    QCOMPARE(found.search.needle, QStringLiteral("NEEDLE"));
    QCOMPARE(found.search.selected, 0);
    QVERIFY(!found.frame.scrollbar.atBottom());
    const auto current = std::find_if(found.frame.searchMatches.cbegin(), found.frame.searchMatches.cend(),
                                      [](const TerminalHighlight &match) { return match.current; });
    QVERIFY(current != found.frame.searchMatches.cend());
    QCOMPARE(current->startColumn, 7);
    QCOMPARE(current->endColumn, 13);
    const int viewportLine = current->line - found.frame.viewportRow;
    QVERIFY(viewportLine >= 0 && viewportLine < found.frame.rows);
    Frame matched;
    matched.lines = {found.frame.lines.at(current->line)};
    QVERIFY(frameText(matched).contains(QStringLiteral("line 2 needle")));

    // An empty needle ends the search and its highlights.
    worker.setSearchNeedle(QString());
    QTRY_VERIFY_WITH_TIMEOUT(store->latest().search.needle.isEmpty() && store->latest().frame.searchMatches.isEmpty(),
                             2000);
    QCOMPARE(store->latest().search.total, 0);
    worker.shutdown();
}

void TerminalCoreWorkerTest::keepsUserEchoCursorVisible() {
    auto queue = std::make_shared<TerminalOutputQueue>();
    QVERIFY(queue->open() || queue->size() == 0);
    auto store = std::make_shared<TerminalFrameStore>();
    TerminalCoreWorker worker(QStringLiteral("cursor-user-echo"), 40, 8, 100,
                              queue, store);
    worker.initialize();
    worker.setRenderConsumer(true, 60);

    queue->append(QByteArrayLiteral(
        "\x1b[?2026h\x1b[2J\x1b[2;2H\x1b[?2026l"));
    worker.drainOutput();
    QTRY_VERIFY_WITH_TIMEOUT(store->latest().frame.cursor.visible, 1000);

    worker.sendKeyStroke(TerminalKeyStroke::character(QStringLiteral("x"), Qt::NoModifier,
                    TerminalKeyEvent::Press));
    queue->append(QByteArrayLiteral("x"));
    worker.drainOutput();
    QTRY_COMPARE_WITH_TIMEOUT(store->latest().frame.cursor.column, 2, 1000);
    QVERIFY(store->latest().frame.cursor.visible);
    worker.shutdown();
}

// A program that opens a synchronized update and never closes it must not
// freeze the screen.
void TerminalCoreWorkerTest::forceEndsStalledSynchronizedUpdateSoLaterFramesPublish() {
    auto queue = std::make_shared<TerminalOutputQueue>();
    auto store = std::make_shared<TerminalFrameStore>();
    QVERIFY(queue->open() || queue->size() == 0);

    TerminalCoreWorker worker(QStringLiteral("stalled-sync"), 20, 4, 64, queue, store);
    worker.initialize();
    worker.setRenderConsumer(true, 60);
    QTRY_VERIFY_WITH_TIMEOUT(store->latest().sequence > 0, 2000);
    const quint64 baseline = store->latest().sequence;
    QVERIFY(store->acknowledgeNotification(baseline) ==
            FrameNotificationDisposition::Released);

    const QByteArray braille = QString::fromUtf8(u8"⣿").toUtf8();
    // Open a synchronized update and write cells, but never send 2026l.
    queue->append(QByteArrayLiteral("\x1b[?2026h\x1b[H\x1b[38;2;10;20;30m") + braille);
    worker.drainOutput();

    // Once the incomplete frame goes inactive, force-end and publish it.
    QTRY_VERIFY_WITH_TIMEOUT(store->latest().sequence > baseline, 2000);
    QCOMPARE(store->latest().frame.lines.first().cells.first().style.foreground.toQColor(), QColor(10, 20, 30));

    // The producer may still send the matching end after the watchdog has
    // published the stalled frame. That delayed marker completes recovery and
    // must not be diagnosed as a new unmatched end.
    QTest::failOnWarning("PTY sent synchronized-update end without a begin");
    queue->append(QByteArrayLiteral("\x1b[?2026l"));
    worker.drainOutput();

    // A later complete frame must still publish after the forced end.
    const quint64 afterForce = store->latest().sequence;
    QVERIFY(store->acknowledgeNotification(afterForce) ==
            FrameNotificationDisposition::Released);
    queue->append(QByteArrayLiteral("\x1b[?2026h\x1b[H\x1b[38;2;200;100;50m") + braille +
                  QByteArrayLiteral("\x1b[?2026l"));
    worker.drainOutput();
    QTRY_VERIFY_WITH_TIMEOUT(store->latest().sequence > afterForce, 2000);
    QCOMPARE(store->latest().frame.lines.first().cells.first().style.foreground.toQColor(), QColor(200, 100, 50));
    worker.shutdown();
}

void TerminalCoreWorkerTest::directFrameConsumerReceivesSnapshotsAndFallsBackWhenCleared()
{
    auto queue = std::make_shared<TerminalOutputQueue>();
    auto store = std::make_shared<TerminalFrameStore>();
    QVERIFY(queue->open() || queue->size() == 0);

    DirectFrameRecorder recorder;
    store->setDirectConsumer(recorder.callback());

    TerminalCoreWorker worker(QStringLiteral("direct-hop"), 20, 4, 64, queue, store);
    QSignalSpy available(&worker, &TerminalCoreWorker::frameAvailable);
    worker.initialize();
    worker.setRenderConsumer(true, 60);

    QTRY_VERIFY_WITH_TIMEOUT(!recorder.sequences.isEmpty(), 2000);
    QCOMPARE(available.count(), 0);
    const quint64 firstSequence = recorder.sequences.constLast();
    QVERIFY(firstSequence > 0);
    QCOMPARE(store->acknowledgeNotification(firstSequence), FrameNotificationDisposition::Released);

    // Clearing the direct consumer restores the queued frameAvailable fallback.
    store->setDirectConsumer({});
    const qsizetype directCountBeforeFallback = recorder.sequences.size();
    queue->append(QByteArrayLiteral("fallback"));
    worker.drainOutput();

    QTRY_VERIFY_WITH_TIMEOUT(available.count() > 0, 2000);
    QCOMPARE(recorder.sequences.size(), directCountBeforeFallback);
    QVERIFY(store->latest().sequence > firstSequence);
    worker.shutdown();
}

void TerminalCoreWorkerTest::frameStoreCachesSelectedTextAcrossSelectionLifecycle()
{
    using Kind = TerminalSelectionEvent::Kind;
    auto queue = std::make_shared<TerminalOutputQueue>();
    auto store = std::make_shared<TerminalFrameStore>();
    QVERIFY(queue->open() || queue->size() == 0);

    TerminalCoreWorker worker(QStringLiteral("selection-cache"), 20, 4, 64, queue, store);
    worker.initialize();
    worker.setCellPixelSize(QSize(10, 20));
    worker.setRenderConsumer(true, 60);

    queue->append(QByteArrayLiteral("hello world\r\nsecond line"));
    worker.drainOutput();
    QTRY_VERIFY_WITH_TIMEOUT(frameText(store->latest().frame).contains(QStringLiteral("second line")), 2000);
    QVERIFY(store->selectedText().isEmpty());

    // Drag selection updates the cached selected text immediately.
    worker.selectionEvent(selectionAt(Kind::Press, 0, 0, 2));
    worker.selectionEvent(selectionAt(Kind::Drag, 0, 4, 48));
    worker.selectionEvent(selectionAt(Kind::Release, 0, 4, 48));
    QCOMPARE(store->selectedText(), QStringLiteral("hello"));

    // Double-click selection replaces the cached selected text.
    worker.selectionEvent(selectionAt(Kind::Press, 0, 7, 75, 1000));
    worker.selectionEvent(selectionAt(Kind::Release, 0, 7, 75, 1000));
    worker.selectionEvent(selectionAt(Kind::Press, 0, 7, 75, 1100));
    worker.selectionEvent(selectionAt(Kind::Release, 0, 7, 75, 1100));
    QCOMPARE(store->selectedText(), QStringLiteral("world"));

    // selectAll populates and clearSelection clears the cache.
    worker.selectAll();
    QVERIFY(store->selectedText().contains(QStringLiteral("hello world")));
    QVERIFY(store->selectedText().contains(QStringLiteral("second line")));
    worker.clearSelection();
    QVERIFY(store->selectedText().isEmpty());

    // Output that clears or switches away from the engine selection clears the cache on publish.
    worker.selectAll();
    QVERIFY(!store->selectedText().isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(store->latest().frame.hasSelection, 2000);
    queue->append(QByteArrayLiteral("\x1b[?1049h"));
    worker.drainOutput();
    QTRY_VERIFY_WITH_TIMEOUT(store->latest().frame.alternateScreen && !store->latest().frame.hasSelection, 2000);
    QVERIFY(store->selectedText().isEmpty());
    queue->append(QByteArrayLiteral("\x1b[?1049l"));
    worker.drainOutput();
    QTRY_VERIFY_WITH_TIMEOUT(!store->latest().frame.alternateScreen, 2000);
    worker.clearSelection();
    QVERIFY(store->selectedText().isEmpty());

    // New transport epoch and shutdown both clear the cached selected text.
    queue->append(QByteArrayLiteral("\r\nepoch text"));
    worker.drainOutput();
    QTRY_VERIFY_WITH_TIMEOUT(frameText(store->latest().frame).contains(QStringLiteral("epoch text")), 2000);
    worker.selectAll();
    QVERIFY(store->selectedText().contains(QStringLiteral("epoch text")));
    worker.beginTransportEpoch();
    QVERIFY(store->selectedText().isEmpty());

    queue->append(QByteArrayLiteral("shutdown text"));
    worker.drainOutput();
    QTRY_VERIFY_WITH_TIMEOUT(frameText(store->latest().frame).contains(QStringLiteral("shutdown text")), 2000);
    worker.selectAll();
    QVERIFY(store->selectedText().contains(QStringLiteral("shutdown text")));
    worker.shutdown();
    QVERIFY(store->selectedText().isEmpty());
}

void TerminalCoreWorkerTest::consecutivePastesEachArriveInTheirOwnBracket()
{
    CoreInputHarness harness;
    harness.childWrites("\x1b[?2004h");

    harness.paste(QStringLiteral("one"), textOffer("one"));
    harness.paste(QStringLiteral("two"), textOffer("two"));

    QCOMPARE(harness.written(), QByteArray("\x1b[200~one\x1b[201~\x1b[200~two\x1b[201~"));
}

void TerminalCoreWorkerTest::keyTypedAfterAPasteReachesTheChildAfterIt()
{
    CoreInputHarness harness;
    harness.childWrites("\x1b[?2004h");

    harness.paste(QStringLiteral("ls"), textOffer("ls"));
    harness.type(QStringLiteral("x"));

    QCOMPARE(harness.written(), QByteArray("\x1b[200~ls\x1b[201~x"));
}

void TerminalCoreWorkerTest::keysTypedDuringMultiSlicePasteFollowClosingBracket()
{
    CoreInputHarness harness;
    harness.childWrites("\x1b[?2004h");

    const QString largePaste(5000, QLatin1Char('A'));
    harness.paste(largePaste, textOffer(largePaste.toUtf8()));
    // First slice (4096 units) is flushed synchronously; the remaining slice waits
    // for m_pasteTimer so keys arriving now must wait until after the closing bracket.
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

void TerminalCoreWorkerTest::childThatTakesPasteEventsGetsAnEventForEveryPaste()
{
    CoreInputHarness harness;
    harness.childWrites("\x1b[?2004h\x1b[?5522h");

    harness.paste(QStringLiteral("first secret"), textOffer("first secret"));
    harness.paste(QStringLiteral("second secret"), textOffer("second secret"));

    // An event is an OK, DATA (its MIME types) and DONE sequence.
    QCOMPARE(harness.written().count("\x1b]5522;type=read:status=DONE:"), 2);
    QVERIFY2(!harness.written().contains("secret"), harness.written().constData());
    QVERIFY2(!harness.written().contains("\x1b[200~"), harness.written().constData());
}

void TerminalCoreWorkerTest::declinedTextlessOfferReportsItsMessage()
{
    CoreInputHarness harness;

    harness.paste(QString(),
                  {{{QByteArrayLiteral("image/png"), QByteArrayLiteral("PNG")}}, QStringLiteral("no image here")});

    QCOMPARE(harness.written(), QByteArray());
    QCOMPARE(harness.errors, QStringList{QStringLiteral("no image here")});
}

void TerminalCoreWorkerTest::childThatIsSlowToReadGetsAWholePastedImage()
{
    CoreInputHarness harness;
    harness.childWrites("\x1b[?5522h");
    // An image whose encoded answer is several times the backend's budget.
    const QByteArray image = patternedImage(3 * 1024 * 1024);
    harness.paste(QString(), {{{QByteArrayLiteral("image/png"), image}}, {}});
    const QRegularExpressionMatch password = QRegularExpression(QStringLiteral("pw=([^:;\\x07\\x1b]+)"))
                                                 .match(QString::fromLatin1(std::exchange(harness.written(), {})));
    QVERIFY(password.hasMatch());

    // The child asks for the image and reads its input slower than the
    // answer arrives.
    harness.stallChild();
    harness.childWrites("\x1b]5522;type=read:pw=" + password.captured(1).toLatin1()
                        + ":name=" + QByteArrayLiteral("test").toBase64() + ";"
                        + QByteArrayLiteral("image/png").toBase64() + "\x1b\\");
    QTRY_VERIFY_WITH_TIMEOUT((harness.childReads(), harness.written().contains("status=DONE")), 10000);

    QCOMPARE(harness.errors, QStringList());
    const QByteArray received = decodeOsc5522Data(harness.written());
    QCOMPARE(received.size(), image.size());
    QVERIFY(received == image);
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

    const QString failure =
        span::tests::firstCounterexample(0x51a9c0deu, 200, generateScannerCase, scannerCaseHolds, describeScannerCase);
    QVERIFY2(failure.isEmpty(), qPrintable(failure));
}

QTEST_MAIN(TerminalCoreWorkerTest)
#include "terminal_core_worker_test.moc"
