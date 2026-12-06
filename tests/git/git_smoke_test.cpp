#include "git/git_constants.h"
#include "git/git_repository_service.h"
#include "git/git_worktree_commands.h"
#include "git/git_worktree_layout.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QVariantMap>

#define GIT_TRY_VERIFY(expr, timeoutMs) QVERIFY2(QTest::qWaitFor([&]() { return bool(expr); }, timeoutMs), #expr)
#define GIT_TRY_COMPARE(actual, expected, timeoutMs)                                                                   \
    do {                                                                                                               \
        (void)QTest::qWaitFor([&]() { return (actual) == (expected); }, timeoutMs);                                    \
        QCOMPARE(actual, expected);                                                                                    \
    } while (false)

namespace {

struct CommandResult {
    bool started = false;
    bool finished = false;
    int exitCode = -1;
    QByteArray stdoutBytes;
    QByteArray stderrBytes;

    bool succeeded() const { return started && finished && exitCode == 0; }
};

CommandResult run(const QString &directory, const QStringList &arguments, int timeoutMs = 10000)
{
    QProcess process;
    QStringList args{QStringLiteral("-C"), directory};
    args.append(arguments);
    process.start(QStringLiteral("git"), args);
    CommandResult result;
    result.started = process.waitForStarted(timeoutMs);
    if (!result.started) {
        result.stderrBytes = process.errorString().toUtf8();
        return result;
    }
    result.finished = process.waitForFinished(timeoutMs);
    if (!result.finished) {
        process.kill();
        process.waitForFinished();
    }
    result.exitCode = process.exitCode();
    result.stdoutBytes = process.readAllStandardOutput();
    result.stderrBytes = process.readAllStandardError();
    return result;
}

bool initializeRepository(const QString &directory)
{
    return run(directory, {QStringLiteral("init"), QStringLiteral("-b"), QStringLiteral("main")}).succeeded()
        && run(directory, {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Span Test")})
               .succeeded()
        && run(directory, {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("span@example.com")})
               .succeeded()
        && run(directory, {QStringLiteral("config"), QStringLiteral("commit.gpgsign"), QStringLiteral("false")})
               .succeeded()
        && run(directory, {QStringLiteral("config"), QStringLiteral("core.autocrlf"), QStringLiteral("false")})
               .succeeded();
}

bool writeFile(const QString &path, const QByteArray &contents)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(contents) == contents.size();
}

bool commitFile(const QString &repository, const QString &path, const QByteArray &contents)
{
    return writeFile(QDir(repository).filePath(path), contents)
        && run(repository, {QStringLiteral("add"), QStringLiteral("--"), path}).succeeded()
        && run(repository, {QStringLiteral("commit"), QStringLiteral("-m"), path}).succeeded();
}

QVariantMap rowWithPath(GitItemModel *model, const QString &path)
{
    for (int row = 0; row < model->count(); ++row) {
        const QVariantMap item = model->itemAt(row);
        if (item.value(QStringLiteral("path")).toString() == path) return item;
    }
    return QVariantMap();
}

QString canonical(const QString &path)
{
    return QFileInfo(path).canonicalFilePath();
}

struct Outcome {
    bool done = false;
    bool ok = false;
    QString error;
};

} // namespace

class GitSmokeTest final : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void readsRepositoryStatesAndLinkedWorktree();
    void createsListsAndDeletesWorktree();
};

void GitSmokeTest::initTestCase()
{
    if (!run(QDir::currentPath(), {QStringLiteral("--version")}).succeeded()) QSKIP("git is not available");
    qputenv("GIT_CEILING_DIRECTORIES", QDir::toNativeSeparators(QDir::tempPath()).toLocal8Bit());
}

void GitSmokeTest::readsRepositoryStatesAndLinkedWorktree()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString repository = root.filePath(QStringLiteral("repository"));
    const QString nested = QDir(repository).filePath(QStringLiteral("nested/project"));
    const QString worktree = root.filePath(QStringLiteral("linked"));
    QVERIFY(QDir().mkpath(nested));
    QVERIFY(initializeRepository(repository));

    QVERIFY(writeFile(QDir(repository).filePath(QStringLiteral("tracked.txt")), "first\n"));
    QVERIFY(run(repository, {QStringLiteral("add"), QStringLiteral("tracked.txt")}).succeeded());
    QVERIFY(run(repository, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("initial")}).succeeded());
    QVERIFY(writeFile(QDir(repository).filePath(QStringLiteral("second.txt")), "second\n"));
    QVERIFY(run(repository, {QStringLiteral("add"), QStringLiteral("second.txt")}).succeeded());
    QVERIFY(run(repository, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("second")}).succeeded());
    QVERIFY(writeFile(QDir(repository).filePath(QStringLiteral("tracked.txt")), "changed\n"));
    QVERIFY(writeFile(QDir(repository).filePath(QStringLiteral("untracked.txt")), "new\n"));
    QVERIFY(QDir(repository).mkpath(QStringLiteral("fresh")));
    QVERIFY(writeFile(QDir(repository).filePath(QStringLiteral("fresh/inner.txt")), "a\nb\n"));

    {
        GitRepositoryService service;
        service.setProjectPath(nested);
        GIT_TRY_VERIFY(service.available(), 5000);
        GIT_TRY_VERIFY(!service.busy(), 5000);
        QCOMPARE(QDir::cleanPath(service.repositoryRoot()), QDir::cleanPath(repository));
        QCOMPARE(service.currentBranch(), QStringLiteral("main"));
        GIT_TRY_VERIFY(service.history()->count() >= 2, 5000);
        QCOMPARE(service.history()->itemAt(0).value(QStringLiteral("subject")).toString(), QStringLiteral("second"));

        const QVariantMap statuses = service.statusMap();
        QCOMPARE(statuses.value(QStringLiteral("tracked.txt")).toString(), QStringLiteral("modified"));
        QCOMPARE(statuses.value(QStringLiteral("untracked.txt")).toString(), QStringLiteral("added"));
        QCOMPARE(statuses.value(QStringLiteral("fresh/inner.txt")).toString(), QStringLiteral("added"));
        QVERIFY(!statuses.contains(QStringLiteral("fresh/")));

        GIT_TRY_VERIFY(service.commitChanges()->count() == 3, 5000);
        const auto bodyLines = [&service](const QString &scope, const QString &path) {
            return service.diffLines(scope, path).toMap().value(QStringLiteral("lines")).toList();
        };
        const auto changeRow = [&service](const QString &path) { return rowWithPath(service.commitChanges(), path); };
        QVERIFY(!changeRow(QStringLiteral("tracked.txt")).contains(QStringLiteral("lines")));
        GIT_TRY_COMPARE(changeRow(QStringLiteral("untracked.txt")).value(QStringLiteral("additions")).toInt(), 1, 5000);
        GIT_TRY_COMPARE(changeRow(QStringLiteral("fresh/inner.txt")).value(QStringLiteral("additions")).toInt(), 2,
                        5000);
        GIT_TRY_COMPARE(service.diffAdditions(), 4, 5000);
        QCOMPARE(service.diffDeletions(), 1);

        QSignalSpy linesSpy(&service, &GitRepositoryService::diffLinesChanged);
        service.requestDiffLines(QStringLiteral("changes"),
                                 {QStringLiteral("tracked.txt"), QStringLiteral("untracked.txt")});
        GIT_TRY_COMPARE(bodyLines(QStringLiteral("changes"), QStringLiteral("tracked.txt")).size(), 2, 5000);
        GIT_TRY_COMPARE(bodyLines(QStringLiteral("changes"), QStringLiteral("untracked.txt")).size(), 1, 5000);
        QVERIFY(service.hasWorkingChange(QStringLiteral("tracked.txt")));
        QVERIFY(!service.hasWorkingChange(QStringLiteral("second.txt")));
        const QVariantMap trackedBody =
            service.diffLines(QStringLiteral("changes"), QStringLiteral("tracked.txt")).toMap();
        QCOMPARE(trackedBody.value(QStringLiteral("additions")).toInt(), 1);
        QCOMPARE(trackedBody.value(QStringLiteral("deletions")).toInt(), 1);
        QVERIFY(!trackedBody.value(QStringLiteral("digest")).toString().isEmpty());
        QCOMPARE(service.diffLines(QStringLiteral("changes"), QStringLiteral("tracked.txt"))
                     .toMap()
                     .value(QStringLiteral("digest"))
                     .toString(),
                 trackedBody.value(QStringLiteral("digest")).toString());
        QVERIFY(linesSpy.count() >= 1);
        QCOMPARE(linesSpy.constLast().at(0).toString(), QStringLiteral("changes"));

        const QString firstHash = service.history()->itemAt(0).value(QStringLiteral("hash")).toString();
        const QString rootHash = service.history()->itemAt(1).value(QStringLiteral("hash")).toString();
        QVERIFY(!firstHash.isEmpty());
        QVERIFY(!rootHash.isEmpty());
        QSignalSpy previewSpy(&service, &GitRepositoryService::commitPreviewReady);
        service.requestCommitPreview(firstHash);
        GIT_TRY_COMPARE(previewSpy.count(), 1, 5000);
        const QVariantMap preview = service.commitPreview(firstHash);
        QCOMPARE(preview.value(QStringLiteral("filesChanged")).toInt(), 1);
        QCOMPARE(preview.value(QStringLiteral("insertions")).toInt(), 1);

        service.selectHistoryCommit(firstHash);
        service.refresh();
        GIT_TRY_VERIFY(!service.commitViewLoading(), 5000);
        GIT_TRY_VERIFY(service.commitDiffFiles()->count() >= 1, 5000);
        QCOMPARE(service.commitDiffFiles()->itemAt(0).value(QStringLiteral("path")).toString(),
                 QStringLiteral("second.txt"));
        QCOMPARE(service.commitDiffFiles()->itemAt(0).value(QStringLiteral("additions")).toInt(), 1);
        service.requestDiffLines(QStringLiteral("commit"),
                                 {QStringLiteral("tracked.txt"), QStringLiteral("second.txt")});
        GIT_TRY_COMPARE(bodyLines(QStringLiteral("commit"), QStringLiteral("second.txt")).size(), 1, 5000);
        QVERIFY(service.diffLines(QStringLiteral("commit"), QStringLiteral("tracked.txt")).isNull());

        // Pinned commit diff survives switching selected commit and supports root commits.
        QSignalSpy pinnedSpy(&service, &GitRepositoryService::commitFileDiffChanged);
        service.requestCommitFileDiff(firstHash, QStringLiteral("second.txt"));
        GIT_TRY_VERIFY(!service.commitFileDiff(firstHash, QStringLiteral("second.txt")).isNull(), 5000);
        QCOMPARE(service.commitFileDiff(firstHash, QStringLiteral("second.txt"))
                     .toMap()
                     .value(QStringLiteral("lines"))
                     .toList()
                     .size(),
                 1);

        service.selectHistoryCommit(rootHash);
        QVERIFY(service.diffLines(QStringLiteral("commit"), QStringLiteral("second.txt")).isNull());
        GIT_TRY_VERIFY(!service.commitViewLoading(), 5000);
        GIT_TRY_COMPARE(service.commitDiffFiles()->count(), 1, 5000);
        QCOMPARE(service.commitDiffFiles()->itemAt(0).value(QStringLiteral("path")).toString(),
                 QStringLiteral("tracked.txt"));
        QCOMPARE(service.commitDiffFiles()->itemAt(0).value(QStringLiteral("additions")).toInt(), 1);
        QCOMPARE(service.commitFileDiff(firstHash, QStringLiteral("second.txt"))
                     .toMap()
                     .value(QStringLiteral("lines"))
                     .toList()
                     .size(),
                 1);
        service.requestCommitFileDiff(rootHash, QStringLiteral("tracked.txt"));
        GIT_TRY_VERIFY(!service.commitFileDiff(rootHash, QStringLiteral("tracked.txt")).isNull(), 5000);
        const QVariantMap rootDiff = service.commitFileDiff(rootHash, QStringLiteral("tracked.txt")).toMap();
        QCOMPARE(rootDiff.value(QStringLiteral("lines")).toList().size(), 1);
        QCOMPARE(rootDiff.value(QStringLiteral("additions")).toInt(), 1);
        QVERIFY(!rootDiff.value(QStringLiteral("digest")).toString().isEmpty());
        QVERIFY(pinnedSpy.count() >= 1);

        const int extraLines = 15;
        QByteArray largeUntracked;
        largeUntracked.reserve((kGitDiffMaxLines + extraLines) * 8);
        for (int i = 0; i < kGitDiffMaxLines + extraLines; ++i) largeUntracked += (i % 2 == 0) ? "line\r\n" : "line\n";
        QVERIFY(writeFile(QDir(repository).filePath(QStringLiteral("large-untracked.txt")), largeUntracked));
        service.refresh();
        GIT_TRY_VERIFY(service.hasWorkingChange(QStringLiteral("large-untracked.txt")), 5000);
        service.requestDiffLines(QStringLiteral("changes"), {QStringLiteral("large-untracked.txt")});
        GIT_TRY_VERIFY(!service.diffLines(QStringLiteral("changes"), QStringLiteral("large-untracked.txt")).isNull(),
                       5000);
        const QVariantMap largeBody =
            service.diffLines(QStringLiteral("changes"), QStringLiteral("large-untracked.txt")).toMap();
        QCOMPARE(largeBody.value(QStringLiteral("lines")).toList().size(), kGitDiffMaxLines);
        QCOMPARE(largeBody.value(QStringLiteral("additions")).toInt(), kGitDiffMaxLines + extraLines);
        QCOMPARE(largeBody.value(QStringLiteral("totalLines")).toInt(), kGitDiffMaxLines + extraLines);
        QVERIFY(largeBody.value(QStringLiteral("truncated")).toBool());
        QVERIFY(!largeBody.value(QStringLiteral("digest")).toString().isEmpty());

        QVERIFY(run(repository, {QStringLiteral("checkout"), QStringLiteral("--detach")}).succeeded());
        service.refresh();
        GIT_TRY_COMPARE(service.currentBranch(), QStringLiteral("(detached)"), 5000);
        GIT_TRY_VERIFY(!service.historyViewLoading(), 5000);
        QVERIFY(service.errorMessage().isEmpty());
    }

    QVERIFY(run(repository,
                {QStringLiteral("worktree"), QStringLiteral("add"), QStringLiteral("-b"), QStringLiteral("linked"),
                 worktree, QStringLiteral("main")})
                .succeeded());
    QVERIFY(QFileInfo(QDir(worktree).filePath(QStringLiteral(".git"))).isFile());
    QVERIFY(writeFile(QDir(worktree).filePath(QStringLiteral("tracked.txt")), "linked change\n"));

    GitRepositoryService linkedService;
    linkedService.setProjectPath(worktree);
    GIT_TRY_VERIFY(linkedService.available(), 5000);
    GIT_TRY_VERIFY(!linkedService.busy(), 5000);
    QCOMPARE(QDir::cleanPath(linkedService.repositoryRoot()), QDir::cleanPath(worktree));
    QCOMPARE(linkedService.currentBranch(), QStringLiteral("linked"));
    GIT_TRY_VERIFY(linkedService.history()->count() >= 2, 5000);
    GIT_TRY_COMPARE(linkedService.statusMap().value(QStringLiteral("tracked.txt")).toString(),
                    QStringLiteral("modified"), 5000);
}

void GitSmokeTest::createsListsAndDeletesWorktree()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString repository = root.filePath(QStringLiteral("repository"));
    const QString worktree = root.filePath(QStringLiteral("worktrees/repository/feature-login"));
    QVERIFY(QDir().mkpath(repository));
    QVERIFY(initializeRepository(repository));
    QVERIFY(commitFile(repository, QStringLiteral("tracked.txt"), "first\n"));

    GitWorktreeCommands commands;
    QSignalSpy started(&commands, &GitWorktreeCommands::progressStarted);
    QSignalSpy finished(&commands, &GitWorktreeCommands::progressFinished);

    bool listed = false;
    QStringList branches;
    QString current;
    commands.listBranches(repository, [&](const QStringList &names, const QString &head) {
        listed = true;
        branches = names;
        current = head;
    });
    GIT_TRY_VERIFY(listed, 10000);
    QCOMPARE(branches, QStringList{QStringLiteral("main")});
    QCOMPARE(current, QStringLiteral("main"));

    QVERIFY(!commands.add(repository, QStringLiteral("bad name"), QStringLiteral("main"), worktree, {}));
    QVERIFY(!commands.add(repository, QStringLiteral("feature/login"), QStringLiteral("main"),
                          QStringLiteral("relative/path"), {}));
    QCOMPARE(started.count(), 0);

    Outcome added;
    QVERIFY(commands.add(repository, QStringLiteral("feature/login"), QStringLiteral("main"), worktree,
                         [&](bool ok, const QString &error) { added = {true, ok, error}; }));
    QVERIFY(commands.busy());
    QVERIFY(!commands.remove(repository, worktree, false, {}));
    GIT_TRY_VERIFY(added.done, 20000);
    QVERIFY2(added.ok, qPrintable(added.error));
    QVERIFY(!commands.busy());
    QCOMPARE(started.count(), 1);
    QCOMPARE(finished.count(), 1);
    QCOMPARE(finished.first().at(0).value<span::core::OperationOutcome>(), span::core::OperationOutcome::Succeeded);

    QVERIFY(span::git::isWorktreeRoot(worktree));
    QVERIFY(span::git::isWorktreeRoot(repository));
    QCOMPARE(canonical(span::git::mainWorktreeOf(worktree)), canonical(repository));
    QVERIFY(span::git::mainWorktreeOf(repository).isEmpty());
    const QList<span::git::LinkedWorktree> linked = span::git::linkedWorktreesOf(repository);
    QCOMPARE(linked.size(), 1);
    QCOMPARE(canonical(linked.first().path), canonical(worktree));
    QCOMPARE(linked.first().branch, QStringLiteral("feature/login"));
    QCOMPARE(span::git::headLabelOf(repository), QStringLiteral("main"));
    QCOMPARE(span::git::headLabelOf(worktree), QStringLiteral("feature/login"));
    const QString commit =
        QString::fromUtf8(run(repository, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}).stdoutBytes).trimmed();
    QVERIFY(run(worktree, {QStringLiteral("checkout"), QStringLiteral("--detach")}).succeeded());
    QCOMPARE(span::git::headLabelOf(worktree), commit.left(7));

    QVERIFY(writeFile(QDir(worktree).filePath(QStringLiteral("scratch.txt")), "draft\n"));
    Outcome refused;
    QVERIFY(commands.remove(repository, worktree, false,
                            [&](bool ok, const QString &error) { refused = {true, ok, error}; }));
    GIT_TRY_VERIFY(refused.done, 20000);
    QVERIFY(!refused.ok);
    QVERIFY(!refused.error.isEmpty());
    QVERIFY(QFileInfo::exists(worktree));
    QCOMPARE(finished.last().at(0).value<span::core::OperationOutcome>(), span::core::OperationOutcome::Failed);

    Outcome forced;
    QVERIFY(commands.remove(repository, worktree, true,
                            [&](bool ok, const QString &error) { forced = {true, ok, error}; }));
    GIT_TRY_VERIFY(forced.done, 20000);
    QVERIFY2(forced.ok, qPrintable(forced.error));
    QVERIFY(!QFileInfo::exists(worktree));
    QVERIFY(span::git::linkedWorktreesOf(repository).isEmpty());
    QVERIFY(run(repository,
                {QStringLiteral("rev-parse"), QStringLiteral("--verify"), QStringLiteral("refs/heads/feature/login")})
                .succeeded());
}

QTEST_GUILESS_MAIN(GitSmokeTest)

#include "git_smoke_test.moc"
