#include "application/preferences.h"
#include "application/session_terminal_routing.h"
#include "application/shell_profile_registry.h"
#include "remote/remote_host_registry.h"
#include "terminal/api/terminal_manager.h"
#include "terminal/api/terminal_session.h"
#include "workspace/scope.h"
#include "workspace/session_model.h"

#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using span::application::ShellProfileRegistry;
using span::remote::RemoteHostRegistry;
using span::terminal::TerminalManager;
using span::terminal::TerminalSession;

namespace {

QString projectPath(const QTemporaryDir &dir, const QString &name)
{
    const QString path = dir.filePath(name);
    QDir().mkpath(path);
    return QFileInfo(path).canonicalFilePath();
}

struct Workspace {
    explicit Workspace(const QTemporaryDir &dir)
    {
        const QString databasePath = dir.filePath(QStringLiteral("state.db"));
        state.store.setSessionModel(&sessions);
        state.store.setDatabasePathForTesting(databasePath);
        initialized = state.open(span::application::SettingsStore::Mode::Workspace);
        shells = std::make_unique<ShellProfileRegistry>(&state.terminal);
        remoteHosts = std::make_unique<RemoteHostRegistry>(databasePath, nullptr);
        span::application::connectSessionTerminals(&sessions, &terminals, remoteHosts.get(), shells.get());
    }

    SessionModel sessions;
    TerminalManager terminals;
    span::application::Preferences state;
    bool initialized = false;
    std::unique_ptr<ShellProfileRegistry> shells;
    std::unique_ptr<RemoteHostRegistry> remoteHosts;
};

} // namespace

class WorkspaceSessionRoutingTest final : public QObject {
    Q_OBJECT

private slots:
    void removingCatalogSessionDropsItsLiveProcess();
    void remoteSessionOfUnknownHostIsNotLaunched();
};

void WorkspaceSessionRoutingTest::removingCatalogSessionDropsItsLiveProcess()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString projectA = projectPath(dir, QStringLiteral("alpha"));
    const QString projectB = projectPath(dir, QStringLiteral("beta"));

    Workspace workspace(dir);
    QVERIFY(workspace.initialized);
    SessionModel &sessions = workspace.sessions;
    TerminalManager &manager = workspace.terminals;
    sessions.addSession(QStringLiteral("alpha"), projectA, projectA);
    const QString idA = sessions.activeSessionId();
    sessions.addSession(QStringLiteral("beta"), projectB, projectB);
    const QString idB = sessions.activeSessionId();

    QTRY_VERIFY(manager.session(idA) && manager.session(idA)->running());
    QTRY_VERIFY(manager.session(idB) && manager.session(idB)->running());
    QCOMPARE(manager.activeSession(), manager.session(idB));

    // Activation switches focus while keeping background processes alive.
    const int alphaIndex = sessions.indexForSessionId(idA);
    QVERIFY(alphaIndex >= 0);
    sessions.activate(alphaIndex);
    QCOMPARE(manager.activeSession(), manager.session(idA));
    QVERIFY(manager.session(idB)->running());

    // Renaming a catalog session keeps its live terminal instance and process intact.
    TerminalSession *terminalA = manager.session(idA);
    QTRY_VERIFY(terminalA->processId() != 0);
    const quint32 pidA = terminalA->processId();
    sessions.renameSession(alphaIndex, QStringLiteral("renamed alpha"));
    QCOMPARE(manager.session(idA), terminalA);
    QCOMPARE(terminalA->processId(), pidA);

    // Removing catalog sessions drops their live processes.
    sessions.removeSession(sessions.indexForSessionId(idA));
    QTRY_VERIFY(manager.session(idA) == nullptr);
    sessions.removeSession(sessions.indexForSessionId(idB));
    QTRY_VERIFY(manager.session(idB) == nullptr);
    QVERIFY(sessions.activeSessionId().isEmpty());
}

void WorkspaceSessionRoutingTest::remoteSessionOfUnknownHostIsNotLaunched()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString project = projectPath(dir, QStringLiteral("local"));
    Workspace workspace(dir);
    QVERIFY(workspace.initialized);
    const QString scope = span::workspace::Scope::remoteHost(QStringLiteral("missing-host")).key();
    const QString remoteId = workspace.sessions.addSession(QStringLiteral("remote"), QString(), scope);
    QVERIFY(!remoteId.isEmpty());
    const QString localId = workspace.sessions.addSession(QStringLiteral("local"), project, project);

    QTRY_VERIFY(workspace.terminals.session(localId));
    QVERIFY(workspace.terminals.session(remoteId) == nullptr);
}

namespace spantui::test {
std::unique_ptr<QObject> createWorkspaceSessionRoutingTest()
{
    return std::make_unique<WorkspaceSessionRoutingTest>();
}
} // namespace spantui::test

#include "workspace_session_routing_test.moc"
