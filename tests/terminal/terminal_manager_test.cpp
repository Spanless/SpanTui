#include "terminal/api/terminal_manager.h"
#include "terminal/api/terminal_process.h"

#include <QDir>
#include <QTest>

#include <atomic>
#include <memory>
#include <mutex>

using namespace span::terminal;

namespace {

struct FakeLaunchLog {
    mutable std::mutex mutex;
    QStringList commands;
    TerminalProcess::ExitCallback lastExit;

    QStringList startedCommands() const
    {
        std::lock_guard<std::mutex> lock(mutex);
        return commands;
    }

    void triggerLastExit(quint32 code = 0)
    {
        TerminalProcess::ExitCallback callback;
        {
            std::lock_guard<std::mutex> lock(mutex);
            callback = std::move(lastExit);
        }
        if (callback) callback(code);
    }
};

class FakeManagerProcess final : public TerminalProcess {
public:
    explicit FakeManagerProcess(std::shared_ptr<FakeLaunchLog> log) : m_log(std::move(log)) {}

    bool start(const StartOptions &options, OutputCallback, ExitCallback exitCallback, QString *) override
    {
        m_running.store(true, std::memory_order_release);
        if (m_log) {
            std::lock_guard<std::mutex> lock(m_log->mutex);
            m_log->commands.append(options.commandLine);
            m_log->lastExit = std::move(exitCallback);
        }
        return true;
    }

    bool write(const QByteArray &, TerminalInputKind = TerminalInputKind::User) override { return isRunning(); }
    bool cancelPendingWritesAndInterrupt() override { return isRunning(); }
    void requestResize(int, int) override {}
    void stop() override { m_running.store(false, std::memory_order_release); }
    bool isRunning() const override { return m_running.load(std::memory_order_acquire); }
    qsizetype pendingWriteBytes() const override { return 0; }
    quint32 processId() const override { return isRunning() ? 100 : 0; }
    QList<quint32> jobProcessIds() const override { return {}; }

private:
    std::shared_ptr<FakeLaunchLog> m_log;
    std::atomic_bool m_running{false};
};

TerminalSession::ProcessFactory fakeProcessFactory(const std::shared_ptr<FakeLaunchLog> &log)
{
    return [log]() -> std::unique_ptr<TerminalProcess> { return std::make_unique<FakeManagerProcess>(log); };
}

TerminalSessionSpec spec(const QString &id, const QString &cwd, const QString &command = {})
{
    TerminalSessionSpec result;
    result.id = id;
    result.cwd = cwd;
    result.commandLine = command;
    return result;
}

} // namespace

class TerminalManagerTest final : public QObject {
    Q_OBJECT

private slots:
    void keepsBackgroundSessionsRunning();
    void repeatedRoutingDoesNotRestartExitedSession();
    void restartUsesLatestListedCommand();
};

void TerminalManagerTest::keepsBackgroundSessionsRunning()
{
    auto log = std::make_shared<FakeLaunchLog>();
    TerminalManager manager(nullptr, fakeProcessFactory(log));
    manager.synchronize({
        spec(QStringLiteral("first"), QDir::homePath()),
        spec(QStringLiteral("second"), QDir::homePath()),
    });
    QVERIFY(manager.session(QStringLiteral("first")));
    QVERIFY(manager.session(QStringLiteral("second")));
    QCOMPARE(manager.activeSession(), nullptr);

    manager.setActiveSession(QStringLiteral("first"));
    QTRY_VERIFY(manager.session(QStringLiteral("first"))->running());
    QVERIFY(!manager.session(QStringLiteral("second"))->running());

    manager.setActiveSession(QStringLiteral("second"));
    QTRY_VERIFY(manager.session(QStringLiteral("second"))->running());
    QVERIFY(manager.session(QStringLiteral("first"))->running());
    QCOMPARE(manager.activeSession(), manager.session(QStringLiteral("second")));
}

void TerminalManagerTest::repeatedRoutingDoesNotRestartExitedSession()
{
    auto log = std::make_shared<FakeLaunchLog>();
    TerminalManager manager(nullptr, fakeProcessFactory(log));
    manager.synchronize({
        spec(QStringLiteral("session"), QDir::homePath()),
        spec(QStringLiteral("other"), QDir::homePath()),
    });
    manager.setActiveSession(QStringLiteral("session"));
    QTRY_VERIFY(manager.activeSession()->running());
    QVERIFY(manager.activeSession()->launchAttempted());

    manager.activeSession()->stop();
    QVERIFY(!manager.activeSession()->running());
    manager.setActiveSession(QStringLiteral("session"));
    QVERIFY(!manager.activeSession()->running());

    manager.setActiveSession(QStringLiteral("other"));
    QTRY_VERIFY(manager.session(QStringLiteral("other"))->running());
    manager.setActiveSession(QStringLiteral("session"));
    QVERIFY(!manager.session(QStringLiteral("session"))->running());
    QCOMPARE(manager.activeSession(), manager.session(QStringLiteral("session")));

    manager.restartSession(QStringLiteral("session"));
    QTRY_VERIFY(manager.activeSession()->running());
    manager.activeSession()->stop();

    manager.setActiveSession(QStringLiteral("other"));
    QTRY_VERIFY(manager.session(QStringLiteral("other"))->running());
    manager.session(QStringLiteral("session"))->stop();
    manager.restartSession(QStringLiteral("session"));
    QCOMPARE(manager.activeSession(), manager.session(QStringLiteral("session")));
    QTRY_VERIFY(manager.session(QStringLiteral("session"))->running());
    manager.activeSession()->stop();
}

void TerminalManagerTest::restartUsesLatestListedCommand()
{
    auto log = std::make_shared<FakeLaunchLog>();
    TerminalManager manager(nullptr, fakeProcessFactory(log));
    const QString id = QStringLiteral("remote-session");
    const auto listed = [&](const QString &command) {
        return QVector<TerminalSessionSpec>{spec(id, QDir::tempPath(), command)};
    };

    manager.synchronize(listed(QStringLiteral("ssh host-a")));
    manager.setActiveSession(id);
    QTRY_VERIFY(manager.session(id)->running());
    QCOMPARE(log->startedCommands(), QStringList{QStringLiteral("ssh host-a")});

    log->triggerLastExit(0);
    QTRY_VERIFY(!manager.session(id)->running());

    manager.synchronize(listed(QStringLiteral("ssh host-b")));
    manager.synchronize(listed({}));
    QVERIFY(!manager.session(id)->running());

    manager.restartSession(id);
    QTRY_VERIFY(manager.session(id)->running());
    QCOMPARE(log->startedCommands(), (QStringList{QStringLiteral("ssh host-a"), QStringLiteral("ssh host-b")}));
}

std::unique_ptr<QObject> createTerminalManagerTest()
{
    return std::make_unique<TerminalManagerTest>();
}

#include "terminal_manager_test.moc"
