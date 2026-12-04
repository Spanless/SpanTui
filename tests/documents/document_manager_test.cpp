#include "core/workspace_database_migration.h"
#include "documents/document_manager.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

namespace {

QString migratedDatabase(const QString &path)
{
    const QString connection = QStringLiteral("document_manager_test_migration");
    {
        QSqlDatabase database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        database.setDatabaseName(path);
        QString error;
        if (!database.open() || !span::core::migrateWorkspaceDatabase(database, &error)) {
            qFatal("Cannot migrate test database %s: %s", qPrintable(path), qPrintable(error));
        }
    }
    QSqlDatabase::removeDatabase(connection);
    return path;
}

void writeBytes(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(file.write(bytes), bytes.size());
}

void writeExternalChange(const QString &path, const QByteArray &bytes)
{
    const QDateTime opened = QFileInfo(path).lastModified();
    writeBytes(path, bytes);
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadWrite));
    QVERIFY(file.setFileTime(opened.addSecs(1), QFileDevice::FileModificationTime));
}

} // namespace

class DocumentManagerTest final : public QObject {
    Q_OBJECT

private slots:
    void opensOnceAndRestoresTabsFromDisk();
    void isolatesTabsByProjectAndEditorTile();
    void migratesRenamedAndDeletedPaths();
    void rejectsBinaryAndOversizedFiles();
    void largeOpenAnnouncesActiveDocumentWhenTextArrives();
    void savesAtomicallyPreservingBomAndLineEndings();
    void selfSaveThenImmediateEditDoesNotTriggerConflict();
    void externalChangeWhileDirtyTriggersConflictWithKeepAndReload();
    void opensDeduplicatesAndIsolatesDiffTabsFromPersistence();
};

void DocumentManagerTest::opensOnceAndRestoresTabsFromDisk()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString filePath = dir.filePath(QStringLiteral("notes.md"));
    const QString dbPath = dir.filePath(QStringLiteral("state.db"));
    writeBytes(filePath, "# disk\n");
    {
        DocumentManager manager;
        QVERIFY(manager.initialize(migratedDatabase(dbPath)));
        QVERIFY(manager.openFile(filePath));
        QVERIFY(manager.openFile(filePath));
        QCOMPARE(manager.rowCount(), 1);
        manager.setDocumentCursor(manager.activeIndex(), 7);
        QVERIFY(manager.activeMarkdown());
        manager.flush();
    }
    {
        DocumentManager restored;
        QVERIFY(restored.initialize(migratedDatabase(dbPath)));
        QCOMPARE(restored.rowCount(), 1);
        QCOMPARE(restored.activeText(), QStringLiteral("# disk\n"));
        QVERIFY(restored.activeMarkdown());
        QCOMPARE(restored.cursorAt(restored.activeIndex()), 7);
    }
    QVERIFY(QFile::remove(filePath));
    {
        DocumentManager restored;
        QVERIFY(restored.initialize(migratedDatabase(dbPath)));
        QCOMPARE(restored.rowCount(), 1);
        QVERIFY(restored.activeMissing());
        QVERIFY(restored.activeText().isEmpty());
    }
}

void DocumentManagerTest::isolatesTabsByProjectAndEditorTile()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString filePath = dir.filePath(QStringLiteral("shared.txt"));
    const QString dbPath = dir.filePath(QStringLiteral("state.db"));
    writeBytes(filePath, "disk");
    {
        DocumentManager first;
        first.setOwnerScope(dir.path(), QStringLiteral("editor-a"));
        QVERIFY(first.initialize(migratedDatabase(dbPath)));
        QVERIFY(first.openFile(filePath));
        first.setDocumentCursor(first.activeIndex(), 1);
        first.flush();

        DocumentManager second;
        second.setOwnerScope(dir.path(), QStringLiteral("editor-b"));
        QVERIFY(second.initialize(migratedDatabase(dbPath)));
        QVERIFY(second.openFile(filePath));
        second.setDocumentCursor(second.activeIndex(), 2);
        second.flush();
    }
    {
        DocumentManager first;
        first.setOwnerScope(dir.path(), QStringLiteral("editor-a"));
        QVERIFY(first.initialize(migratedDatabase(dbPath)));
        QCOMPARE(first.rowCount(), 1);
        QCOMPARE(first.activeText(), QStringLiteral("disk"));
        QCOMPARE(first.cursorAt(first.activeIndex()), 1);

        DocumentManager second;
        second.setOwnerScope(dir.path(), QStringLiteral("editor-b"));
        QVERIFY(second.initialize(migratedDatabase(dbPath)));
        QCOMPARE(second.rowCount(), 1);
        QCOMPARE(second.activeText(), QStringLiteral("disk"));
        QCOMPARE(second.cursorAt(second.activeIndex()), 2);
    }
}

void DocumentManagerTest::migratesRenamedAndDeletedPaths()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString folder = dir.filePath(QStringLiteral("old"));
    const QString renamedFolder = dir.filePath(QStringLiteral("new"));
    QVERIFY(QDir().mkpath(folder));
    const QString original = QDir(folder).filePath(QStringLiteral("nested.txt"));
    const QString renamed = QDir(renamedFolder).filePath(QStringLiteral("nested.txt"));
    writeBytes(original, "body");
    DocumentManager manager;
    QVERIFY(manager.initialize(migratedDatabase(dir.filePath(QStringLiteral("state.db")))));
    QVERIFY(manager.openFile(original));
    QVERIFY(QDir().rename(folder, renamedFolder));
    manager.updatePath(folder, renamedFolder);
    QCOMPARE(manager.pathAt(manager.activeIndex()), QFileInfo(renamed).canonicalFilePath());
    QVERIFY(QFile::remove(renamed));
    manager.markPathDeleted(renamed);
    QVERIFY(manager.activeMissing());
    QCOMPARE(manager.activeText(), QStringLiteral("body"));
    writeBytes(renamed, "body");
    manager.refreshPath(renamed);
    QVERIFY(!manager.activeMissing());
}

void DocumentManagerTest::rejectsBinaryAndOversizedFiles()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString binary = dir.filePath(QStringLiteral("binary.bin"));
    writeBytes(binary, QByteArray("a\0b", 3));
    const QString large = dir.filePath(QStringLiteral("large.txt"));
    {
        QFile file(large);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QVERIFY(file.resize(8 * 1024 * 1024 + 1));
    }
    DocumentManager manager;
    QVERIFY(manager.initialize(migratedDatabase(dir.filePath(QStringLiteral("state.db")))));
    QSignalSpy errors(&manager, &DocumentManager::errorOccurred);
    QVERIFY(!manager.openFile(binary));
    QVERIFY(manager.openFile(large));
    QTRY_COMPARE_WITH_TIMEOUT(errors.size(), 2, 5000);
    QCOMPARE(manager.rowCount(), 0);
}

void DocumentManagerTest::largeOpenAnnouncesActiveDocumentWhenTextArrives()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    DocumentManager manager;
    QVERIFY(manager.initialize(migratedDatabase(dir.filePath(QStringLiteral("docs.db")))));

    const qsizetype largeSize = 1024 * 1024 + 8;
    const QString largePath = dir.filePath(QStringLiteral("large.txt"));
    writeBytes(largePath, QByteArray(largeSize, 'a'));
    QVERIFY(manager.openFile(largePath));
    QVERIFY(manager.loading());

    qsizetype announcedSize = -1;
    connect(&manager, &DocumentManager::activeDocumentChanged, &manager,
            [&] { announcedSize = manager.activeText().size(); });
    QTRY_VERIFY_WITH_TIMEOUT(!manager.loading(), 5000);
    QCOMPARE(announcedSize, largeSize);
}

void DocumentManagerTest::savesAtomicallyPreservingBomAndLineEndings()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("crlf_bom.txt"));
    writeBytes(path, QByteArray("\xEF\xBB\xBF") + QByteArray("alpha\r\nbeta\r\n"));

    DocumentManager manager;
    QVERIFY(manager.initialize(migratedDatabase(dir.filePath(QStringLiteral("state.db")))));
    QVERIFY(manager.openFile(path));
    QCOMPARE(manager.activeEncoding(), QStringLiteral("UTF-8 BOM"));
    QCOMPARE(manager.activeLineEnding(), QStringLiteral("CRLF"));
    QVERIFY(!manager.activeModified());

    manager.setDocumentText(0, QStringLiteral("alpha\nbeta\ngamma\n"), 17);
    QVERIFY(manager.activeModified());
    manager.setDocumentText(0, QStringLiteral("alpha\nbeta\n"), 5);
    QVERIFY(!manager.activeModified());

    manager.setDocumentText(0, QStringLiteral("alpha\nBETA\n"), 10);
    QVERIFY(manager.activeModified());
    QVERIFY(manager.saveActiveDocument());
    QVERIFY(!manager.activeModified());
    QVERIFY(!manager.activeConflict());

    QFile saved(path);
    QVERIFY(saved.open(QIODevice::ReadOnly));
    QCOMPARE(saved.readAll(), QByteArray("\xEF\xBB\xBF") + QByteArray("alpha\r\nBETA\r\n"));
}

void DocumentManagerTest::selfSaveThenImmediateEditDoesNotTriggerConflict()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("rapid.go"));
    writeBytes(path, QByteArray("package main\n"));

    DocumentManager manager;
    QVERIFY(manager.initialize(migratedDatabase(dir.filePath(QStringLiteral("state.db")))));
    QVERIFY(manager.openFile(path));

    manager.setDocumentText(0, QStringLiteral("package main\n// v1\n"), 19);
    QVERIFY(manager.saveDocument(0));
    manager.setDocumentText(0, QStringLiteral("package main\n// v1x\n"), 20);
    QTest::qWait(150);

    QVERIFY(manager.activeModified());
    QVERIFY(!manager.activeConflict());
    QCOMPARE(manager.activeText(), QStringLiteral("package main\n// v1x\n"));
}

void DocumentManagerTest::externalChangeWhileDirtyTriggersConflictWithKeepAndReload()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("conflict.go"));
    writeBytes(path, QByteArray("v0\n"));

    DocumentManager manager;
    QVERIFY(manager.initialize(migratedDatabase(dir.filePath(QStringLiteral("state.db")))));
    QVERIFY(manager.openFile(path));

    manager.setDocumentText(0, QStringLiteral("local-edit\n"), 10);
    QVERIFY(manager.activeModified());
    const int revisionBefore = manager.activeContentRevision();

    writeExternalChange(path, QByteArray("disk-v1\n"));
    manager.refreshPath(path);

    QVERIFY(manager.activeConflict());
    QCOMPARE(manager.data(manager.index(0), DocumentManager::ConflictRole).toBool(), true);
    QCOMPARE(manager.activeText(), QStringLiteral("local-edit\n"));
    QCOMPARE(manager.activeContentRevision(), revisionBefore);

    manager.keepLocalChanges(0);
    QVERIFY(!manager.activeConflict());
    QVERIFY(manager.activeModified());
    QCOMPARE(manager.activeText(), QStringLiteral("local-edit\n"));

    writeExternalChange(path, QByteArray("disk-v2\n"));
    manager.refreshPath(path);
    QVERIFY(manager.activeConflict());

    QVERIFY(manager.reloadFromDisk(0));
    QVERIFY(!manager.activeConflict());
    QVERIFY(!manager.activeModified());
    QCOMPARE(manager.activeText(), QStringLiteral("disk-v2\n"));
    QVERIFY(manager.activeContentRevision() > revisionBefore);
}

void DocumentManagerTest::opensDeduplicatesAndIsolatesDiffTabsFromPersistence()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString filePath = dir.filePath(QStringLiteral("notes.txt"));
    const QString dbPath = dir.filePath(QStringLiteral("state.db"));
    writeBytes(filePath, "hello\n");

    {
        DocumentManager manager;
        QVERIFY(manager.initialize(migratedDatabase(dbPath)));
        QVERIFY(manager.openFile(filePath));
        QCOMPARE(manager.rowCount(), 1);
        QVERIFY(!manager.activeIsDiff());

        QVERIFY(manager.openDiff(QStringLiteral("changes"), {}, QStringLiteral("notes.txt"), {},
                                 QStringLiteral("modified")));
        QCOMPARE(manager.rowCount(), 2);
        QCOMPARE(manager.activeIndex(), 1);
        QVERIFY(manager.activeIsDiff());
        QCOMPARE(manager.activeDiffScope(), QStringLiteral("changes"));
        QVERIFY(manager.activeDiffCommit().isEmpty());
        QCOMPARE(manager.activeDiffFilePath(), QStringLiteral("notes.txt"));
        QCOMPARE(manager.activeDiffStatus(), QStringLiteral("modified"));
        QCOMPARE(manager.activeRelativePath(), QStringLiteral("notes.txt"));
        QVERIFY(!manager.activeMarkdown());

        // Deduplicates working-tree diff and keeps commit diffs distinct.
        QVERIFY(manager.openDiff(QStringLiteral("changes"), {}, QStringLiteral("notes.txt")));
        QCOMPARE(manager.rowCount(), 2);

        const QString commitA = QStringLiteral("0123456789abcdef0123456789abcdef01234567");
        const QString commitB = QStringLiteral("fedcba9876543210fedcba9876543210fedcba98");
        QVERIFY(manager.openDiff(QStringLiteral("commit"), commitA, QStringLiteral("notes.txt"),
                                 QStringLiteral("old.txt"), QStringLiteral("renamed")));
        QCOMPARE(manager.rowCount(), 3);
        QCOMPARE(manager.activeIndex(), 2);
        QCOMPARE(manager.activeDiffScope(), QStringLiteral("commit"));
        QCOMPARE(manager.activeDiffCommit(), commitA);
        QCOMPARE(manager.activeDiffOldPath(), QStringLiteral("old.txt"));
        QCOMPARE(manager.activeDiffStatus(), QStringLiteral("renamed"));

        QVERIFY(manager.openDiff(QStringLiteral("commit"), commitA, QStringLiteral("notes.txt")));
        QCOMPARE(manager.rowCount(), 3);
        QVERIFY(manager.openDiff(QStringLiteral("commit"), commitB, QStringLiteral("notes.txt")));
        QCOMPARE(manager.rowCount(), 4);

        // Read-only guards and invalid diff target rejection.
        QVERIFY(!manager.saveDocument(1));
        QVERIFY(!manager.reloadFromDisk(1));
        manager.setDocumentText(1, QStringLiteral("mutated\n"), 2);
        QVERIFY(!manager.modifiedAt(1));
        QVERIFY(manager.textAt(1).isEmpty());
        QVERIFY(!manager.openDiff(QStringLiteral("commit"), {}, QStringLiteral("notes.txt")));
        QVERIFY(!manager.openDiff(QStringLiteral("commit"), QStringLiteral("--exec"), QStringLiteral("notes.txt")));
        QVERIFY(!manager.openDiff(QStringLiteral("commit"), QStringLiteral("abc"), QStringLiteral("notes.txt")));
        QVERIFY(!manager.openDiff(QStringLiteral("changes"), {}, QStringLiteral("../outside.txt")));
        QVERIFY(!manager.openDiff(QStringLiteral("changes"), {}, filePath));
        QVERIFY(!manager.openDiff(QStringLiteral("changes"), {}, QStringLiteral("notes.txt"),
                                  QStringLiteral("../escape.txt")));
        QVERIFY(!manager.openDiff(QStringLiteral("changes"), {}, QStringLiteral("notes.txt"), filePath));

        // Live working-tree status resolver updates activeDiffStatus and clears stale deleted state.
        QVERIFY(manager.openDiff(QStringLiteral("changes"), {}, QStringLiteral("notes.txt"), {},
                                 QStringLiteral("deleted")));
        QCOMPARE(manager.activeIndex(), 1);
        QCOMPARE(manager.activeDiffStatus(), QStringLiteral("deleted"));
        std::optional<QString> liveStatus = std::nullopt;
        manager.setDiffGitStatusResolver([&liveStatus](const QString &) { return liveStatus; });
        QCOMPARE(manager.activeDiffStatus(), QStringLiteral("deleted"));
        QSignalSpy activeSpy(&manager, &DocumentManager::activeDocumentChanged);
        liveStatus = QString();
        manager.refreshGitStatuses();
        QVERIFY(activeSpy.count() >= 1);
        QCOMPARE(manager.activeDiffStatus(), QString());
        QCOMPARE(manager.data(manager.index(1), DocumentManager::DiffStatusRole).toString(), QString());

        // File tabs stay distinct from diff tabs with the same filename.
        QVERIFY(manager.openFile(filePath));
        QCOMPARE(manager.activeIndex(), 0);
        QVERIFY(!manager.activeIsDiff());
        manager.markPathDeleted(filePath);
        QVERIFY(manager.activeMissing());
        QCOMPARE(manager.data(manager.index(1), DocumentManager::MissingRole).toBool(), false);
        manager.flush();
    }

    {
        DocumentManager restored;
        QVERIFY(restored.initialize(migratedDatabase(dbPath)));
        QCOMPARE(restored.rowCount(), 1);
        QVERIFY(!restored.activeIsDiff());
        QCOMPARE(restored.activeName(), QStringLiteral("notes.txt"));
    }
}

namespace spantui::test {
std::unique_ptr<QObject> createDocumentManagerTest()
{
    return std::make_unique<DocumentManagerTest>();
}
} // namespace spantui::test

#include "document_manager_test.moc"
