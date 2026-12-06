#include "terminal/api/terminal_process.h"
#include "terminal/api/terminal_session.h"
#include "terminal/render/terminal_font_set.h"
#include "terminal/render/terminal_glyph_atlas.h"
#include "terminal/render/terminal_scene_graph.h"
#include "terminal/render/terminal_view.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QGuiApplication>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QList>
#include <QMouseEvent>
#include <QQuickWindow>
#include <QSGGeometryNode>
#include <QSGVertexColorMaterial>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include <atomic>
#include <memory>
#include <mutex>

using namespace span::terminal;

namespace {

class FakeTerminalProcess final : public TerminalProcess {
public:
    explicit FakeTerminalProcess(std::shared_ptr<QSemaphore> startGate = {},
                                 std::shared_ptr<QSemaphore> finishedGate = {}, bool nonBlockingOutput = false)
        : m_startGate(std::move(startGate)),
          m_finishedGate(std::move(finishedGate)),
          m_nonBlockingOutput(nonBlockingOutput)
    {}

    bool start(const StartOptions &options,
               OutputCallback outputCallback,
               ExitCallback exitCallback,
               QString *) override
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_output = std::move(outputCallback);
            m_exit = std::move(exitCallback);
            m_startColumns = options.columns;
            m_startRows = options.rows;
        }
        if (m_startGate) {
            m_startGate->acquire();
        }
        m_running.store(true, std::memory_order_release);
        if (m_finishedGate) {
            m_finishedGate->release();
        }
        return true;
    }

    bool write(const QByteArray &bytes, TerminalInputKind = TerminalInputKind::User) override
    {
        if (!isRunning()) return false;
        std::lock_guard<std::mutex> lock(m_mutex);
        m_writes.append(bytes);
        return true;
    }

    bool cancelPendingWritesAndInterrupt() override
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_writes.append(QByteArray(1, char(0x03)));
        return isRunning();
    }

    void requestResize(int columns, int rows) override
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_resizes.append(QSize(columns, rows));
    }

    QList<QSize> resizes() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_resizes;
    }

    QSize lastResize() const
    {
        const QList<QSize> sizes = resizes();
        return sizes.isEmpty() ? QSize() : sizes.last();
    }

    QByteArray allWritten() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        QByteArray joined;
        for (const QByteArray &chunk : m_writes) joined.append(chunk);
        return joined;
    }

    void clearWrites()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_writes.clear();
    }

    void emitOutput(const QByteArray &bytes)
    {
        OutputCallback output;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            output = m_output;
        }
        if (output) output(bytes, true);
    }

    bool prefersNonBlockingOutput() const override { return m_nonBlockingOutput; }
    void setReadPaused(bool paused) override
    {
        const bool previous = m_readPaused.exchange(paused, std::memory_order_acq_rel);
        if (paused && !previous) m_pauseCount.fetch_add(1, std::memory_order_acq_rel);
        if (!paused && previous) m_resumeCount.fetch_add(1, std::memory_order_acq_rel);
    }
    bool readPaused() const { return m_readPaused.load(std::memory_order_acquire); }
    int pauseCount() const { return m_pauseCount.load(std::memory_order_acquire); }
    int resumeCount() const { return m_resumeCount.load(std::memory_order_acquire); }

    void stop() override { m_running.store(false, std::memory_order_release); }
    bool isRunning() const override { return m_running.load(std::memory_order_acquire); }
    qsizetype pendingWriteBytes() const override { return 0; }
    quint32 processId() const override { return isRunning() ? 42 : 0; }
    QList<quint32> jobProcessIds() const override { return {}; }

private:
    mutable std::mutex m_mutex;
    OutputCallback m_output;
    ExitCallback m_exit;
    std::shared_ptr<QSemaphore> m_startGate;
    std::shared_ptr<QSemaphore> m_finishedGate;
    bool m_nonBlockingOutput = false;
    std::atomic_bool m_running{false};
    std::atomic_bool m_readPaused{false};
    std::atomic_int m_pauseCount{0};
    std::atomic_int m_resumeCount{0};
    int m_startColumns = 0;
    int m_startRows = 0;
    QList<QSize> m_resizes;
    QList<QByteArray> m_writes;
};

class FrameConsumer final : public QObject {
public:
    explicit FrameConsumer(TerminalSession &session)
    {
        const quint64 token = session.attachRenderConsumer(this);
        connect(&session, &TerminalSession::frameReady, this, [&session, token](quint64 sequence) {
            session.acknowledgeFrame(token, sequence);
        });
        session.setRenderConsumer(token, true, 60);
    }
};

QString frameText(const Frame &frame)
{
    QString result;
    for (const Line &line : frame.lines) {
        for (int col = 0; col < line.cells.size(); ++col) {
            const Cell &cell = line.cells.at(col);
            if (cell.continuation()) continue;
            if (cell.isEmptyText()) {
                result.append(QLatin1Char(' '));
            } else {
                line.appendCellText(col, result);
            }
        }
        result.append(QLatin1Char('\n'));
    }
    return result;
}

bool gridSettled(const TerminalSession &session)
{
    const Frame frame = session.latestSnapshot().frame;
    return frame.columns == session.columns() && frame.rows == session.rows();
}

bool waitForChildOutput(const TerminalSession &session, const QString &marker, int timeout)
{
    return QTest::qWaitFor(
        [&] { return session.running() && frameText(session.latestSnapshot().frame).contains(marker); }, timeout);
}

bool frameContainsHyperlink(const Frame &frame, const QString &url)
{
    for (const Line &line : frame.lines) {
        for (int col = 0; col < line.cells.size(); ++col) {
            if (line.cellHyperlink(col) == url) return true;
        }
    }
    return false;
}

bool viewContainsHyperlink(const TerminalView &view, const QString &url)
{
    for (int row = 0; row < 12; ++row) {
        for (int column = 0; column < 80; ++column) {
            if (view.linkAtCell(row, column) == url) return true;
        }
    }
    return false;
}

QPoint findText(const QStringList &rows, const QString &needle)
{
    for (int row = 0; row < rows.size(); ++row) {
        const int column = rows.at(row).indexOf(needle);
        if (column >= 0) return QPoint(column, row);
    }
    return QPoint(-1, -1);
}

#ifdef Q_OS_WIN
QVariantMap childOptions(const QString &arguments = {})
{
    const QString childPath = QDir(QCoreApplication::applicationDirPath())
                                  .filePath(QStringLiteral("pty_echo_child.exe"));
    const QString quoted = QStringLiteral("\"%1\"").arg(QDir::toNativeSeparators(childPath));
    const QString commandLine = arguments.isEmpty() ? quoted : QStringLiteral("%1 %2").arg(quoted, arguments);
    return {
        {QStringLiteral("commandLine"), commandLine},
        {QStringLiteral("columns"), 80},
        {QStringLiteral("rows"), 12},
    };
}
#endif

} // namespace

class TerminalSessionTest final : public QObject {
    Q_OBJECT

private slots:
#ifdef Q_OS_WIN
    void roundTripsThroughConPty();
#endif
    void stopAndDestructionDoNotWaitForBlockedProcessStart();
    void viewportResizeConvergesOnLatestAndNeverBlocksGui();
    void plainCtrlCInterruptsOrCopiesSelection();
    void switchesViewWithoutReusingPreviousSessionFrame();
    void keepsPreeditLocalAcrossPartialCommit();
    void linkAtCellDetectsPlainUrlsWithDelimitersAndPunctuation();
    void nonBlockingProcessPausesAndResumesReadsAcrossBackpressure();
    void glyphCacheFastPathsRasterizeAsciiCodepointsAndGraphemes();
    void sceneGraphDetachesEmptyHighlightNodesAndReattachesOnSelection();
    void mouseUngrabCancelsActiveSelectionGesture();
};

#ifdef Q_OS_WIN
void TerminalSessionTest::roundTripsThroughConPty()
{
    const QString childPath =
        QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("pty_echo_child.exe"));
    QVERIFY2(QFileInfo::exists(childPath), qPrintable(childPath));
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    TerminalSession session(QStringLiteral("round-trip"), directory.path(), childOptions());
    FrameConsumer consumer(session);
    QSignalSpy epochChanged(&session, &TerminalSession::transportEpochChanged);
    QVERIFY(session.start());
    QVERIFY(waitForChildOutput(session, QStringLiteral("span_child_ready"), 8000));
    const quint64 firstSequence = session.latestSnapshot().sequence;

    session.sendText(QStringLiteral("hello session"));
    session.sendKeyStroke(TerminalKeyStroke::named(TerminalKey::Enter));
    QTRY_VERIFY_WITH_TIMEOUT(
        frameText(session.latestSnapshot().frame).contains(QStringLiteral("span_child_echo=hello session")), 8000);

    session.sendText(QStringLiteral("exit"));
    session.sendKeyStroke(TerminalKeyStroke::named(TerminalKey::Enter));
    QTRY_VERIFY_WITH_TIMEOUT(!session.running(), 8000);
    QCOMPARE(session.exitCode(), 7);

    QVERIFY(session.start());
    QCOMPARE(epochChanged.count(), 1);
    QVERIFY(waitForChildOutput(session, QStringLiteral("span_child_ready"), 8000));
    session.sendText(QStringLiteral("second process"));
    session.sendKeyStroke(TerminalKeyStroke::named(TerminalKey::Enter));
    QTRY_VERIFY_WITH_TIMEOUT(
        frameText(session.latestSnapshot().frame).contains(QStringLiteral("span_child_echo=second process")), 8000);
    QVERIFY(session.latestSnapshot().sequence > firstSequence);
    session.stop();
}
#endif

void TerminalSessionTest::stopAndDestructionDoNotWaitForBlockedProcessStart()
{
    {
        const auto startGate = std::make_shared<QSemaphore>();
        const auto finishedGate = std::make_shared<QSemaphore>();
        const auto fake = std::make_shared<std::atomic<FakeTerminalProcess *>>(nullptr);
        TerminalSession session(QStringLiteral("fake-blocked-stop"), QDir::tempPath(), {}, nullptr,
                                [fake, startGate, finishedGate]() -> std::unique_ptr<TerminalProcess> {
                                    auto process = std::make_unique<FakeTerminalProcess>(startGate, finishedGate);
                                    fake->store(process.get(), std::memory_order_release);
                                    return process;
                                });
        QVERIFY(session.start());
        QTRY_VERIFY_WITH_TIMEOUT(fake->load(std::memory_order_acquire) != nullptr, 1000);

        QElapsedTimer stopLatency;
        stopLatency.start();
        session.stop();
        QVERIFY2(stopLatency.elapsed() < 100, "TerminalSession::stop waited for process start");
        QVERIFY(!session.running());

        startGate->release();
        QVERIFY(finishedGate->tryAcquire(1, 2000));
        QCoreApplication::processEvents();
        QVERIFY(!session.running());
    }

    {
        const auto startGate = std::make_shared<QSemaphore>();
        const auto finishedGate = std::make_shared<QSemaphore>();
        const auto fake = std::make_shared<std::atomic<FakeTerminalProcess *>>(nullptr);
        auto *session = new TerminalSession(QStringLiteral("fake-blocked-destroy"), QDir::tempPath(), {}, nullptr,
                                            [fake, startGate, finishedGate]() -> std::unique_ptr<TerminalProcess> {
                                                auto process =
                                                    std::make_unique<FakeTerminalProcess>(startGate, finishedGate);
                                                fake->store(process.get(), std::memory_order_release);
                                                return process;
                                            });
        QVERIFY(session->start());
        QTRY_VERIFY_WITH_TIMEOUT(fake->load(std::memory_order_acquire) != nullptr, 1000);

        QElapsedTimer destruction;
        destruction.start();
        delete session;
        QVERIFY2(destruction.elapsed() < 100, "TerminalSession destruction waited for process start");
        startGate->release();
        QVERIFY(finishedGate->tryAcquire(1, 2000));
    }
}

void TerminalSessionTest::viewportResizeConvergesOnLatestAndNeverBlocksGui()
{
    std::atomic<FakeTerminalProcess *> fake{nullptr};
    TerminalSession session(
        QStringLiteral("fake-viewport"), QDir::tempPath(),
        {{QStringLiteral("columns"), 80}, {QStringLiteral("rows"), 24}},
        nullptr,
        [&fake]() -> std::unique_ptr<TerminalProcess> {
            auto process = std::make_unique<FakeTerminalProcess>();
            fake.store(process.get(), std::memory_order_release);
            return process;
        });
    QVERIFY(session.start());
    QTRY_VERIFY_WITH_TIMEOUT(fake.load(std::memory_order_acquire) != nullptr, 1000);
    QTRY_VERIFY_WITH_TIMEOUT(session.running(), 1000);
    FakeTerminalProcess *process = fake.load(std::memory_order_acquire);

    bool guiHeartbeat = false;
    QTimer::singleShot(0, &session, [&guiHeartbeat]() { guiHeartbeat = true; });
    session.requestViewport(100, 30, 1);
    session.requestViewport(120, 36, 2);
    session.requestViewport(140, 42, 3);
    QCOMPARE(session.columns(), 140);
    QCOMPARE(session.rows(), 42);
    QTRY_VERIFY_WITH_TIMEOUT(guiHeartbeat, 250);
    QTRY_COMPARE_WITH_TIMEOUT(process->lastResize(), QSize(140, 42), 1000);
    QTRY_COMPARE_WITH_TIMEOUT(session.latestSnapshotShared()->viewportEpoch, quint64(3), 1000);

    const qsizetype told = process->resizes().size();
    session.requestViewport(90, 25, 2);
    QCOMPARE(session.columns(), 140);

    session.requestViewport(140, 42, 4);
    QTRY_COMPARE_WITH_TIMEOUT(session.latestSnapshotShared()->viewportEpoch, quint64(4), 1000);
    QCOMPARE(process->resizes().size(), told);
}

void TerminalSessionTest::plainCtrlCInterruptsOrCopiesSelection()
{
    std::atomic<FakeTerminalProcess *> fake{nullptr};
    TerminalSession session(QStringLiteral("ctrl-c"), QDir::tempPath(),
                            {{QStringLiteral("columns"), 80}, {QStringLiteral("rows"), 12}}, nullptr,
                            [&fake]() -> std::unique_ptr<TerminalProcess> {
                                auto process = std::make_unique<FakeTerminalProcess>();
                                fake.store(process.get(), std::memory_order_release);
                                return process;
                            });

    QQuickWindow window;
    window.resize(800, 400);
    TerminalView view;
    view.setParentItem(window.contentItem());
    view.setSize(QSizeF(window.width(), window.height()));
    window.show();
    if (!QTest::qWaitFor([&]() { return window.isExposed(); }, 5000))
        QSKIP("Window not exposed; Ctrl+C view routing not verified.");
    view.setSession(&session);
    QVERIFY(session.start());
    QTRY_VERIFY_WITH_TIMEOUT(session.running() && gridSettled(session), 3000);
    FakeTerminalProcess *process = fake.load(std::memory_order_acquire);
    QVERIFY(process != nullptr);

    QKeyEvent interruptPress(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier);
    QVERIFY(QCoreApplication::sendEvent(&view, &interruptPress));
    QVERIFY(interruptPress.isAccepted());
    QTRY_VERIFY_WITH_TIMEOUT(process->allWritten().contains(char(0x03)), 2000);

    process->clearWrites();
    process->emitOutput(QByteArrayLiteral("span_child_ready\r\n"));
    QVERIFY(waitForChildOutput(session, QStringLiteral("span_child_ready"), 2000));

    const Frame readyFrame = session.latestSnapshot().frame;
    const QPoint ready = findText(frameText(readyFrame).split(QLatin1Char('\n')), QStringLiteral("span_child_ready"));
    QVERIFY(ready.y() >= readyFrame.viewportRow);
    const int readyRow = ready.y() - readyFrame.viewportRow;
    const int readyColumn = ready.x();
    const QPointF start(view.cellWidth() * (readyColumn + 0.25), view.cellHeight() * (readyRow + 0.5));
    const QPointF end(view.cellWidth() * (readyColumn + 4.25), view.cellHeight() * (readyRow + 0.5));
    QMouseEvent mousePress(QEvent::MouseButtonPress, start, start, start, Qt::LeftButton, Qt::LeftButton,
                           Qt::NoModifier);
    QMouseEvent mouseMove(QEvent::MouseMove, end, end, end, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent mouseRelease(QEvent::MouseButtonRelease, end, end, end, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QVERIFY(QCoreApplication::sendEvent(&view, &mousePress));
    QVERIFY(QCoreApplication::sendEvent(&view, &mouseMove));
    QVERIFY(QCoreApplication::sendEvent(&view, &mouseRelease));
    QTRY_VERIFY_WITH_TIMEOUT(view.hasSelection(), 3000);

    QGuiApplication::clipboard()->clear();
    QKeyEvent copyPress(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier);
    QVERIFY(QCoreApplication::sendEvent(&view, &copyPress));
    QVERIFY(copyPress.isAccepted());
    QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("span"));
    QVERIFY(process->allWritten().isEmpty());
    QVERIFY(session.running());
    view.setParentItem(nullptr);
    session.stop();
}

void TerminalSessionTest::switchesViewWithoutReusingPreviousSessionFrame()
{
    std::atomic<FakeTerminalProcess *> firstFake{nullptr};
    std::atomic<FakeTerminalProcess *> secondFake{nullptr};
    TerminalSession first(QStringLiteral("view-switch-first"), QDir::tempPath(),
                          {{QStringLiteral("columns"), 80}, {QStringLiteral("rows"), 12}}, nullptr,
                          [&firstFake]() -> std::unique_ptr<TerminalProcess> {
                              auto process = std::make_unique<FakeTerminalProcess>();
                              firstFake.store(process.get(), std::memory_order_release);
                              return process;
                          });
    TerminalSession second(QStringLiteral("view-switch-second"), QDir::tempPath(),
                           {{QStringLiteral("columns"), 80}, {QStringLiteral("rows"), 12}}, nullptr,
                           [&secondFake]() -> std::unique_ptr<TerminalProcess> {
                               auto process = std::make_unique<FakeTerminalProcess>();
                               secondFake.store(process.get(), std::memory_order_release);
                               return process;
                           });
    FrameConsumer firstConsumer(first);
    FrameConsumer secondConsumer(second);
    QVERIFY(first.start());
    QVERIFY(second.start());
    QTRY_VERIFY_WITH_TIMEOUT(first.running() && second.running(), 2000);

    const QString firstUrl = QStringLiteral("https://span.test/link-one");
    const QString secondUrl = QStringLiteral("https://span.test/link-two");
    firstFake.load(std::memory_order_acquire)
        ->emitOutput("\x1b]8;;https://span.test/link-one\x07link-one\x1b]8;;\x07\r\n");
    secondFake.load(std::memory_order_acquire)
        ->emitOutput("\x1b]8;;https://span.test/link-two\x07link-two\x1b]8;;\x07\r\n");
    QTRY_VERIFY_WITH_TIMEOUT(frameContainsHyperlink(first.latestSnapshot().frame, firstUrl), 2000);
    QTRY_VERIFY_WITH_TIMEOUT(frameContainsHyperlink(second.latestSnapshot().frame, secondUrl), 2000);

    TerminalView view;
    view.setSize(QSizeF(800, 400));
    view.setSession(&first);
    view.polish();
    QCoreApplication::processEvents();
    QTRY_VERIFY_WITH_TIMEOUT(viewContainsHyperlink(view, firstUrl), 2000);
    QVERIFY(!viewContainsHyperlink(view, secondUrl));

    view.setSession(&second);
    view.polish();
    QCoreApplication::processEvents();
    QTRY_VERIFY_WITH_TIMEOUT(viewContainsHyperlink(view, secondUrl), 2000);
    QVERIFY(!viewContainsHyperlink(view, firstUrl));

    view.setSession(&first);
    view.polish();
    QCoreApplication::processEvents();
    QTRY_VERIFY_WITH_TIMEOUT(viewContainsHyperlink(view, firstUrl), 2000);
    QVERIFY(!viewContainsHyperlink(view, secondUrl));
}

void TerminalSessionTest::keepsPreeditLocalAcrossPartialCommit()
{
    std::atomic<FakeTerminalProcess *> fake{nullptr};
    TerminalSession session(QStringLiteral("ime-partial-commit"), QDir::tempPath(),
                            {{QStringLiteral("columns"), 80}, {QStringLiteral("rows"), 12}}, nullptr,
                            [&fake]() -> std::unique_ptr<TerminalProcess> {
                                auto process = std::make_unique<FakeTerminalProcess>();
                                fake.store(process.get(), std::memory_order_release);
                                return process;
                            });

    QQuickWindow window;
    window.resize(800, 240);
    TerminalView view;
    view.setParentItem(window.contentItem());
    view.setSize(QSizeF(window.width(), window.height()));
    window.show();
    if (!QTest::qWaitFor([&]() { return window.isExposed(); }, 5000))
        QSKIP("Window not exposed; IME preedit not verified.");
    view.setSession(&session);
    QVERIFY(session.start());
    QTRY_VERIFY_WITH_TIMEOUT(session.running() && gridSettled(session), 3000);
    FakeTerminalProcess *process = fake.load(std::memory_order_acquire);
    QVERIFY(process != nullptr);

    QInputMethodEvent first(QStringLiteral("pin"), {});
    QVERIFY(QCoreApplication::sendEvent(&view, &first));

    QInputMethodEvent partial(QStringLiteral("wen"), {});
    partial.setCommitString(QStringLiteral("中"));
    QVERIFY(QCoreApplication::sendEvent(&view, &partial));

    QInputMethodEvent final(QString(), {});
    final.setCommitString(QStringLiteral("文"));
    QVERIFY(QCoreApplication::sendEvent(&view, &final));

    QTRY_COMPARE_WITH_TIMEOUT(process->allWritten(), QStringLiteral("中文").toUtf8(), 2000);
    view.setParentItem(nullptr);
    session.stop();
}

void TerminalSessionTest::linkAtCellDetectsPlainUrlsWithDelimitersAndPunctuation()
{
    std::atomic<FakeTerminalProcess *> fake{nullptr};
    TerminalSession session(QStringLiteral("plain-urls"), QDir::tempPath(),
                            {{QStringLiteral("columns"), 80}, {QStringLiteral("rows"), 12}}, nullptr,
                            [&fake]() -> std::unique_ptr<TerminalProcess> {
                                auto process = std::make_unique<FakeTerminalProcess>();
                                fake.store(process.get(), std::memory_order_release);
                                return process;
                            });
    FrameConsumer consumer(session);
    QVERIFY(session.start());
    QTRY_VERIFY_WITH_TIMEOUT(session.running(), 2000);

    fake.load(std::memory_order_acquire)
        ->emitOutput("see (https://span.test/doc). <http://span.test/a> foohttps://span.test/no\r\n");
    QVERIFY(waitForChildOutput(session, QStringLiteral("foohttps://span.test/no"), 2000));

    TerminalView view;
    view.setSize(QSizeF(800, 400));
    view.setSession(&session);
    QCOMPARE(view.linkAtCell(0, 0), QString());
    QCOMPARE(view.linkAtCell(0, 3), QString());
    QCOMPARE(view.linkAtCell(0, 4), QString());
    QCOMPARE(view.linkAtCell(0, 5), QStringLiteral("https://span.test/doc"));
    QCOMPARE(view.linkAtCell(0, 25), QStringLiteral("https://span.test/doc"));
    QCOMPARE(view.linkAtCell(0, 26), QString());
    QCOMPARE(view.linkAtCell(0, 27), QString());
    QCOMPARE(view.linkAtCell(0, 29), QString());
    QCOMPARE(view.linkAtCell(0, 30), QStringLiteral("http://span.test/a"));
    QCOMPARE(view.linkAtCell(0, 47), QStringLiteral("http://span.test/a"));
    QCOMPARE(view.linkAtCell(0, 48), QString());
    QCOMPARE(view.linkAtCell(0, 55), QString());
    session.stop();
}

void TerminalSessionTest::nonBlockingProcessPausesAndResumesReadsAcrossBackpressure()
{
    std::atomic<FakeTerminalProcess *> fake{nullptr};
    TerminalSession session(QStringLiteral("nonblocking-backpressure"), QDir::tempPath(),
                            {{QStringLiteral("columns"), 80}, {QStringLiteral("rows"), 12}}, nullptr,
                            [&fake]() -> std::unique_ptr<TerminalProcess> {
                                auto process = std::make_unique<FakeTerminalProcess>(nullptr, nullptr, true);
                                fake.store(process.get(), std::memory_order_release);
                                return process;
                            });
    FrameConsumer consumer(session);
    QVERIFY(session.start());
    QTRY_VERIFY_WITH_TIMEOUT(session.running(), 2000);

    FakeTerminalProcess *process = fake.load(std::memory_order_acquire);
    QVERIFY(process != nullptr);
    QByteArray burst(kOutputQueueMaximumBytes + 4096, 'x');
    burst.append("\r\nBACKPRESSURE_TAIL\r\n");
    process->emitOutput(burst);

    QVERIFY(process->pauseCount() >= 1);
    QTRY_VERIFY_WITH_TIMEOUT(!process->readPaused() && process->resumeCount() >= 1, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(session.pendingOutputBytes(), qsizetype(0), 5000);
    QVERIFY(waitForChildOutput(session, QStringLiteral("BACKPRESSURE_TAIL"), 3000));
    session.stop();
}

void TerminalSessionTest::glyphCacheFastPathsRasterizeAsciiCodepointsAndGraphemes()
{
    TerminalFontSet fonts;
    fonts.setFont(TerminalFontSet::safeFixedFont(14));
    TerminalGlyphCache cache;
    cache.setFonts(fonts);

    Line line;
    line.cells.resize(6);
    line.cells[0].setCodepoint('A');
    line.cells[1].setCodepoint('B');
    line.cells[1].style.setBold(true);
    line.cells[2].setCodepoint('C');
    line.cells[2].style.setItalic(true);
    line.cells[3].setCodepoint(0x00E9);
    line.cells[4].setCodepoint(0x4E2D);
    line.cells[4].setWidth(2);
    line.cells[5].setGraphemeIndex(line.internGrapheme(QStringLiteral("e\u0301")));

    // Exceed 32 unique misses across two rows so preload exercises parallel outline SDF helpers.
    Line burst;
    burst.cells.resize(36);
    for (int i = 0; i < 26; ++i) burst.cells[i].setCodepoint(char32_t('a' + i));
    for (int i = 0; i < 10; ++i) burst.cells[26 + i].setCodepoint(char32_t('0' + i));

    const QVector<Line> lines{line, burst};
    cache.preload(lines, {0, 1});

    const span::graphics::GlyphMetrics &aFirst = cache.asciiGlyph('A', 0);
    const span::graphics::GlyphMetrics &aSecond = cache.asciiGlyph('A', 0);
    QCOMPARE(&aFirst, &aSecond);
    QVERIFY(!aFirst.quad.isEmpty());
    QVERIFY(!aFirst.texels.isEmpty());
    QVERIFY(!cache.asciiGlyph('z', 0).quad.isEmpty());
    QVERIFY(!cache.asciiGlyph('9', 0).quad.isEmpty());
    QVERIFY(!cache.asciiGlyph('B', TerminalFontSet::styleVariantIndex(true, false)).quad.isEmpty());
    QVERIFY(!cache.asciiGlyph('C', TerminalFontSet::styleVariantIndex(false, true)).quad.isEmpty());

    const QRectF singleCell(0.0, 0.0, fonts.cellWidth(), fonts.cellHeight());
    const QRectF wideCell(0.0, 0.0, fonts.cellWidth() * 2.0, fonts.cellHeight());
    QVERIFY(!cache.codepointGlyph(0x00E9, 0, singleCell, 1).quad.isEmpty());
    QVERIFY(!cache.codepointGlyph(0x4E2D, 0, wideCell, 2).quad.isEmpty());

    const TerminalGlyphCell graphemeCell{line.cellText(5), fonts.styleFont(0), singleCell, 1, 0};
    QVERIFY(!cache.glyph(graphemeCell).quad.isEmpty());
}

void TerminalSessionTest::sceneGraphDetachesEmptyHighlightNodesAndReattachesOnSelection()
{
    Frame frame;
    frame.columns = 40;
    frame.rows = 10;
    TerminalImeCompositionState ime;

    TerminalSceneGraph::PaintState state;
    state.sceneGeneration = 1;
    state.visibleRowCount = frame.rows;
    state.frame = &frame;
    state.cellWidth = 8.0;
    state.cellHeight = 16.0;
    state.baseline = 12.0;
    state.itemWidth = 320.0;
    state.selectionColor = QColor(64, 128, 255, 96);
    state.searchMatchColor = QColor(255, 196, 0, 90);
    state.searchCurrentColor = QColor(255, 140, 0, 170);
    state.imeComposition = &ime;

    const auto inspectHighlights = [](QSGNode *root) {
        struct Summary {
            QVector<QSGGeometryNode *> highlightNodes;
            int zeroVertexNodes = 0;
        };
        Summary summary;
        QVector<QSGNode *> stack;
        if (root) stack.push_back(root);
        while (!stack.isEmpty()) {
            QSGNode *node = stack.takeLast();
            if (node->type() == QSGNode::GeometryNodeType) {
                auto *gn = static_cast<QSGGeometryNode *>(node);
                if (!gn->geometry() || gn->geometry()->vertexCount() == 0) ++summary.zeroVertexNodes;
                if (dynamic_cast<QSGVertexColorMaterial *>(gn->material())) summary.highlightNodes.push_back(gn);
            }
            for (QSGNode *child = node->firstChild(); child; child = child->nextSibling()) {
                stack.push_back(child);
            }
        }
        return summary;
    };

    TerminalSceneGraph::PaintResult result;
    std::unique_ptr<QSGNode> root(TerminalSceneGraph::sync(nullptr, state, result));
    QVERIFY(root != nullptr);
    auto initial = inspectHighlights(root.get());
    QCOMPARE(initial.zeroVertexNodes, 0);
    QCOMPARE(initial.highlightNodes.size(), 0);

    state.selectionHighlights = {{1, 2, 10, false}, {2, 0, 8, false}};
    root.reset(TerminalSceneGraph::sync(root.release(), state, result));
    auto firstDrag = inspectHighlights(root.get());
    QCOMPARE(firstDrag.zeroVertexNodes, 0);
    QCOMPARE(firstDrag.highlightNodes.size(), 1);
    QSGGeometryNode *activeSelectionNode = firstDrag.highlightNodes.first();
    QCOMPARE(activeSelectionNode->geometry()->vertexCount(), 8);
    QCOMPARE(activeSelectionNode->geometry()->indexCount(), 12);

    state.selectionHighlights = {{1, 2, 10, false}, {2, 0, 40, false}, {3, 0, 6, false}};
    root.reset(TerminalSceneGraph::sync(root.release(), state, result));
    auto extendedDrag = inspectHighlights(root.get());
    QCOMPARE(extendedDrag.zeroVertexNodes, 0);
    QCOMPARE(extendedDrag.highlightNodes.size(), 1);
    QCOMPARE(extendedDrag.highlightNodes.first(), activeSelectionNode);
    QCOMPARE(activeSelectionNode->geometry()->vertexCount(), 12);
    QCOMPARE(activeSelectionNode->geometry()->indexCount(), 18);

    state.selectionHighlights.clear();
    root.reset(TerminalSceneGraph::sync(root.release(), state, result));
    auto cleared = inspectHighlights(root.get());
    QCOMPARE(cleared.zeroVertexNodes, 0);
    QCOMPARE(cleared.highlightNodes.size(), 0);

    state.selectionHighlights = {{4, 1, 9, false}};
    state.searchHighlights = {{0, 0, 5, true}};
    root.reset(TerminalSceneGraph::sync(root.release(), state, result));
    auto reattached = inspectHighlights(root.get());
    QCOMPARE(reattached.zeroVertexNodes, 0);
    QCOMPARE(reattached.highlightNodes.size(), 2);

    state.selectionHighlights.clear();
    state.searchHighlights.clear();
    root.reset(TerminalSceneGraph::sync(root.release(), state, result));
    auto finalEmpty = inspectHighlights(root.get());
    QCOMPARE(finalEmpty.zeroVertexNodes, 0);
    QCOMPARE(finalEmpty.highlightNodes.size(), 0);
}

void TerminalSessionTest::mouseUngrabCancelsActiveSelectionGesture()
{
    QQuickWindow window;
    window.resize(400, 240);
    TerminalView view;
    view.setParentItem(window.contentItem());
    view.setSize(QSizeF(400, 240));
    const qreal cw = view.cellWidth();
    const qreal ch = view.cellHeight();
    QVERIFY(cw > 0.0 && ch > 0.0);

    const auto sendMove = [](QObject *target, const QPointF &pos, quint64 ts) {
        QMouseEvent move(QEvent::MouseMove, pos, pos, pos, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        move.setTimestamp(ts);
        QCoreApplication::sendEvent(target, &move);
        return move.isAccepted();
    };

    QMouseEvent press1(QEvent::MouseButtonPress, QPointF(cw * 0.25, ch * 0.5), QPointF(cw * 0.25, ch * 0.5),
                       QPointF(cw * 0.25, ch * 0.5), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    press1.setTimestamp(100);
    QCoreApplication::sendEvent(&window, &press1);
    QVERIFY(press1.isAccepted());

    QVERIFY(sendMove(&window, QPointF(cw * 5.25, ch * 0.5), 110));

    view.ungrabMouse();

    QVERIFY(!sendMove(&view, QPointF(cw * 8.25, ch * 0.5), 120));

    QMouseEvent press2(QEvent::MouseButtonPress, QPointF(cw * 0.25, ch * 1.5), QPointF(cw * 0.25, ch * 1.5),
                       QPointF(cw * 0.25, ch * 1.5), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    press2.setTimestamp(200);
    QCoreApplication::sendEvent(&view, &press2);
    QVERIFY(press2.isAccepted());

    QFocusEvent focusOut(QEvent::FocusOut, Qt::OtherFocusReason);
    QCoreApplication::sendEvent(&view, &focusOut);

    QVERIFY(!sendMove(&view, QPointF(cw * 8.25, ch * 1.5), 220));
}

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    TerminalSessionTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "terminal_session_test.moc"
