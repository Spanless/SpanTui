#include "application/project_workspace_registry.h"
#include "application/settings_store.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using span::application::ProjectWorkspaceRegistry;

namespace {

QString makeProject(const QTemporaryDir &dir, const QString &name)
{
    const QString path = dir.filePath(name);
    QDir().mkpath(path);
    return QFileInfo(path).canonicalFilePath();
}

void prepareSchema(const QString &databasePath)
{
    span::application::SettingsStore state;
    state.setDatabasePathForTesting(databasePath);
    QVERIFY(state.open());
}

bool writeText(const QString &path, const QByteArray &text)
{
    QDir().mkpath(QFileInfo(path).path());
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(text) == text.size();
}

bool linkWorktree(const QString &main, const QString &worktree, const QString &id, const QByteArray &branch)
{
    const QString admin = main + QStringLiteral("/.git/worktrees/") + id;
    return writeText(main + QStringLiteral("/.git/HEAD"), "ref: refs/heads/main\n")
        && writeText(admin + QStringLiteral("/gitdir"), (worktree + QStringLiteral("/.git\n")).toUtf8())
        && writeText(admin + QStringLiteral("/commondir"), "../..\n")
        && writeText(admin + QStringLiteral("/HEAD"), "ref: refs/heads/" + branch + '\n')
        && writeText(worktree + QStringLiteral("/.git"), ("gitdir: " + admin + '\n').toUtf8());
}

QVariantList worktreesOf(const ProjectWorkspaceRegistry &registry, int row)
{
    return registry.data(registry.index(row), ProjectWorkspaceRegistry::WorktreesRole).toList();
}

} // namespace

class ProjectWorkspaceRegistryTest final : public QObject {
    Q_OBJECT

private slots:
    void addAndRemoveProjectPersistsCanonicalPath();
    void missingFolderStaysRemovable();
    void refreshProjectUpdatesOnlyTargetedProjectBranch();
    void worktreeNestsUnderMainProject();
    void mainProjectAdoptsListedWorktrees();
};

void ProjectWorkspaceRegistryTest::addAndRemoveProjectPersistsCanonicalPath()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString databasePath = dir.filePath(QStringLiteral("state.db"));
    const QString project = makeProject(dir, QStringLiteral("alpha"));
    prepareSchema(databasePath);

    {
        ProjectWorkspaceRegistry registry(databasePath);
        QSignalSpy errors(&registry, &ProjectWorkspaceRegistry::errorOccurred);
        QVERIFY(!registry.addProject(dir.filePath(QStringLiteral("missing"))));
        QCOMPARE(errors.size(), 1);
        QVERIFY(registry.addProject(project));
        QVERIFY(registry.addProject(project));
        QCOMPARE(registry.count(), 1);
        QVERIFY(registry.contains(project));
        QCOMPARE(registry.canonicalProjectPath(project), project);
    }

    {
        ProjectWorkspaceRegistry reloaded(databasePath);
        QCOMPARE(reloaded.count(), 1);
        QCOMPARE(reloaded.projectPaths(), QStringList{project});
        QVERIFY(reloaded.removeProject(project));
        QVERIFY(!reloaded.removeProject(project));
    }

    ProjectWorkspaceRegistry empty(databasePath);
    QCOMPARE(empty.count(), 0);
}

void ProjectWorkspaceRegistryTest::missingFolderStaysRemovable()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString databasePath = dir.filePath(QStringLiteral("state.db"));
    const QString project = makeProject(dir, QStringLiteral("alpha"));
    prepareSchema(databasePath);

    {
        ProjectWorkspaceRegistry registry(databasePath);
        QVERIFY(registry.addProject(project));
        QVERIFY(registry.isAvailable(project));
        QVERIFY(QDir(project).removeRecursively());

        QSignalSpy changed(&registry, &QAbstractItemModel::dataChanged);
        registry.refreshFolders();
        QTRY_VERIFY_WITH_TIMEOUT(!registry.refreshing(), 5000);
        QCOMPARE(changed.count(), 1);
        QVERIFY(!registry.isAvailable(project));
        QVERIFY(!registry.data(registry.index(0), ProjectWorkspaceRegistry::AvailableRole).toBool());
        registry.refreshFolders();
        QTRY_VERIFY_WITH_TIMEOUT(!registry.refreshing(), 5000);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(registry.canonicalProjectPath(project), QString());
        QCOMPARE(registry.registeredPath(project), project);
    }

    ProjectWorkspaceRegistry reloaded(databasePath);
    QCOMPARE(reloaded.count(), 1);
    QTRY_VERIFY_WITH_TIMEOUT(!reloaded.refreshing(), 5000);
    QVERIFY(!reloaded.isAvailable(project));
    QVERIFY(!reloaded.data(reloaded.index(0), ProjectWorkspaceRegistry::AvailableRole).toBool());
    QVERIFY(reloaded.removeProject(project));
    QCOMPARE(reloaded.count(), 0);
}

void ProjectWorkspaceRegistryTest::refreshProjectUpdatesOnlyTargetedProjectBranch()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString databasePath = dir.filePath(QStringLiteral("state.db"));
    const QString alpha = makeProject(dir, QStringLiteral("alpha"));
    const QString beta = makeProject(dir, QStringLiteral("beta"));
    QVERIFY(writeText(alpha + QStringLiteral("/.git/HEAD"), "ref: refs/heads/main\n"));
    QVERIFY(writeText(beta + QStringLiteral("/.git/HEAD"), "ref: refs/heads/main\n"));
    prepareSchema(databasePath);

    ProjectWorkspaceRegistry registry(databasePath);
    QVERIFY(registry.addProject(alpha));
    QVERIFY(registry.addProject(beta));
    QCOMPARE(registry.data(registry.index(0), ProjectWorkspaceRegistry::BranchRole).toString(), QStringLiteral("main"));
    QCOMPARE(registry.data(registry.index(1), ProjectWorkspaceRegistry::BranchRole).toString(), QStringLiteral("main"));

    QVERIFY(writeText(alpha + QStringLiteral("/.git/HEAD"), "ref: refs/heads/release\n"));
    QVERIFY(writeText(beta + QStringLiteral("/.git/HEAD"), "ref: refs/heads/other\n"));
    QSignalSpy changed(&registry, &QAbstractItemModel::dataChanged);
    registry.refreshProject(alpha);
    QTRY_VERIFY_WITH_TIMEOUT(!registry.refreshing(), 5000);
    QCOMPARE(changed.count(), 1);
    QCOMPARE(registry.data(registry.index(0), ProjectWorkspaceRegistry::BranchRole).toString(),
             QStringLiteral("release"));
    QCOMPARE(registry.data(registry.index(1), ProjectWorkspaceRegistry::BranchRole).toString(), QStringLiteral("main"));
}

void ProjectWorkspaceRegistryTest::worktreeNestsUnderMainProject()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString databasePath = dir.filePath(QStringLiteral("state.db"));
    const QString main = makeProject(dir, QStringLiteral("app"));
    const QString worktree = makeProject(dir, QStringLiteral("worktrees/app/feature"));
    const QString other = makeProject(dir, QStringLiteral("worktrees/app/other"));
    QVERIFY(linkWorktree(main, worktree, QStringLiteral("feature"), "feature/login"));
    QVERIFY(linkWorktree(main, other, QStringLiteral("other"), "other"));
    prepareSchema(databasePath);

    {
        ProjectWorkspaceRegistry registry(databasePath);
        QVERIFY(registry.addProject(main));
        QVERIFY(registry.isGitRepository(main));
        QCOMPARE(registry.rowCount(), 1);
        QVERIFY(worktreesOf(registry, 0).isEmpty());
        QVariantList unlisted = registry.unlistedWorktrees(main);
        QCOMPARE(unlisted.size(), 2);
        QCOMPARE(unlisted.first().toMap().value(QStringLiteral("branch")).toString(), QStringLiteral("feature/login"));

        QVERIFY(registry.setExpanded(main, false));
        QVERIFY(registry.addProject(worktree));
        QCOMPARE(registry.rowCount(), 1);
        QCOMPARE(registry.count(), 2);
        QCOMPARE(registry.parentProject(worktree), main);
        QCOMPARE(registry.worktreePaths(main), QStringList{worktree});
        QCOMPARE(registry.data(registry.index(0), ProjectWorkspaceRegistry::ExpandedRole).toBool(), true);
        QCOMPARE(worktreesOf(registry, 0).first().toMap().value(QStringLiteral("path")).toString(), worktree);

        QVERIFY(registry.removeProject(worktree));
        QCOMPARE(registry.count(), 1);
        QVERIFY(registry.addProject(worktree));
        QVERIFY(registry.addProject(other));
        QCOMPARE(registry.count(), 3);
    }

    {
        ProjectWorkspaceRegistry reloaded(databasePath);
        QCOMPARE(reloaded.rowCount(), 1);
        QCOMPARE(reloaded.count(), 3);
        QCOMPARE(reloaded.parentProject(other), main);
        QVERIFY(reloaded.removeProject(main));
        QCOMPARE(reloaded.count(), 0);
    }

    ProjectWorkspaceRegistry empty(databasePath);
    QCOMPARE(empty.count(), 0);
    QVERIFY(QFileInfo(worktree).isDir());
    QVERIFY(QFileInfo(main).isDir());
}

void ProjectWorkspaceRegistryTest::mainProjectAdoptsListedWorktrees()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString databasePath = dir.filePath(QStringLiteral("state.db"));
    const QString main = makeProject(dir, QStringLiteral("app"));
    const QString worktree = makeProject(dir, QStringLiteral("worktrees/app/feature"));
    QVERIFY(linkWorktree(main, worktree, QStringLiteral("feature"), "feature"));
    prepareSchema(databasePath);

    ProjectWorkspaceRegistry registry(databasePath);
    QVERIFY(registry.addProject(worktree));
    QCOMPARE(registry.rowCount(), 1);
    QCOMPARE(registry.parentProject(worktree), QString());

    QVERIFY(registry.addProject(main));
    QCOMPARE(registry.rowCount(), 1);
    QCOMPARE(registry.count(), 2);
    QCOMPARE(registry.parentProject(worktree), main);
    QCOMPARE(registry.data(registry.index(0), ProjectWorkspaceRegistry::PathRole).toString(), main);
}

namespace spantui::test {
std::unique_ptr<QObject> createProjectWorkspaceRegistryTest()
{
    return std::make_unique<ProjectWorkspaceRegistryTest>();
}
} // namespace spantui::test

#include "project_workspace_registry_test.moc"
