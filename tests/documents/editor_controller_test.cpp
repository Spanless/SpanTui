#include "documents/editor_controller.h"

#include <QSignalSpy>
#include <QTest>

#include <memory>

class EditorControllerTest final : public QObject {
    Q_OBJECT

private slots:
    void supportsSearchAndGoToLine();
    void handlesInvalidRegexAndZeroLengthMatchesSafely();
    void readOnlyBlocksMutationsAndCopyFallsBackToLine();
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

namespace spantui::test {
std::unique_ptr<QObject> createEditorControllerTest()
{
    return std::make_unique<EditorControllerTest>();
}
} // namespace spantui::test

#include "editor_controller_test.moc"
