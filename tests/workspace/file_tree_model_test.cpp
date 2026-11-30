#include "workspace/file_tree_model.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <windows.h>

#include <algorithm>
#include <memory>

namespace {

void waitForIdle(FileTreeModel &model)
{
    QVERIFY(QTest::qWaitFor([&model]() { return !model.busy(); }, 5000));
}

int rowNamed(const FileTreeModel &model, const QString &name)
{
    for (int row = 0; row < model.rowCount(); ++row) {
        if (model.data(model.index(row, 0), FileTreeModel::NameRole).toString() == name) return row;
    }
    return -1;
}

bool writeFile(const QString &path, const QByteArray &bytes = {})
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : "<unreadable " + path.toUtf8() + '>';
}

} // namespace

class FileTreeModelTest final : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void protectsRootFromRenameAndDelete();
    void pathsOutsideRootDoNotMutateDisk();
    void rejectsRenameEscapeAndCollision();
    void buildsSafeCommandsForWindowsScripts_data();
    void buildsSafeCommandsForWindowsScripts();
    void deletesToInternalTrashAndUndoes();
    void sameNamedDeletesUseUniqueTrashPaths();
    void renameKeepsDirectoryWhenItemInsideIsLocked();
    void copyMoveLeavesSourceWholeWhenItemInsideIsLocked();
    void renamesPathIncludingCaseChange();
    void discardsStaleRootLoad();
};

void FileTreeModelTest::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
}

void FileTreeModelTest::protectsRootFromRenameAndDelete()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rootPath = QFileInfo(dir.path()).canonicalFilePath();

    FileTreeModel model;
    model.setRootPath(rootPath);
    waitForIdle(model);
    model.renamePath(rootPath, QStringLiteral("renamed-root"));
    model.deletePath(rootPath);

    QVERIFY(QFileInfo(rootPath).isDir());
    QCOMPARE(model.rootPath(), rootPath);
}

void FileTreeModelTest::pathsOutsideRootDoNotMutateDisk()
{
    QTemporaryDir dir;
    QTemporaryDir outside;
    QVERIFY(dir.isValid());
    QVERIFY(outside.isValid());
    const QString foreign = outside.filePath(QStringLiteral("keep.txt"));
    QVERIFY(writeFile(foreign, "keep\n"));

    FileTreeModel model;
    model.setRootPath(dir.path());
    waitForIdle(model);
    model.renamePath(foreign, QStringLiteral("x.txt"));
    model.deletePath(foreign);
    model.createFile(outside.path(), QStringLiteral("ghost.txt"));
    model.createFolder(foreign, QStringLiteral("ghost-dir"));
    QVERIFY(QFileInfo::exists(foreign));
    QVERIFY(!QFileInfo::exists(outside.filePath(QStringLiteral("x.txt"))));
    QVERIFY(!QFileInfo::exists(outside.filePath(QStringLiteral("ghost.txt"))));
    QVERIFY(!QFileInfo::exists(outside.filePath(QStringLiteral("ghost-dir"))));
    QVERIFY(!model.errorMessage().isEmpty());
}

void FileTreeModelTest::rejectsRenameEscapeAndCollision()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString alpha = dir.filePath(QStringLiteral("alpha.txt"));
    QVERIFY(writeFile(alpha));
    QVERIFY(writeFile(dir.filePath(QStringLiteral("beta.txt"))));

    FileTreeModel model;
    model.setRootPath(dir.path());
    waitForIdle(model);
    model.renamePath(alpha, QStringLiteral(".."));
    QVERIFY(QFileInfo::exists(alpha));
    QVERIFY(!model.errorMessage().isEmpty());

    model.clearError();
    model.renamePath(alpha, QStringLiteral("beta.txt"));
    QVERIFY(QFileInfo::exists(alpha));
    QVERIFY(model.errorMessage().contains(QStringLiteral("already exists")));
}

void FileTreeModelTest::buildsSafeCommandsForWindowsScripts_data()
{
    QTest::addColumn<QString>("name");
    QTest::addColumn<QString>("quotedName");
    QTest::newRow("bat") << QStringLiteral("build.bat") << QStringLiteral("build.bat");
    QTest::newRow("upper-case cmd") << QStringLiteral("deploy.CMD") << QStringLiteral("deploy.CMD");
    QTest::newRow("ps1 with quote") << QStringLiteral("test's script.ps1") << QStringLiteral("test''s script.ps1");
}

void FileTreeModelTest::buildsSafeCommandsForWindowsScripts()
{
    QFETCH(QString, name);
    QFETCH(QString, quotedName);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(writeFile(dir.filePath(name), "rem test\n"));

    FileTreeModel model;
    model.setRootPath(dir.path());
    waitForIdle(model);
    const int row = rowNamed(model, name);

    QVERIFY(model.canRunInProjectTerminal(row));
    const QString command = model.projectTerminalCommand(row);
    QVERIFY(command.startsWith(QStringLiteral("powershell.exe ")));
    QVERIFY(command.contains(QStringLiteral("-ExecutionPolicy Bypass")));
    QVERIFY(command.contains(QStringLiteral("-NoExit -Command")));
    const QString quotedPath = QDir::toNativeSeparators(model.rootPath() + QLatin1Char('/') + quotedName);
    QVERIFY2(command.contains(QStringLiteral("& '%1'").arg(quotedPath)), qPrintable(command));
    QCOMPARE(model.independentTerminalArguments(row),
             (QStringList{QStringLiteral("--terminal"), QStringLiteral("--cwd"), model.rootPath(),
                          QStringLiteral("--command"), command}));
}

void FileTreeModelTest::deletesToInternalTrashAndUndoes()
{
    // Same-volume single-file trash + undo.
    {
        QTemporaryDir dir;
        QTemporaryDir trashDir;
        QVERIFY(dir.isValid());
        QVERIFY(trashDir.isValid());
        const QString path = dir.filePath(QStringLiteral("doomed.txt"));
        QVERIFY(writeFile(path, "recover me\n"));

        FileTreeModel model;
        model.setTrashRootForTesting(trashDir.path());
        model.setRootPath(dir.path());
        waitForIdle(model);
        QVERIFY(!model.canUndo());
        model.deletePath(path);
        waitForIdle(model);
        QVERIFY(!QFileInfo::exists(path));
        QVERIFY(model.canUndo());
        QVERIFY(!QDir(trashDir.path()).entryList(QDir::Files | QDir::NoDotAndDotDot).isEmpty());

        model.undoLastDelete();
        waitForIdle(model);
        QVERIFY(QFileInfo::exists(path));
        QVERIFY(!model.canUndo());
        QCOMPARE(readFile(path), QByteArray("recover me\n"));
    }

    // Cross-volume copy-move of a recursive directory tree with HIDDEN|SYSTEM files and undo.
    {
        QTemporaryDir dir;
        QTemporaryDir trashDir;
        QVERIFY(dir.isValid());
        QVERIFY(trashDir.isValid());
        const QString folder = dir.filePath(QStringLiteral("moved"));
        const QString hidden = QDir(folder).filePath(QStringLiteral("deep/desktop.ini"));
        const QString empty = QDir(folder).filePath(QStringLiteral("empty"));
        QVERIFY(QDir().mkpath(QFileInfo(hidden).absolutePath()));
        QVERIFY(QDir().mkpath(empty));
        QVERIFY(writeFile(hidden, "hidden-body\n"));
        QVERIFY(SetFileAttributesW(reinterpret_cast<const wchar_t *>(hidden.utf16()),
                                   FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM));

        FileTreeModel model;
        model.setTrashRootForTesting(trashDir.path());
        model.setCopyMovesForTesting(true);
        model.setRootPath(dir.path());
        waitForIdle(model);
        QSignalSpy progress(&model, &FileTreeModel::progressChanged);
        model.deletePath(folder);
        waitForIdle(model);
        QCOMPARE(model.errorMessage(), QString());
        QVERIFY(!QFileInfo::exists(folder));
        QVERIFY(model.canUndo());
        const auto finished = std::find_if(progress.cbegin(), progress.cend(), [](const QList<QVariant> &args) {
            return args.at(0).toReal() == 1.0 && args.at(1).toString().contains(QStringLiteral("100%"));
        });
        QVERIFY(finished != progress.cend());

        model.undoLastDelete();
        waitForIdle(model);
        QCOMPARE(model.errorMessage(), QString());
        QVERIFY(QFileInfo(empty).isDir());
        QCOMPARE(readFile(hidden), QByteArray("hidden-body\n"));
        QVERIFY(QDir(trashDir.path())
                    .entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot)
                    .isEmpty());
    }

    // Leftover trash entries are purged safely; empty paths are refused.
    {
        QTemporaryDir trashDir;
        QVERIFY(trashDir.isValid());
        const QString staleFile = QDir(trashDir.path()).filePath(QStringLiteral("20240101000000000_ab12_stale.txt"));
        QVERIFY(writeFile(staleFile, "leftover\n"));
        QVERIFY(QDir().mkpath(QDir(trashDir.path()).filePath(QStringLiteral("sub"))));

        QVERIFY(FileTreeModel::purgeTrash(trashDir.path()));
        QVERIFY(!QFileInfo::exists(staleFile));
        QVERIFY(QDir(trashDir.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty()
                || !QFileInfo::exists(trashDir.path()));
        QVERIFY(!FileTreeModel::purgeTrash(QString()));
    }
}

void FileTreeModelTest::sameNamedDeletesUseUniqueTrashPaths()
{
    QTemporaryDir dir;
    QTemporaryDir trashDir;
    QVERIFY(dir.isValid());
    QVERIFY(trashDir.isValid());
    const QString firstDir = dir.filePath(QStringLiteral("first"));
    const QString secondDir = dir.filePath(QStringLiteral("second"));
    QVERIFY(QDir().mkpath(firstDir));
    QVERIFY(QDir().mkpath(secondDir));
    const QString first = QDir(firstDir).filePath(QStringLiteral("same.txt"));
    const QString second = QDir(secondDir).filePath(QStringLiteral("same.txt"));
    QVERIFY(writeFile(first, QByteArrayLiteral("one")));
    QVERIFY(writeFile(second, QByteArrayLiteral("two")));

    FileTreeModel model;
    model.setTrashRootForTesting(trashDir.path());
    model.setRootPath(dir.path());
    waitForIdle(model);
    model.deletePath(first);
    waitForIdle(model);
    model.deletePath(second);
    waitForIdle(model);

    QVERIFY(!QFileInfo::exists(first));
    QVERIFY(!QFileInfo::exists(second));
    QCOMPARE(QDir(trashDir.path()).entryList(QDir::Files | QDir::NoDotAndDotDot).size(), 2);

    model.undoLastDelete();
    waitForIdle(model);
    model.undoLastDelete();
    waitForIdle(model);
    QCOMPARE(readFile(first), QByteArrayLiteral("one"));
    QCOMPARE(readFile(second), QByteArrayLiteral("two"));
}

void FileTreeModelTest::renameKeepsDirectoryWhenItemInsideIsLocked()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString folder = dir.filePath(QStringLiteral("busy"));
    QVERIFY(QDir().mkpath(folder));
    const QString lockedPath = QDir(folder).filePath(QStringLiteral("locked.txt"));
    const QString freePath = QDir(folder).filePath(QStringLiteral("free.txt"));
    QVERIFY(writeFile(lockedPath, "keep\n"));
    QVERIFY(writeFile(freePath, "keep\n"));
    const HANDLE lock = CreateFileW(reinterpret_cast<const wchar_t *>(lockedPath.utf16()), GENERIC_READ,
                                    FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    QVERIFY(lock != INVALID_HANDLE_VALUE);

    FileTreeModel model;
    model.setRootPath(dir.path());
    waitForIdle(model);
    model.renamePath(folder, QStringLiteral("renamed"));
    waitForIdle(model);
    CloseHandle(lock);

    QVERIFY(!model.errorMessage().isEmpty());
    QVERIFY(!QFileInfo::exists(dir.filePath(QStringLiteral("renamed"))));
    QCOMPARE(readFile(lockedPath), QByteArray("keep\n"));
    QCOMPARE(readFile(freePath), QByteArray("keep\n"));
}

void FileTreeModelTest::copyMoveLeavesSourceWholeWhenItemInsideIsLocked()
{
    QTemporaryDir dir;
    QTemporaryDir trashDir;
    QVERIFY(dir.isValid());
    QVERIFY(trashDir.isValid());
    const QString folder = dir.filePath(QStringLiteral("busy"));
    QVERIFY(QDir().mkpath(folder));
    const QString lockedPath = QDir(folder).filePath(QStringLiteral("locked.txt"));
    const QString freePath = QDir(folder).filePath(QStringLiteral("free.txt"));
    QVERIFY(writeFile(lockedPath, "keep\n"));
    QVERIFY(writeFile(freePath, "keep\n"));
    const HANDLE lock = CreateFileW(reinterpret_cast<const wchar_t *>(lockedPath.utf16()), GENERIC_READ,
                                    FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    QVERIFY(lock != INVALID_HANDLE_VALUE);

    FileTreeModel model;
    model.setTrashRootForTesting(trashDir.path());
    model.setCopyMovesForTesting(true);
    model.setRootPath(dir.path());
    waitForIdle(model);
    model.deletePath(folder);
    waitForIdle(model);
    CloseHandle(lock);

    QVERIFY2(model.errorMessage().contains(QStringLiteral("in use")), qPrintable(model.errorMessage()));
    QVERIFY(!model.canUndo());
    QCOMPARE(readFile(lockedPath), QByteArray("keep\n"));
    QCOMPARE(readFile(freePath), QByteArray("keep\n"));
    QVERIFY(QDir(trashDir.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty());
}

void FileTreeModelTest::renamesPathIncludingCaseChange()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString oldPath = dir.filePath(QStringLiteral("case_test.txt"));
    QVERIFY(writeFile(oldPath, "sample"));

    FileTreeModel model;
    model.setRootPath(dir.path());
    waitForIdle(model);

    model.renamePath(oldPath, QStringLiteral("CASE_TEST.TXT"));
    waitForIdle(model);
    QVERIFY(model.errorMessage().isEmpty());
    QVERIFY(QFileInfo::exists(dir.filePath(QStringLiteral("CASE_TEST.TXT"))));

    model.renamePath(dir.filePath(QStringLiteral("CASE_TEST.TXT")), QStringLiteral("renamed.txt"));
    waitForIdle(model);
    QVERIFY(model.errorMessage().isEmpty());
    QVERIFY(QFileInfo::exists(dir.filePath(QStringLiteral("renamed.txt"))));
}

void FileTreeModelTest::discardsStaleRootLoad()
{
    QTemporaryDir first;
    QTemporaryDir second;
    QVERIFY(first.isValid());
    QVERIFY(second.isValid());
    QVERIFY(writeFile(first.filePath(QStringLiteral("first.txt"))));
    QVERIFY(writeFile(second.filePath(QStringLiteral("second.txt"))));

    FileTreeModel model;
    model.setRootPath(first.path());
    model.setRootPath(second.path());
    waitForIdle(model);
    QCOMPARE(model.rootPath(), QFileInfo(second.path()).canonicalFilePath());
    QVERIFY(rowNamed(model, QStringLiteral("second.txt")) >= 0);
    QCOMPARE(rowNamed(model, QStringLiteral("first.txt")), -1);
}

namespace spantui::test {
std::unique_ptr<QObject> createFileTreeModelTest()
{
    return std::make_unique<FileTreeModelTest>();
}
} // namespace spantui::test

#include "file_tree_model_test.moc"
