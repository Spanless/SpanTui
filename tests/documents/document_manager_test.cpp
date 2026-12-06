#include "core/workspace_database_migration.h"
#include "documents/document_manager.h"
#include "documents/editor_controller.h"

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
    void boundEditorTracksDirtyUndoCleanAndSavesWithoutPerKeystrokeSerialization();
    void handlesAsyncSaveUndoCoalescingReloadRaceAndCursorSync();
    void queuedPendingSaveFlushesOnDestruction();
    void saveRejectedWhileLargeFileInitialLoadPending();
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
    QSignalSpy savedSpy(&manager, &DocumentManager::saveFinished);
    QVERIFY(manager.saveActiveDocument());
    QTRY_COMPARE_WITH_TIMEOUT(savedSpy.count(), 1, 5000);
    QCOMPARE(savedSpy.at(0).at(1).toBool(), true);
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

    QSignalSpy savedSpy(&manager, &DocumentManager::saveFinished);
    manager.setDocumentText(0, QStringLiteral("package main\n// v1\n"), 19);
    QVERIFY(manager.saveDocument(0));
    manager.setDocumentText(0, QStringLiteral("package main\n// v1x\n"), 20);
    QTRY_COMPARE_WITH_TIMEOUT(savedSpy.count(), 1, 5000);
    QCOMPARE(savedSpy.at(0).at(1).toBool(), true);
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

    QSignalSpy reloadedSpy(&manager, &DocumentManager::reloadFinished);
    QVERIFY(manager.reloadFromDisk(0));
    QTRY_COMPARE_WITH_TIMEOUT(reloadedSpy.count(), 1, 5000);
    QCOMPARE(reloadedSpy.at(0).at(1).toBool(), true);
    QVERIFY(!manager.activeConflict());
    QVERIFY(!manager.activeModified());
    QCOMPARE(manager.activeText(), QStringLiteral("disk-v2\n"));
    QVERIFY(manager.activeContentRevision() > revisionBefore);
}

void DocumentManagerTest::boundEditorTracksDirtyUndoCleanAndSavesWithoutPerKeystrokeSerialization()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString firstPath = dir.filePath(QStringLiteral("first.md"));
    const QString secondPath = dir.filePath(QStringLiteral("second.txt"));
    writeBytes(firstPath, "# title\n");
    writeBytes(secondPath, "other\n");

    DocumentManager manager;
    QVERIFY(manager.initialize(migratedDatabase(dir.filePath(QStringLiteral("state.db")))));
    QVERIFY(manager.openFile(firstPath));
    QVERIFY(manager.openFile(secondPath));
    manager.activate(0);

    EditorController controller;
    manager.bindEditor(0, &controller);
    QVERIFY(!manager.activeModified());

    QSignalSpy activeTextSpy(&manager, &DocumentManager::activeTextChanged);
    controller.setCursorOffset(controller.totalLength(), false);
    QVERIFY(controller.insertText(QStringLiteral("body"), false));
    QCOMPARE(activeTextSpy.count(), 0);
    QVERIFY(manager.activeModified());
    QCOMPARE(manager.activeText(), QStringLiteral("# title\nbody"));

    QVERIFY(controller.undo());
    QVERIFY(!manager.activeModified());

    QVERIFY(controller.insertText(QStringLiteral("saved"), false));
    QVERIFY(manager.activeModified());
    QSignalSpy savedSpy(&manager, &DocumentManager::saveFinished);
    QVERIFY(manager.saveActiveDocument());
    QTRY_COMPARE_WITH_TIMEOUT(savedSpy.count(), 1, 5000);
    QCOMPARE(savedSpy.at(0).at(1).toBool(), true);
    QVERIFY(!manager.activeModified());

    {
        QFile savedFile(firstPath);
        QVERIFY(savedFile.open(QIODevice::ReadOnly));
        QCOMPARE(savedFile.readAll(), QByteArray("# title\nsaved"));
    }

    QVERIFY(controller.insertText(QStringLiteral("!"), false));
    QVERIFY(manager.activeModified());
    manager.activate(1);
    manager.bindEditor(1, &controller);
    QCOMPARE(controller.text(), QStringLiteral("other\n"));
    manager.activate(0);
    manager.bindEditor(0, &controller);
    QCOMPARE(controller.text(), QStringLiteral("# title\nsaved!"));
    QVERIFY(manager.activeModified());

    // Reload from disk syncs the bound editor immediately.
    writeExternalChange(firstPath, QByteArray("reloaded\n"));
    QSignalSpy reloadedSpy(&manager, &DocumentManager::reloadFinished);
    QVERIFY(manager.reloadFromDisk(0));
    QTRY_COMPARE_WITH_TIMEOUT(reloadedSpy.count(), 1, 5000);
    QCOMPARE(reloadedSpy.at(0).at(1).toBool(), true);
    QCOMPARE(controller.text(), QStringLiteral("reloaded\n"));
    QVERIFY(!manager.activeModified());

    // Clean external change also syncs the bound editor immediately.
    writeExternalChange(firstPath, QByteArray("external-v2\n"));
    manager.refreshPath(firstPath);
    QCOMPARE(controller.text(), QStringLiteral("external-v2\n"));
    QVERIFY(!manager.activeModified());

    // Unbind -> setDocumentText -> rebind loads updated text (same contentRevision).
    manager.unbindEditor(&controller);
    manager.setDocumentText(0, QStringLiteral("programmatic\n"), 4);
    manager.bindEditor(0, &controller);
    QCOMPARE(controller.text(), QStringLiteral("programmatic\n"));
    QVERIFY(manager.activeModified());

    // Unbound save followed by mid-flight bind + edit keeps modified=true.
    manager.unbindEditor(&controller);
    QSignalSpy midSaveSpy(&manager, &DocumentManager::saveFinished);
    QVERIFY(manager.saveDocument(0));
    manager.bindEditor(0, &controller);
    controller.setCursorOffset(controller.totalLength(), false);
    QVERIFY(controller.insertText(QStringLiteral("more"), false));
    QTRY_COMPARE_WITH_TIMEOUT(midSaveSpy.count(), 1, 5000);
    QCOMPARE(midSaveSpy.at(0).at(1).toBool(), true);
    QVERIFY(manager.activeModified());
    QCOMPARE(manager.activeText(), QStringLiteral("programmatic\nmore"));

    // Closing an earlier tab shifts index (1 -> 0); rebind preserves selection and undo-to-clean.
    manager.activate(1);
    manager.bindEditor(1, &controller);
    controller.setCursorOffset(controller.totalLength(), false);
    QVERIFY(controller.insertText(QStringLiteral("x"), false));
    controller.setSelection(0, 5);
    QVERIFY(manager.activeModified());
    QVERIFY(manager.closeDocument(0));
    QCOMPARE(manager.activeIndex(), 0);
    manager.bindEditor(0, &controller);
    QCOMPARE(controller.selectedText(), QStringLiteral("other"));
    QVERIFY(controller.undo());
    QVERIFY(!manager.activeModified());
}

void DocumentManagerTest::handlesAsyncSaveUndoCoalescingReloadRaceAndCursorSync()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("race.txt"));
    writeBytes(path, "hello");

    DocumentManager manager;
    QVERIFY(manager.initialize(migratedDatabase(dir.filePath(QStringLiteral("state.db")))));
    QVERIFY(manager.openFile(path));

    EditorController controller;
    manager.bindEditor(0, &controller);

    // Unchanged setDocumentText with explicit cursorPosition syncs bound editor cursor.
    manager.setDocumentText(0, QStringLiteral("hello"), 3);
    QCOMPARE(controller.cursorOffset(), 3);

    // Typing after saveDocument() must not coalesce across the saved state checkpoint.
    controller.setCursorOffset(controller.totalLength(), false);
    QVERIFY(controller.insertText(QStringLiteral("A"), true));
    QSignalSpy saveSpy(&manager, &DocumentManager::saveFinished);
    QVERIFY(manager.saveDocument(0));
    QVERIFY(controller.insertText(QStringLiteral("B"), true));
    QTRY_COMPARE_WITH_TIMEOUT(saveSpy.count(), 1, 5000);
    QVERIFY(manager.activeModified());
    QVERIFY(controller.undo());
    QCOMPARE(controller.text(), QStringLiteral("helloA"));
    QVERIFY(!manager.activeModified());

    // Calling reloadFromDisk() while saveDocument() is in flight defers cleanly without locking saveInFlight.
    QVERIFY(controller.insertText(QStringLiteral("!"), false));
    QSignalSpy reloadSpy(&manager, &DocumentManager::reloadFinished);
    QVERIFY(manager.saveDocument(0));
    QVERIFY(manager.reloadFromDisk(0));
    QTRY_COMPARE_WITH_TIMEOUT(reloadSpy.count(), 1, 5000);
    QCOMPARE(reloadSpy.at(0).at(1).toBool(), true);
    QVERIFY(!manager.activeModified());

    // Follow-up save succeeds (saveInFlight was not leaked).
    QVERIFY(controller.insertText(QStringLiteral("?"), false));
    const int savesBefore = saveSpy.count();
    QVERIFY(manager.saveDocument(0));
    QTRY_COMPARE_WITH_TIMEOUT(saveSpy.count(), savesBefore + 1, 5000);
    QCOMPARE(saveSpy.last().at(1).toBool(), true);
    QVERIFY(!manager.activeModified());
}

void DocumentManagerTest::queuedPendingSaveFlushesOnDestruction()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString directPath = dir.filePath(QStringLiteral("direct.txt"));
    const QString boundPath = dir.filePath(QStringLiteral("bound.txt"));
    const QString dbPath = migratedDatabase(dir.filePath(QStringLiteral("state.db")));
    writeBytes(directPath, "v0\n");
    writeBytes(boundPath, "base\n");

    EditorController controller;
    {
        DocumentManager manager;
        QVERIFY(manager.initialize(dbPath));
        QVERIFY(manager.openFile(directPath));
        QVERIFY(manager.openFile(boundPath));

        manager.setDocumentText(0, QStringLiteral("v1\n"), 3);
        QVERIFY(manager.saveDocument(0));
        manager.setDocumentText(0, QStringLiteral("v2-final\n"), 9);
        QVERIFY(manager.saveDocument(0));

        manager.bindEditor(1, &controller);
        controller.setCursorOffset(controller.totalLength(), false);
        QVERIFY(controller.insertText(QStringLiteral("A"), false));
        QVERIFY(manager.saveDocument(1));
        QVERIFY(controller.insertText(QStringLiteral("B"), false));
        QVERIFY(manager.saveDocument(1));
    }

    {
        QFile file(directPath);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("v2-final\n"));
    }
    {
        QFile file(boundPath);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("base\nAB"));
    }
}

void DocumentManagerTest::saveRejectedWhileLargeFileInitialLoadPending()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const qsizetype largeSize = 1024 * 1024 + 64;
    const QByteArray payload(largeSize, 'z');
    const QString largePath = dir.filePath(QStringLiteral("large_guard.txt"));
    const QString dbPath = migratedDatabase(dir.filePath(QStringLiteral("state.db")));
    writeBytes(largePath, payload);

    {
        DocumentManager manager;
        QVERIFY(manager.initialize(dbPath));
        QVERIFY(manager.openFile(largePath));
        QVERIFY(manager.loading());
        QVERIFY(!manager.saveDocument(0));
        QVERIFY(!manager.saveActiveDocument());

        QTRY_VERIFY_WITH_TIMEOUT(!manager.loading(), 5000);
        QCOMPARE(manager.activeText().size(), largeSize);
        manager.flush();
    }
    {
        QFile file(largePath);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), payload);
    }

    DocumentManager restored;
    QVERIFY(restored.initialize(dbPath));
    QVERIFY(restored.loading());
    QVERIFY(!restored.saveDocument(0));
    QTRY_VERIFY_WITH_TIMEOUT(!restored.loading(), 5000);
    QCOMPARE(restored.activeText().size(), largeSize);
    {
        QFile file(largePath);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), payload);
    }

    QSignalSpy savedSpy(&restored, &DocumentManager::saveFinished);
    restored.setDocumentText(0, QStringLiteral("edited\n"), 7);
    QVERIFY(restored.saveDocument(0));
    QTRY_COMPARE_WITH_TIMEOUT(savedSpy.count(), 1, 5000);
    QCOMPARE(savedSpy.at(0).at(1).toBool(), true);
    {
        QFile file(largePath);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("edited\n"));
    }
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
