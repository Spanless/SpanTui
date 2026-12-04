#include "application/project_context.h"
#include "application/project_workspace_registry.h"
#include "application/settings_store.h"
#include "application/workspace_controller.h"
#include "git/git_repository_service.h"
#include "remote/remote_host_registry.h"
#include "terminal/api/terminal_manager.h"
#include "workspace/session_model.h"
#include "workspace/workspace_layout.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#include <memory>

using span::application::ProjectWorkspaceRegistry;
using span::application::WorkspaceController;
using span::remote::RemoteHostRegistry;
using span::terminal::TerminalManager;
using span::workspace::WorkspaceLayout;

namespace {

QString makeProject(const QTemporaryDir &dir, const QString &name)
{
    const QString path = dir.filePath(name);
    QDir().mkpath(path);
    return QFileInfo(path).canonicalFilePath();
}

void writeBytes(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(file.write(bytes), bytes.size());
}

void prepareSchema(const QString &databasePath)
{
    span::application::SettingsStore state;
    state.setDatabasePathForTesting(databasePath);
    QVERIFY(state.open());
}

QString tileKind(const WorkspaceLayout &layout, const QString &tileId)
{
    return layout.tileById(tileId).value(QStringLiteral("kind")).toString();
}

} // namespace

class WorkspaceControllerTest final : public QObject {
    Q_OBJECT

private slots:
    void createSessionAddsCatalogAndTerminalTile();
    void closingTerminalTileRespectsTerminationFlag();
    void removeProjectRules();
    void openFileReusesExistingEditorTile();
    void openDiffCreatesEditorTileAndDeduplicates();
    void remoteSessionAndForegroundVisibility();
};

void WorkspaceControllerTest::createSessionAddsCatalogAndTerminalTile()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString databasePath = dir.filePath(QStringLiteral("state.db"));
    const QString project = makeProject(dir, QStringLiteral("alpha"));
    prepareSchema(databasePath);

    ProjectWorkspaceRegistry projects(databasePath);
    WorkspaceLayout layout;
    SessionModel sessions;
    TerminalManager terminals;
    WorkspaceController controller(&projects, &layout, &sessions, &terminals);
    QVERIFY(projects.addProject(project));
    QCOMPARE(sessions.count(), 0);

    const QString tileId = controller.createSession(project);
    QVERIFY(!tileId.isEmpty());
    QCOMPARE(sessions.count(), 1);
    QCOMPARE(sessions.countForProject(project), 1);
    QCOMPARE(tileKind(layout, tileId), QStringLiteral("terminal"));
    QCOMPARE(layout.tileIdForSession(sessions.activeSessionId()), tileId);
}

void WorkspaceControllerTest::closingTerminalTileRespectsTerminationFlag()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString databasePath = dir.filePath(QStringLiteral("state.db"));
    const QString project = makeProject(dir, QStringLiteral("alpha"));
    prepareSchema(databasePath);

    ProjectWorkspaceRegistry projects(databasePath);
    WorkspaceLayout layout;
    SessionModel sessions;
    TerminalManager terminals;
    WorkspaceController controller(&projects, &layout, &sessions, &terminals);
    QVERIFY(projects.addProject(project));

    const QString retainedTileId = controller.createSession(project);
    const QString retainedSessionId = sessions.activeSessionId();
    const QString tileId = controller.createSession(project);
    const QString sessionId = sessions.activeSessionId();
    QVERIFY(terminals.createSession(retainedSessionId, project) != nullptr);
    QVERIFY(terminals.createSession(sessionId, project) != nullptr);

    // Without termination: tile closes, session & live terminal remain and reopen cleanly.
    QVERIFY(controller.closeTerminalTile(tileId, false));
    QCOMPARE(sessions.count(), 2);
    QVERIFY(layout.tileIdForSession(sessionId).isEmpty());
    QVERIFY(terminals.session(sessionId) != nullptr);
    const QString reopened = controller.showSession(sessionId);
    QVERIFY(!reopened.isEmpty());
    QCOMPARE(layout.tileIdForSession(sessionId), reopened);

    // With termination: tile, catalog entry, and terminal process owner are all removed.
    QVERIFY(controller.closeTerminalTile(reopened, true));
    QCOMPARE(sessions.count(), 1);
    QVERIFY(layout.tileById(reopened).isEmpty());
    QVERIFY(terminals.session(sessionId) == nullptr);
    QCOMPARE(sessions.activeSessionId(), retainedSessionId);
    QCOMPARE(layout.tileIdForSession(retainedSessionId), retainedTileId);
}

void WorkspaceControllerTest::removeProjectRules()
{
    // Refused while a session or editor tile exists; allowed once cleaned up.
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString databasePath = dir.filePath(QStringLiteral("state.db"));
        const QString project = makeProject(dir, QStringLiteral("alpha"));
        prepareSchema(databasePath);

        ProjectWorkspaceRegistry projects(databasePath);
        WorkspaceLayout layout;
        SessionModel sessions;
        TerminalManager terminals;
        WorkspaceController controller(&projects, &layout, &sessions, &terminals);
        QVERIFY(projects.addProject(project));
        QVERIFY(!controller.createSession(project).isEmpty());
        const QString editor = controller.createProjectTile(QStringLiteral("editor"), project);
        QVERIFY(!editor.isEmpty());

        QSignalSpy errors(&controller, &WorkspaceController::errorOccurred);
        QVERIFY(!controller.removeProject(project));
        QCOMPARE(errors.size(), 1);

        QVERIFY(controller.removeSession(sessions.activeSessionId()));
        QVERIFY(!controller.removeProject(project));
        QVERIFY(controller.requestCloseTile(editor));
        QVERIFY(controller.removeProject(project));
        QVERIFY(!projects.contains(project));
    }

    // Missing folder discards its sessions and tiles on removal.
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString databasePath = dir.filePath(QStringLiteral("state.db"));
        const QString project = makeProject(dir, QStringLiteral("vanished"));
        prepareSchema(databasePath);

        ProjectWorkspaceRegistry projects(databasePath);
        WorkspaceLayout layout;
        SessionModel sessions;
        TerminalManager terminals;
        WorkspaceController controller(&projects, &layout, &sessions, &terminals);
        QVERIFY(projects.addProject(project));
        QVERIFY(!sessions.addSession(QStringLiteral("shell"), project, project).isEmpty());
        const QString editor = controller.createProjectTile(QStringLiteral("editor"), project);
        QVERIFY(!editor.isEmpty());

        QVERIFY(QDir(project).removeRecursively());
        QSignalSpy errors(&controller, &WorkspaceController::errorOccurred);
        QVERIFY(controller.createSession(project).isEmpty());
        QCOMPARE(errors.size(), 1);

        QVERIFY(controller.removeProject(project));
        QVERIFY(!projects.contains(project));
        QCOMPARE(sessions.countForProject(project), 0);
        QVERIFY(layout.tileById(editor).isEmpty());
    }
}

void WorkspaceControllerTest::openFileReusesExistingEditorTile()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString databasePath = dir.filePath(QStringLiteral("state.db"));
    const QString project = makeProject(dir, QStringLiteral("alpha"));
    const QString filePath = QDir(project).filePath(QStringLiteral("notes.txt"));
    const QString script = QDir(project).filePath(QStringLiteral("tool run.bat"));
    writeBytes(filePath, "hello\n");
    writeBytes(script, "@echo off\n");
    prepareSchema(databasePath);

    ProjectWorkspaceRegistry projects(databasePath);
    WorkspaceLayout layout;
    SessionModel sessions;
    TerminalManager terminals;
    WorkspaceController controller(&projects, &layout, &sessions, &terminals);
    QVERIFY(projects.addProject(project));

    const QString first = controller.openFile(project, filePath);
    QVERIFY(!first.isEmpty());
    QCOMPARE(tileKind(layout, first), QStringLiteral("editor"));
    QCOMPARE(controller.openFile(project, filePath), first);
    QCOMPARE(controller.openFile(project, QStringLiteral("notes.txt")), first);

    QSignalSpy errors(&controller, &WorkspaceController::errorOccurred);
    QCOMPARE(controller.openFileUrl(project, QUrl::fromLocalFile(script)), first);
    QCOMPARE(errors.count(), 0);
    QVERIFY(controller.openFileUrl(project, QUrl::fromLocalFile(project)).isEmpty());
    QVERIFY(controller.openFileUrl(project, QUrl::fromLocalFile(QDir(project).filePath(QStringLiteral("missing.md"))))
                .isEmpty());
    QVERIFY(controller.openFileUrl(project, QUrl(QStringLiteral("https://example.com/a.md"))).isEmpty());
    QCOMPARE(errors.count(), 3);
}

void WorkspaceControllerTest::openDiffCreatesEditorTileAndDeduplicates()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString databasePath = dir.filePath(QStringLiteral("state.db"));
    const QString project = makeProject(dir, QStringLiteral("alpha"));
    const QString filePath = QDir(project).filePath(QStringLiteral("src/main.cpp"));
    QVERIFY(QDir().mkpath(QDir(project).filePath(QStringLiteral("src"))));
    writeBytes(filePath, "int main() { return 0; }\n");
    prepareSchema(databasePath);

    ProjectWorkspaceRegistry projects(databasePath);
    projects.setGitEnabled(false);
    WorkspaceLayout layout;
    SessionModel sessions;
    TerminalManager terminals;
    WorkspaceController controller(&projects, &layout, &sessions, &terminals);
    QVERIFY(projects.addProject(project));
    QVERIFY(layout.tileIdForKindAndProject(QStringLiteral("editor"), project).isEmpty());

    const QString tileId = controller.openDiff(project, QStringLiteral("changes"), QStringLiteral("src/main.cpp"), {},
                                               {}, QStringLiteral("modified"));
    QVERIFY(!tileId.isEmpty());
    QCOMPARE(tileKind(layout, tileId), QStringLiteral("editor"));
    QCOMPARE(layout.focusedTileId(), tileId);

    DocumentManager *docs = controller.projectContext(project)->existingEditorDocuments(tileId);
    QVERIFY(docs != nullptr);
    QCOMPARE(docs->rowCount(), 1);
    QCOMPARE(docs->activeIndex(), 0);
    QVERIFY(docs->activeIsDiff());
    QCOMPARE(docs->activeDiffScope(), QStringLiteral("changes"));
    QVERIFY(docs->activeDiffCommit().isEmpty());
    QCOMPARE(docs->activeDiffFilePath(), QStringLiteral("src/main.cpp"));
    QCOMPARE(docs->activeDiffStatus(), QStringLiteral("modified"));

    // Repeated working-tree diff deduplicates and reuses the existing editor tile.
    QCOMPARE(controller.openDiff(project, QStringLiteral("changes"), QStringLiteral("src/main.cpp")), tileId);
    QCOMPARE(docs->rowCount(), 1);

    // Commit diff (including a deleted historical path) opens as a separate tab in the same editor tile.
    const QString commitHash = QStringLiteral("a1b2c3d4e5f60718293a4b5c6d7e8f9012345678");
    QCOMPARE(controller.openDiff(project, QStringLiteral("commit"), QStringLiteral("src/removed.cpp"), commitHash,
                                 QStringLiteral("src/legacy.cpp"), QStringLiteral("deleted")),
             tileId);
    QCOMPARE(docs->rowCount(), 2);
    QCOMPARE(docs->activeIndex(), 1);
    QCOMPARE(docs->activeDiffScope(), QStringLiteral("commit"));
    QCOMPARE(docs->activeDiffCommit(), commitHash);
    QCOMPARE(docs->activeDiffFilePath(), QStringLiteral("src/removed.cpp"));
    QCOMPARE(docs->activeDiffOldPath(), QStringLiteral("src/legacy.cpp"));
    QCOMPARE(docs->activeDiffStatus(), QStringLiteral("deleted"));

    QCOMPARE(controller.openDiff(project, QStringLiteral("commit"), QStringLiteral("src/removed.cpp"), commitHash),
             tileId);
    QCOMPARE(docs->rowCount(), 2);

    // Focusing back to the working-tree diff activates tab 0 without adding duplicates.
    QCOMPARE(controller.openDiff(project, QStringLiteral("changes"), QStringLiteral("src/main.cpp")), tileId);
    QCOMPARE(docs->rowCount(), 2);
    QCOMPARE(docs->activeIndex(), 0);

    // Opening the editable file coexists cleanly alongside the diff tabs.
    QCOMPARE(controller.openFile(project, filePath), tileId);
    QCOMPARE(docs->rowCount(), 3);
    QCOMPARE(docs->activeIndex(), 2);
    QVERIFY(!docs->activeIsDiff());

    // Invalid commit ids, path traversal, and invalid oldPath are rejected.
    QSignalSpy errors(&controller, &WorkspaceController::errorOccurred);
    QVERIFY(
        controller.openDiff(project, QStringLiteral("commit"), QStringLiteral("src/main.cpp"), QStringLiteral("--exec"))
            .isEmpty());
    QVERIFY(
        controller.openDiff(project, QStringLiteral("commit"), QStringLiteral("src/main.cpp"), QStringLiteral("abc"))
            .isEmpty());
    QVERIFY(controller.openDiff(project, QStringLiteral("changes"), QStringLiteral("../escape.cpp")).isEmpty());
    QVERIFY(controller
                .openDiff(project, QStringLiteral("changes"), QStringLiteral("src/main.cpp"), {},
                          QStringLiteral("../escape.cpp"))
                .isEmpty());
    QVERIFY(controller
                .openDiff(project, QStringLiteral("commit"), QStringLiteral("src/main.cpp"), commitHash,
                          QStringLiteral("/etc/passwd"))
                .isEmpty());
    QCOMPARE(errors.count(), 5);

    QVERIFY(controller.requestCloseTile(tileId));
    QVERIFY(layout.tileById(tileId).isEmpty());
}

void WorkspaceControllerTest::remoteSessionAndForegroundVisibility()
{
    // Remote host scope binding and teardown.
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString databasePath = dir.filePath(QStringLiteral("state.db"));
        const QString project = makeProject(dir, QStringLiteral("alpha"));
        prepareSchema(databasePath);

        ProjectWorkspaceRegistry projects(databasePath);
        projects.setGitEnabled(false);
        RemoteHostRegistry remotes(databasePath, nullptr);
        WorkspaceLayout layout;
        SessionModel sessions;
        TerminalManager terminals;
        WorkspaceController controller(&projects, &layout, &sessions, &terminals, &remotes);
        QVERIFY(projects.addProject(project));
        const QString hostId = remotes.saveHost(
            {{QStringLiteral("host"), QStringLiteral("example.com")}, {QStringLiteral("name"), QStringLiteral("web")}});
        QVERIFY(!hostId.isEmpty());

        QVERIFY(controller.createRemoteSession(QStringLiteral("missing")).isEmpty());
        QVERIFY(!controller.createSession(project).isEmpty());
        QCOMPARE(controller.boundTerminalProjectPath(), project);
        const QString remoteTile = controller.createRemoteSession(hostId);
        QVERIFY(!remoteTile.isEmpty());
        QCOMPARE(controller.boundRemoteHostId(), hostId);
        QCOMPARE(controller.boundTerminalProjectPath(), QString());
        QVERIFY(controller.remoteContext(hostId) != nullptr);
        QCOMPARE(controller.remoteContextForScope(QStringLiteral("remote:") + hostId),
                 controller.remoteContext(hostId));
        QCOMPARE(controller.remoteContextForScope(project), nullptr);

        QVERIFY(controller.removeRemoteHost(hostId));
        QVERIFY(sessions.sessionsForRemoteHost(hostId).isEmpty());
        QVERIFY(layout.tileById(remoteTile).isEmpty());
        QVERIFY(controller.boundRemoteHostId().isEmpty());
    }

    // Foreground polling follows shown/bound projects; openProjectFolder adds then reuses.
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString databasePath = dir.filePath(QStringLiteral("state.db"));
        const QString alpha = makeProject(dir, QStringLiteral("alpha"));
        const QString beta = makeProject(dir, QStringLiteral("beta"));
        prepareSchema(databasePath);

        ProjectWorkspaceRegistry projects(databasePath);
        projects.setGitEnabled(false);
        WorkspaceLayout layout;
        SessionModel sessions;
        TerminalManager terminals;
        WorkspaceController controller(&projects, &layout, &sessions, &terminals);
        QVERIFY(projects.addProject(alpha));
        const auto git = [&projects](const QString &project) {
            return projects.contextForProject(project)->gitRepository();
        };
        QVERIFY(!git(alpha)->foreground());

        const QString alphaTile = controller.createProjectTile(QStringLiteral("editor"), alpha);
        QVERIFY(git(alpha)->foreground());
        QVERIFY(controller.requestCloseTile(alphaTile));
        QVERIFY(!git(alpha)->foreground());

        const QString betaTile = controller.openProjectFolder(beta);
        QVERIFY(!betaTile.isEmpty());
        QVERIFY(projects.contains(beta));
        QCOMPARE(sessions.countForProject(beta), 1);
        QVERIFY(git(beta)->foreground());
        QVERIFY(controller.closeTerminalTile(betaTile, false));
        QVERIFY(!controller.openProjectFolder(beta).isEmpty());
        QCOMPARE(sessions.countForProject(beta), 1);
        QVERIFY(!controller.openProjectFolder(beta, true).isEmpty());
        QCOMPARE(sessions.countForProject(beta), 2);
        QVERIFY(controller.openProjectFolder(dir.filePath(QStringLiteral("missing"))).isEmpty());
    }
}

namespace spantui::test {
std::unique_ptr<QObject> createWorkspaceControllerTest()
{
    return std::make_unique<WorkspaceControllerTest>();
}
} // namespace spantui::test

#include "workspace_controller_test.moc"
