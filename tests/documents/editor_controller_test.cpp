#include "documents/editor_controller.h"

#include <QElapsedTimer>
#include <QSignalSpy>
#include <QTest>

#include <memory>

class EditorControllerTest final : public QObject {
    Q_OBJECT

private slots:
    void supportsSearchAndGoToLine();
    void handlesInvalidRegexAndZeroLengthMatchesSafely();
    void supportsMultilineAnchorsAndLargeFileRegexSearch();
    void boundsCatastrophicRegexAndAtomicSelection();
    void computesGitGutterDiffAsynchronouslyAndShortCircuitsUntracked();
    void readOnlyBlocksMutationsAndCopyFallsBackToLine();
    void cursorMovementAndDeletionPreserveGraphemeClusters();
};

void EditorControllerTest::supportsSearchAndGoToLine()
{
    EditorController controller;
    controller.setText(QStringLiteral("word {\n  word\n}\n"));
    controller.setSearch(QStringLiteral("word"), true, true, false);
    QCOMPARE(controller.matchCount(), 2);
    QCOMPARE(controller.nextMatch(-1, false).value(QStringLiteral("start")).toInt(), 0);
    QCOMPARE(controller.nextMatch(0, false).value(QStringLiteral("start")).toInt(), 9);
    QCOMPARE(controller.nextMatch(-1, true).value(QStringLiteral("start")).toInt(), 9);
    QCOMPARE(controller.goToLine(2), 7);
    QCOMPARE(controller.lineCount(), 4);

    controller.setCursorOffset(0, false);
    QVERIFY(controller.stepSearch(false));
    QCOMPARE(controller.currentMatchIndex(), 2);
    QCOMPARE(controller.selectedText(), QStringLiteral("word"));
}

void EditorControllerTest::handlesInvalidRegexAndZeroLengthMatchesSafely()
{
    EditorController controller;
    controller.setText(QStringLiteral("alpha beta gamma\n"));

    controller.setSearch(QStringLiteral("[invalid("), true, false, true);
    QVERIFY(!controller.searchValid());
    QCOMPARE(controller.matchCount(), 0);

    controller.setSearch(QStringLiteral("^"), true, false, true);
    QVERIFY(controller.searchValid());
    QCOMPARE(controller.matchCount(), 0);

    controller.setSearch(QStringLiteral("\\b[a-z]{4}\\b"), true, false, true);
    QVERIFY(controller.searchValid());
    QCOMPARE(controller.matchCount(), 1);
}

void EditorControllerTest::supportsMultilineAnchorsAndLargeFileRegexSearch()
{
    EditorController controller;
    controller.setText(QStringLiteral("foo one\nbar foo\nfoo two\nend bar"));

    controller.setSearch(QStringLiteral("^foo"), true, false, true);
    QVERIFY(controller.searchValid());
    QCOMPARE(controller.matchCount(), 2);
    QCOMPARE(controller.searchMatches().at(0).first, 0);
    QCOMPARE(controller.searchMatches().at(1).first, controller.offsetForLine(3));

    controller.setSearch(QStringLiteral("bar$"), true, false, true);
    QVERIFY(controller.searchValid());
    QCOMPARE(controller.matchCount(), 1);
    QCOMPARE(controller.searchMatches().at(0).first, controller.offsetForLine(4) + 4);

    // Full-text multiline regex on a >40 KiB file must not drop tail matches.
    const QString filler = QStringLiteral("0123456789abcdefghijklmnopqrstuvwxyz____\n").repeated(1100);
    controller.setText(filler + QStringLiteral("needle\n  tail_hit\n"));
    controller.setSearch(QStringLiteral("needle\\s+tail_hit"), true, false, true);
    QVERIFY(controller.searchValid());
    QCOMPARE(controller.matchCount(), 1);
    QCOMPARE(controller.searchMatches().at(0).first, int(filler.size()));
}

void EditorControllerTest::boundsCatastrophicRegexAndAtomicSelection()
{
    EditorController controller;
    controller.setText(QStringLiteral("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaac\nneedle line\n"));

    QElapsedTimer timer;
    timer.start();
    controller.setSearch(QStringLiteral("(a+)+b"), true, false, true);
    QVERIFY(controller.searchValid());
    QCOMPARE(controller.matchCount(), 0);
    QVERIFY(timer.elapsed() < 1000);

    controller.setSearch(QStringLiteral("needle"), true, false, false);
    QCOMPARE(controller.matchCount(), 1);
    QVERIFY(controller.stepSearch(false));
    QCOMPARE(controller.selectedText(), QStringLiteral("needle"));

    QSignalSpy cursorSpy(&controller, &EditorController::cursorInfoChanged);
    controller.setSelection(0, 5);
    QCOMPARE(cursorSpy.count(), 1);
    QCOMPARE(controller.selectionAnchor(), 0);
    QCOMPARE(controller.cursorOffset(), 5);
    QCOMPARE(controller.selectedText(), QStringLiteral("aaaaa"));
}

void EditorControllerTest::computesGitGutterDiffAsynchronouslyAndShortCircuitsUntracked()
{
    EditorController controller;
    controller.setGitDiffDelayForTesting(5);
    controller.setText(QStringLiteral("alpha\nbeta\ngamma\ndelta"));

    QSignalSpy diffSpy(&controller, &EditorController::gitDiffChanged);
    controller.setBaseContent(QString(), false);
    QTRY_COMPARE_WITH_TIMEOUT(diffSpy.count(), 1, 5000);
    QCOMPARE(controller.gitAddedCount(), 4);
    QCOMPARE(controller.gitDeletedCount(), 0);
    QCOMPARE(controller.gitStatusAt(1), QStringLiteral("added"));
    QCOMPARE(controller.gitStatusAt(4), QStringLiteral("added"));
    QCOMPARE(controller.gitStatusAt(5), QString());

    controller.setBaseContent(QStringLiteral("alpha\nold1\nold2\ndelta"), true);
    QTRY_COMPARE_WITH_TIMEOUT(controller.gitAddedCount(), 2, 5000);
    QCOMPARE(controller.gitDeletedCount(), 2);
    QCOMPARE(controller.gitStatusAt(1), QString());
    QCOMPARE(controller.gitStatusAt(2), QStringLiteral("modified"));
    QCOMPARE(controller.gitStatusAt(3), QStringLiteral("modified"));
    QCOMPARE(controller.gitStatusAt(4), QString());

    controller.setText(QStringLiteral("alpha\ndelta"));
    QTRY_COMPARE_WITH_TIMEOUT(controller.gitAddedCount(), 0, 5000);
    QCOMPARE(controller.gitDeletedCount(), 2);
    QVERIFY(controller.deletionBeforeAt(2));
}

void EditorControllerTest::readOnlyBlocksMutationsAndCopyFallsBackToLine()
{
    EditorController controller;
    QSignalSpy edited(&controller, &EditorController::contentEdited);
    controller.setText(QStringLiteral("first line\nsecond line"));
    QCOMPARE(controller.lineCount(), 2);
    QCOMPARE(controller.maxColumns(), 11);

    controller.setCursorOffset(10, false);
    QVERIFY(controller.insertText(QStringLiteral("!"), false));
    QCOMPARE(edited.count(), 1);
    QVERIFY(controller.undo());
    QCOMPARE(controller.text(), QStringLiteral("first line\nsecond line"));

    controller.setCursorPosition(2, 3, false);
    QCOMPARE(controller.copySelectionOrLine(), QStringLiteral("second line"));

    controller.selectWordAt(controller.offsetForPosition(2, 3));
    QCOMPARE(controller.selectedText(), QStringLiteral("second"));
    QCOMPARE(controller.copySelectionOrLine(), QStringLiteral("second"));

    controller.setReadOnly(true);
    QSignalSpy rejected(&controller, &EditorController::readOnlyRejected);
    QVERIFY(!controller.insertText(QStringLiteral("x")));
    QVERIFY(!controller.deleteBackward());
    QCOMPARE(controller.text(), QStringLiteral("first line\nsecond line"));
    QCOMPARE(rejected.count(), 2);
}

void EditorControllerTest::cursorMovementAndDeletionPreserveGraphemeClusters()
{
    EditorController controller;
    controller.setText(QStringLiteral("a\U0001F680e\u0301b"));
    controller.setCursorOffset(0, false);

    controller.moveCursorRight(false, false);
    QCOMPARE(controller.cursorOffset(), 1);
    controller.moveCursorRight(false, false);
    QCOMPARE(controller.cursorOffset(), 3);
    controller.moveCursorRight(false, false);
    QCOMPARE(controller.cursorOffset(), 5);
    controller.moveCursorLeft(false, false);
    QCOMPARE(controller.cursorOffset(), 3);

    QVERIFY(controller.deleteForward(false));
    QCOMPARE(controller.text(), QStringLiteral("a\U0001F680b"));
    QVERIFY(controller.deleteBackward(false));
    QCOMPARE(controller.text(), QStringLiteral("ab"));

    controller.setText(QStringLiteral("\u4E2D\u6587\U0001F680"));
    QCOMPARE(controller.maxColumns(), 6);
}

namespace spantui::test {
std::unique_ptr<QObject> createEditorControllerTest()
{
    return std::make_unique<EditorControllerTest>();
}
} // namespace spantui::test

#include "editor_controller_test.moc"
