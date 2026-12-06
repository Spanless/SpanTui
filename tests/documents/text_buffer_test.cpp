#include "documents/text_buffer.h"

#include <QTest>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <random>

namespace {

struct RandomEdit {
    int start = 0;
    int end = 0;
    QString inserted;
};

struct RandomSequence {
    QString initial;
    QVector<RandomEdit> edits;
};

QString applyReference(const QString &base, int start, int end, const QString &inserted)
{
    const int from = std::clamp(std::min(start, end), 0, int(base.size()));
    const int to = std::clamp(std::max(start, end), 0, int(base.size()));
    QString out = base;
    out.replace(from, to - from, inserted);
    return out;
}

bool verifyRandomRoundTrip(const RandomSequence &seq)
{
    TextBuffer buffer;
    buffer.setText(seq.initial);
    QString reference = seq.initial;
    if (buffer.toText() != reference || buffer.totalLength() != reference.size()) return false;

    QVector<QString> history;
    history.push_back(reference);

    int cursor = 0;
    for (const RandomEdit &edit : seq.edits) {
        const int len = int(reference.size());
        const int from = len > 0 ? (edit.start % (len + 1)) : 0;
        const int to = len > 0 ? (edit.end % (len + 1)) : 0;
        const QString nextRef = applyReference(reference, from, to, edit.inserted);
        const bool mutated = buffer.replaceRange(from, to, edit.inserted, cursor, cursor, false);
        if (mutated != (nextRef != reference)) return false;
        reference = nextRef;
        cursor = std::min(from, to) + int(edit.inserted.size());
        if (buffer.toText() != reference || buffer.totalLength() != reference.size()) return false;
        const TextPosition pos = buffer.positionForOffset(cursor);
        if (buffer.offsetForPosition(pos.line, pos.column) != cursor) return false;
        if (mutated) history.push_back(reference);
    }

    int cur = 0;
    int anc = 0;
    for (int i = int(history.size()) - 2; i >= 0; --i) {
        if (!buffer.undo(&cur, &anc) || buffer.toText() != history.at(i)) return false;
    }
    if (buffer.canUndo()) return false;

    for (int i = 1; i < history.size(); ++i) {
        if (!buffer.redo(&cur, &anc) || buffer.toText() != history.at(i)) return false;
    }
    return !buffer.canRedo() && buffer.toText() == history.last();
}

QString generateLines(int count)
{
    QString out;
    out.reserve(count * 12);
    for (int i = 0; i < count; ++i) {
        if (i > 0) out.append(QLatin1Char('\n'));
        out.append(QStringLiteral("line_"));
        out.append(QString::number(i + 1));
    }
    return out;
}

} // namespace

class TextBufferTest final : public QObject {
    Q_OBJECT

private slots:
    void splitsNormalizesAndMapsPositions();
    void handlesUndoRedoAndLargeDocumentSingleLineEdit();
    void maintainsIncrementalMaxColumnsAndOffsetsOnMultiLineEdits();
    void tracksCleanStateAndEnforcesUndoByteBudget();
    void breaksUndoCoalescingAcrossCleanCheckpointAndClampsOutdent();
    void randomEditsAndUndoRedoRoundTripProperty();
};

void TextBufferTest::splitsNormalizesAndMapsPositions()
{
    TextBuffer buffer;
    buffer.setText(QStringLiteral("alpha\r\n\tbeta\rgamma"));
    QCOMPARE(buffer.lineCount(), 3);
    QCOMPARE(buffer.lineText(1), QStringLiteral("alpha"));
    QCOMPARE(buffer.lineText(2), QStringLiteral("\tbeta"));
    QCOMPARE(buffer.lineText(3), QStringLiteral("gamma"));
    QCOMPARE(buffer.toText(), QStringLiteral("alpha\n\tbeta\ngamma"));
    QCOMPARE(buffer.maxColumns(4), 8);
    QCOMPARE(buffer.maxColumns(2), 6);

    const int offset = buffer.offsetForPosition(2, 3);
    QCOMPARE(offset, 8);
    QCOMPARE(buffer.positionForOffset(offset), (TextPosition{2, 3}));
    QCOMPARE(buffer.slice(6, 11), QStringLiteral("\tbeta"));
}

void TextBufferTest::handlesUndoRedoAndLargeDocumentSingleLineEdit()
{
    TextBuffer buffer;
    buffer.setText(generateLines(5000));
    QCOMPARE(buffer.lineCount(), 5000);
    QCOMPARE(buffer.lineText(4210), QStringLiteral("line_4210"));

    const int lineStart = buffer.offsetForLine(4210);
    QVERIFY(buffer.replaceRange(lineStart, lineStart + 4, QStringLiteral("ROW"), lineStart, lineStart, false));
    QCOMPARE(buffer.lineText(4210), QStringLiteral("ROW_4210"));
    QCOMPARE(buffer.lineCount(), 5000);

    int cursor = 0;
    int anchor = 0;
    QVERIFY(buffer.undo(&cursor, &anchor));
    QCOMPARE(buffer.lineText(4210), QStringLiteral("line_4210"));
    QVERIFY(buffer.redo(&cursor, &anchor));
    QCOMPARE(buffer.lineText(4210), QStringLiteral("ROW_4210"));
}

void TextBufferTest::maintainsIncrementalMaxColumnsAndOffsetsOnMultiLineEdits()
{
    TextBuffer buffer;
    buffer.setText(generateLines(200));
    const int line50Start = buffer.offsetForLine(50);
    const int line50End = line50Start + buffer.lineLength(50);
    const QString wide40(40, QLatin1Char('w'));
    QVERIFY(buffer.replaceRange(line50Start, line50End, wide40, line50Start, line50Start, false));
    QCOMPARE(buffer.maxColumns(4), 40);

    const int line10Start = buffer.offsetForLine(10);
    QVERIFY(buffer.replaceRange(line10Start, line10Start, QStringLiteral("short\nnext\n"), line10Start, line10Start,
                                false));
    QCOMPARE(buffer.lineCount(), 202);
    QCOMPARE(buffer.maxColumns(4), 40);
    QCOMPARE(buffer.positionForOffset(buffer.offsetForLine(52)), (TextPosition{52, 1}));
    QCOMPARE(buffer.lineText(52), wide40);

    const int line15Start = buffer.offsetForLine(15);
    const QString wide60(60, QLatin1Char('x'));
    QVERIFY(buffer.replaceRange(line15Start, line15Start, wide60 + QStringLiteral("\nabc\n"), line15Start, line15Start,
                                false));
    QCOMPARE(buffer.maxColumns(4), 60);

    const int wide60Start = buffer.offsetForLine(15);
    const int wide60End = buffer.offsetForLine(17);
    QVERIFY(buffer.replaceRange(wide60Start, wide60End, QStringLiteral("tiny\n"), wide60Start, wide60Start, false));
    QCOMPARE(buffer.maxColumns(4), 40);

    int cursor = 0;
    int anchor = 0;
    QVERIFY(buffer.undo(&cursor, &anchor));
    QCOMPARE(buffer.maxColumns(4), 60);
    QVERIFY(buffer.undo(&cursor, &anchor));
    QCOMPARE(buffer.maxColumns(4), 40);
}

void TextBufferTest::tracksCleanStateAndEnforcesUndoByteBudget()
{
    TextBuffer buffer;
    buffer.setText(QStringLiteral("hello\nworld"));
    QVERIFY(buffer.isAtCleanState());
    QVERIFY(buffer.equalsText(QStringLiteral("hello\nworld")));
    QVERIFY(!buffer.equalsText(QStringLiteral("hello\nworl")));

    QVERIFY(buffer.replaceRange(5, 5, QStringLiteral("!"), 5, 5, false));
    QVERIFY(!buffer.isAtCleanState());

    int cursor = 0;
    int anchor = 0;
    QVERIFY(buffer.undo(&cursor, &anchor));
    QVERIFY(buffer.isAtCleanState());
    QVERIFY(buffer.redo(&cursor, &anchor));
    QVERIFY(!buffer.isAtCleanState());

    buffer.markClean();
    QVERIFY(buffer.isAtCleanState());
    QVERIFY(buffer.undo(&cursor, &anchor));
    QVERIFY(!buffer.isAtCleanState());
    QVERIFY(buffer.redo(&cursor, &anchor));
    QVERIFY(buffer.isAtCleanState());

    TextBuffer budgeted;
    budgeted.setText(QString());
    const int chunkChars = 9 * 1024 * 1024;
    QVERIFY(budgeted.replaceRange(0, 0, QString(chunkChars, QLatin1Char('a')), 0, 0, false));
    QVERIFY(budgeted.replaceRange(0, 0, QString(chunkChars, QLatin1Char('b')), 0, 0, false));
    QVERIFY(budgeted.replaceRange(0, 0, QString(chunkChars, QLatin1Char('c')), 0, 0, false));
    QCOMPARE(budgeted.undoDepth(), 2);
    QVERIFY(budgeted.undoBytes() <= 48 * 1024 * 1024);

    QVERIFY(budgeted.undo(&cursor, &anchor));
    QCOMPARE(budgeted.lineLength(1), chunkChars * 2);
    QVERIFY(budgeted.undo(&cursor, &anchor));
    QCOMPARE(budgeted.lineLength(1), chunkChars);
    QVERIFY(!budgeted.canUndo());
}

void TextBufferTest::breaksUndoCoalescingAcrossCleanCheckpointAndClampsOutdent()
{
    TextBuffer buffer;
    buffer.setText(QStringLiteral("x"));
    QVERIFY(buffer.replaceRange(1, 1, QStringLiteral("a"), 1, 1, true));
    buffer.markClean();
    QVERIFY(buffer.isAtCleanState());

    QVERIFY(buffer.replaceRange(2, 2, QStringLiteral("b"), 2, 2, true));
    QCOMPARE(buffer.toText(), QStringLiteral("xab"));
    QVERIFY(!buffer.isAtCleanState());

    int cursor = 0;
    int anchor = 0;
    QVERIFY(buffer.undo(&cursor, &anchor));
    QCOMPARE(buffer.toText(), QStringLiteral("xa"));
    QVERIFY(buffer.isAtCleanState());

    // Simulate async save starting before setCleanStateId() runs.
    QVERIFY(buffer.replaceRange(2, 2, QStringLiteral("c"), 2, 2, true));
    const quint64 savedId = buffer.stateId();
    buffer.breakUndoCoalescing();
    QVERIFY(buffer.replaceRange(3, 3, QStringLiteral("d"), 3, 3, true));
    buffer.setCleanStateId(savedId);
    QVERIFY(!buffer.isAtCleanState());
    QVERIFY(buffer.undo(&cursor, &anchor));
    QCOMPARE(buffer.toText(), QStringLiteral("xac"));
    QVERIFY(buffer.isAtCleanState());

    // Multi-line outdent with selection ending inside line 2's leading spaces clamps to line 2 start.
    TextBuffer outdentBuf;
    outdentBuf.setText(QStringLiteral("    abc\n    def"));
    int nextCursor = 0;
    int nextAnchor = 0;
    QVERIFY(outdentBuf.indentSelection(10, 2, true, 4, &nextCursor, &nextAnchor));
    QCOMPARE(outdentBuf.toText(), QStringLiteral("abc\ndef"));
    QCOMPARE(nextAnchor, 0);
    QCOMPARE(nextCursor, outdentBuf.offsetForLine(2));
}

void TextBufferTest::randomEditsAndUndoRedoRoundTripProperty()
{
    const QStringList tokens{QStringLiteral("a"),
                             QStringLiteral("bc"),
                             QStringLiteral("\n"),
                             QStringLiteral("\t"),
                             QStringLiteral("中"),
                             QStringLiteral("  "),
                             QString()};
    std::mt19937 rng(0x5A17C0DEu);
    auto bounded = [&](int n) { return int(rng() % std::uint32_t(n)); };
    for (int trial = 0; trial < 80; ++trial) {
        RandomSequence seq;
        const int initTokens = bounded(8);
        for (int i = 0; i < initTokens; ++i) seq.initial.append(tokens.at(bounded(int(tokens.size()))));
        const int editCount = 1 + bounded(14);
        for (int i = 0; i < editCount; ++i) {
            seq.edits.push_back({bounded(64), bounded(64), tokens.at(bounded(int(tokens.size())))});
        }
        QVERIFY2(verifyRandomRoundTrip(seq),
                 qPrintable(QStringLiteral("trial %1 failed (edits=%2)").arg(trial).arg(seq.edits.size())));
    }
}

namespace spantui::test {
std::unique_ptr<QObject> createTextBufferTest()
{
    return std::make_unique<TextBufferTest>();
}
} // namespace spantui::test

#include "text_buffer_test.moc"
