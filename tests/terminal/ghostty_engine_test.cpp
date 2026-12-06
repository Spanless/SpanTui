#include "terminal/api/terminal_types.h"
#include "terminal/core/ghostty_engine.h"

#include <QTest>

#include <memory>
#include <utility>

using namespace span::terminal;

namespace {

constexpr Qt::KeyboardModifiers None = Qt::NoModifier;

QString lineText(const Line &line)
{
    QString text;
    for (int col = 0; col < line.cells.size(); ++col) {
        const Cell &cell = line.cells.at(col);
        if (cell.continuation()) continue;
        if (cell.isEmptyText()) {
            text.append(QLatin1Char(' '));
        } else {
            line.appendCellText(col, text);
        }
    }
    while (text.endsWith(QLatin1Char(' '))) text.chop(1);
    return text;
}

QStringList viewportText(const Frame &frame)
{
    QStringList rows;
    for (int row = 0; row < frame.rows && frame.viewportRow + row < frame.lines.size(); ++row)
        rows.append(lineText(frame.lines.at(frame.viewportRow + row)));
    return rows;
}

QByteArray numberedLines(int from, int to)
{
    QByteArray bytes;
    for (int index = from; index < to; ++index) bytes += "line " + QByteArray::number(index) + "\r\n";
    return bytes;
}

QByteArray keyRecord(int virtualKey, int scanCode, int unit, bool down, int state)
{
    return "\x1b[" + QByteArray::number(virtualKey) + ';' + QByteArray::number(scanCode) + ';'
        + QByteArray::number(unit) + ';' + (down ? '1' : '0') + ';' + QByteArray::number(state) + ";1_";
}

QByteArray characterRecords(int unit)
{
    return keyRecord(0, 0, unit, true, 0) + keyRecord(0, 0, unit, false, 0);
}

TerminalKeyStroke physicalUp(Qt::KeyboardModifiers modifiers = None)
{
    TerminalKeyStroke stroke = TerminalKeyStroke::named(TerminalKey::Up, modifiers);
    stroke.native = {0x26, 0x48,
                     TerminalControlKeyState::EnhancedKey
                         | (modifiers & Qt::ControlModifier ? TerminalControlKeyState::LeftCtrl : 0),
                     QString()};
    return stroke;
}

struct Terminal {
    GhosttyEngine engine;
    QByteArray output;
    QStringList clipboard;

    explicit Terminal(int columns = 20, int rows = 4) : engine(columns, rows)
    {
        engine.setOutputCallback([this](const QByteArray &bytes) { output += bytes; });
        engine.setClipboardCallback([this](const QString &text) { clipboard.append(text); });
        engine.setCellPixelSize(QSize(10, 20));
    }

    QByteArray feed(const QByteArray &bytes)
    {
        output.clear();
        engine.feed(bytes);
        return std::exchange(output, {});
    }

    QByteArray send(const QList<TerminalKeyStroke> &strokes)
    {
        output.clear();
        for (const TerminalKeyStroke &stroke : strokes) engine.sendKeyStroke(stroke);
        return std::exchange(output, {});
    }
};

} // namespace

class GhosttyEngineTest final : public QObject {
    Q_OBJECT

private slots:
    void readsTextAndWideCells();
    void scrollsTheViewportThroughHistory();
    void reflowsHistoryWhenColumnsChange();
    void alternateScreenHasNoHistoryOrPromptMarks();
    void deliversClipboardWritesButNeverReads();
    void answersSizeAndVersionButNotTitleReports();
    void refusesKittyFileMedia();
    void encodesLegacyAndKittyKeys();
    void win32AndNegotiatedVtProtocolKeyMode();
    void wrapsBracketedPasteAndForwardsMouseFocus();
    void adaptsOverscanForTallViewportAndExtractsStyledGraphemesAndLinks();
};

void GhosttyEngineTest::readsTextAndWideCells()
{
    Terminal terminal;
    terminal.feed("a\xe4\xb8\xad"
                  "b");
    const Frame frame = terminal.engine.frame();
    QCOMPARE(frame.columns, 20);
    QCOMPARE(frame.rows, 4);
    const Line &line = frame.lines.at(frame.viewportRow);
    QCOMPARE(line.cells.size(), 20);
    QCOMPARE(line.cellText(0), QStringLiteral("a"));
    QCOMPARE(line.cellText(1), QString(QChar(0x4e2d)));
    QCOMPARE(line.cells.at(1).width(), 2);
    QVERIFY(line.cells.at(2).continuation());
    QCOMPARE(line.cellText(3), QStringLiteral("b"));
    QVERIFY(!line.id.isNull());
    QVERIFY(line.revision > 0);
    QCOMPARE(frame.cursor.row, 0);
    QCOMPARE(frame.cursor.column, 4);
}

void GhosttyEngineTest::scrollsTheViewportThroughHistory()
{
    Terminal terminal(20, 4);
    terminal.feed(numberedLines(0, 12));
    const Frame bottom = terminal.engine.frame();
    const qint64 history = terminal.engine.scrollbackRows();
    QVERIFY(history > 0);
    QCOMPARE(bottom.scrollbar.total, history + 4);
    QCOMPARE(bottom.scrollbar.rows, 4);
    QVERIFY(bottom.scrollbar.atBottom());
    QCOMPARE(bottom.viewportRow, 4);
    QCOMPARE(bottom.lines.size(), 8);
    QVERIFY(bottom.cursor.visible);

    terminal.engine.scrollViewportTo(0);
    const Frame top = terminal.engine.frame();
    QCOMPARE(top.scrollbar.offset, qint64(0));
    QVERIFY(!top.scrollbar.atBottom());
    QCOMPARE(top.viewportRow, 0);
    QCOMPARE(viewportText(top).first(), QStringLiteral("line 0"));
    QCOMPARE(top.lines.size(), 8);
    QVERIFY(!top.cursor.visible);
    QCOMPARE(top.cursor.row, -1);
    QCOMPARE(top.cursor.column, -1);

    terminal.engine.scrollViewportTo(3);
    QCOMPARE(viewportText(terminal.engine.frame()).first(), QStringLiteral("line 3"));

    terminal.engine.setWideOverscan(false);
    const Frame narrow = terminal.engine.frame();
    QCOMPARE(narrow.viewportRow, 1);
    QCOMPARE(narrow.lines.size(), 6);
    QCOMPARE(viewportText(narrow).first(), QStringLiteral("line 3"));
    terminal.engine.setWideOverscan(true);
    QCOMPARE(terminal.engine.frame().lines.size(), 11);

    terminal.engine.scrollViewportToBottom();
    QVERIFY(terminal.engine.frame().scrollbar.atBottom());
}

void GhosttyEngineTest::reflowsHistoryWhenColumnsChange()
{
    Terminal terminal(10, 3);
    terminal.feed("abcdefghijKLMNO\r\n" + numberedLines(0, 6));
    terminal.engine.resize(30, 3);
    terminal.engine.scrollViewportTo(0);
    const Frame frame = terminal.engine.frame();
    QCOMPARE(frame.columns, 30);
    QCOMPARE(viewportText(frame).first(), QStringLiteral("abcdefghijKLMNO"));
    QVERIFY(!frame.lines.at(frame.viewportRow).softWrapped);
}

void GhosttyEngineTest::alternateScreenHasNoHistoryOrPromptMarks()
{
    Terminal terminal(20, 4);
    terminal.feed("\x1b]133;A\x07$ \r\n");
    QVERIFY(terminal.engine.frame().promptMarks);
    terminal.feed("\x1b[?1049h" + numberedLines(0, 20));
    const Frame frame = terminal.engine.frame();
    QVERIFY(frame.alternateScreen);
    QVERIFY(!frame.promptMarks);
    QCOMPARE(frame.scrollbar.total, qint64(4));
    terminal.feed("\x1b[?1049l");
    QVERIFY(!terminal.engine.frame().alternateScreen);
    QVERIFY(terminal.engine.frame().promptMarks);
}

void GhosttyEngineTest::deliversClipboardWritesButNeverReads()
{
    Terminal terminal;
    QVERIFY(terminal.feed("\x1b]52;c;" + QByteArray("hello").toBase64() + "\x07").isEmpty());
    QCOMPARE(terminal.clipboard, QStringList{QStringLiteral("hello")});
    const QByteArray reply = terminal.feed("\x1b]52;c;?\x07");
    QVERIFY2(!reply.contains("aGVsbG8"), reply.constData());
}

void GhosttyEngineTest::answersSizeAndVersionButNotTitleReports()
{
    Terminal terminal(20, 4);
    QCOMPARE(terminal.feed("\x1b[18t"), QByteArray("\x1b[8;4;20t"));
    QCOMPARE(terminal.feed("\x1b[14t"), QByteArray("\x1b[4;80;200t"));
    QVERIFY(terminal.feed("\x1b[>q").contains("SpanTui"));
    terminal.feed("\x1b]2;rm -rf\x07");
    QVERIFY(terminal.feed("\x1b[21t").isEmpty());
}

void GhosttyEngineTest::refusesKittyFileMedia()
{
    Terminal terminal(20, 4);
    terminal.feed("\x1b_Ga=T,f=100,t=f,q=2;" + QByteArray("C:\\Windows\\win.ini").toBase64() + "\x1b\\");
    terminal.feed("\x1b_Ga=T,f=100,t=t,q=2;" + QByteArray("C:\\Windows\\win.ini").toBase64() + "\x1b\\");
    QVERIFY(terminal.engine.frame().graphics.isEmpty());
}

void GhosttyEngineTest::encodesLegacyAndKittyKeys()
{
    Terminal terminal;
    const TerminalKeyStroke up = TerminalKeyStroke::named(TerminalKey::Up);
    QCOMPARE(terminal.send({up, TerminalKeyStroke::named(TerminalKey::Enter)}), QByteArray("\x1b[A\r"));
    QCOMPARE(terminal.send({TerminalKeyStroke::character(QStringLiteral("a"), Qt::ControlModifier)}),
             QByteArray("\x01"));
    QCOMPARE(terminal.send({TerminalKeyStroke::character(QStringLiteral("x"), Qt::AltModifier)}), QByteArray("\x1bx"));
    QVERIFY(terminal.send({TerminalKeyStroke::named(TerminalKey::Up, None, 0, TerminalKeyEvent::Release)}).isEmpty());
    QCOMPARE(terminal.send({TerminalKeyStroke::character(QStringLiteral("\""), Qt::ShiftModifier,
                                                         TerminalKeyEvent::Press, {'\'', '"', 0})}),
             QByteArray("\""));

    terminal.feed("\x1b[?1h");
    QCOMPARE(terminal.send({up}), QByteArray("\x1bOA"));
    terminal.feed("\x1b[?1l");

    QCOMPARE(terminal.feed("\x1b[?u"), QByteArray("\x1b[?0u"));
    QCOMPARE(terminal.feed("\x1b[>1u\x1b[?u"), QByteArray("\x1b[?1u"));
    QCOMPARE(terminal.send({TerminalKeyStroke::character(QStringLiteral("a"), Qt::ControlModifier)}),
             QByteArray("\x1b[97;5u"));
    QCOMPARE(terminal.feed("\x1b[<u\x1b[?u"), QByteArray("\x1b[?0u"));
    QCOMPARE(terminal.send({TerminalKeyStroke::character(QStringLiteral("a"), Qt::ControlModifier)}),
             QByteArray("\x01"));
}

void GhosttyEngineTest::win32AndNegotiatedVtProtocolKeyMode()
{
    Terminal terminal;
    terminal.engine.setWin32InputMode(true);
    TerminalKeyStroke release = physicalUp();
    release.event = TerminalKeyEvent::Release;
    QCOMPARE(terminal.send({physicalUp(), release}),
             keyRecord(0x26, 0x48, 0, true, 0x100) + keyRecord(0x26, 0x48, 0, false, 0x100));

    const QString curly(QChar(0x201c));
    terminal.output.clear();
    terminal.engine.sendText(QStringLiteral("a") + curly);
    terminal.engine.sendPasteBody(QString::fromUcs4(U"\U0001F600", 1));
    QCOMPARE(std::exchange(terminal.output, {}),
             QByteArray("a") + characterRecords(0x201c) + characterRecords(0xd83d) + characterRecords(0xde00));
    QCOMPARE(terminal.send({TerminalKeyStroke::named(TerminalKey::Enter)}), QByteArray("\r"));

    terminal.feed("\x1b[>1u");
    QCOMPARE(terminal.send({physicalUp(Qt::ControlModifier)}), QByteArray("\x1b[1;5A"));
    terminal.feed("\x1b[<u");
    terminal.engine.setModifyOtherKeys(2);
    QCOMPARE(terminal.send({physicalUp(Qt::ControlModifier)}), QByteArray("\x1b[1;5A"));
    terminal.engine.setModifyOtherKeys(0);
    QCOMPARE(terminal.send({physicalUp(Qt::ControlModifier)}), keyRecord(0x26, 0x48, 0, true, 0x108));

    terminal.engine.setWin32InputMode(false);
    QCOMPARE(terminal.send({physicalUp()}), QByteArray("\x1b[A"));
}

void GhosttyEngineTest::wrapsBracketedPasteAndForwardsMouseFocus()
{
    Terminal terminal;
    terminal.engine.beginPaste();
    terminal.engine.sendPasteBody(QStringLiteral("plain"));
    terminal.engine.endPaste();
    QCOMPARE(std::exchange(terminal.output, {}), QByteArray("plain"));

    terminal.feed("\x1b[?2004h");
    terminal.engine.beginPaste();
    terminal.engine.sendPasteBody(QStringLiteral("paste"));
    terminal.engine.endPaste();
    QCOMPARE(std::exchange(terminal.output, {}), QByteArray("\x1b[200~paste\x1b[201~"));

    QVERIFY(!terminal.engine.mouseTracking());
    terminal.engine.sendMouseButton(TerminalMouseButton::Left, true, 1, 2, None);
    QVERIFY(terminal.output.isEmpty());

    terminal.feed("\x1b[?1000h\x1b[?1006h");
    QVERIFY(terminal.engine.mouseTracking());
    terminal.engine.sendMouseButton(TerminalMouseButton::Left, true, 1, 2, None);
    terminal.engine.sendMouseButton(TerminalMouseButton::Left, false, 1, 2, None);
    QCOMPARE(std::exchange(terminal.output, {}), QByteArray("\x1b[<0;3;2M\x1b[<0;3;2m"));
    terminal.engine.sendMouseButton(TerminalMouseButton::WheelLeft, true, 1, 2, None);
    terminal.engine.sendMouseButton(TerminalMouseButton::WheelRight, true, 1, 2, None);
    QCOMPARE(std::exchange(terminal.output, {}), QByteArray("\x1b[<66;3;2M\x1b[<67;3;2M"));

    terminal.engine.setFocused(true);
    QVERIFY(terminal.output.isEmpty());
    terminal.feed("\x1b[?1004h");
    terminal.engine.setFocused(true);
    terminal.engine.setFocused(false);
    QCOMPARE(terminal.output, QByteArray("\x1b[I\x1b[O"));
}

void GhosttyEngineTest::adaptsOverscanForTallViewportAndExtractsStyledGraphemesAndLinks()
{
    Terminal tall(30, 40);
    tall.feed(numberedLines(0, 100));
    const Frame bottom = tall.engine.frame();
    QVERIFY(bottom.scrollbar.atBottom());
    QCOMPARE(bottom.viewportRow, 8);
    QCOMPARE(bottom.lines.size(), 48);

    tall.engine.scrollViewportTo(30);
    const Frame scrolled = tall.engine.frame();
    QCOMPARE(scrolled.viewportRow, 24);
    QCOMPARE(scrolled.lines.size(), 88);

    tall.engine.setWideOverscan(false);
    const Frame narrow = tall.engine.frame();
    QCOMPARE(narrow.viewportRow, 1);
    QCOMPARE(narrow.lines.size(), 42);

    Terminal styled(30, 4);
    styled.feed("\x1b[1;3;4;38;2;10;20;30;48;2;40;50;60mAAA\x1b[0m"
                "\x1b[48;2;70;80;90m \x1b[0m"
                "e\xcc\x81"
                "\x1b]8;;https://span.test\x07hhi\x1b]8;;\x07");
    const Frame frame = styled.engine.frame();
    const Line &line = frame.lines.at(frame.viewportRow);
    QCOMPARE(line.cellText(0), QStringLiteral("A"));
    QCOMPARE(line.cellText(1), QStringLiteral("A"));
    QCOMPARE(line.cellText(2), QStringLiteral("A"));
    QVERIFY(line.cells.at(2).style.bold());
    QVERIFY(line.cells.at(2).style.italic());
    QCOMPARE(line.cells.at(2).style.underline(), UnderlineStyle::Single);
    QCOMPARE(line.cells.at(2).style.foreground.toQColor(), QColor(10, 20, 30));
    QCOMPARE(line.cells.at(2).style.background.toQColor(), QColor(40, 50, 60));
    QCOMPARE(line.cells.at(3).style.background.toQColor(), QColor(70, 80, 90));
    QVERIFY(line.cells.at(4).isGraphemeCluster());
    QCOMPARE(line.cellText(4), QStringLiteral("e\u0301"));
    QCOMPARE(line.cellText(5), QStringLiteral("h"));
    QCOMPARE(line.cellText(6), QStringLiteral("h"));
    QCOMPARE(line.cellText(7), QStringLiteral("i"));
    QCOMPARE(line.cellHyperlink(5), QStringLiteral("https://span.test"));
    QCOMPARE(line.cellHyperlink(6), QStringLiteral("https://span.test"));
    QCOMPARE(line.cellHyperlink(7), QStringLiteral("https://span.test"));
    QCOMPARE(line.cellHyperlink(8), QString());
}

std::unique_ptr<QObject> createGhosttyEngineTest()
{
    return std::make_unique<GhosttyEngineTest>();
}

#include "ghostty_engine_test.moc"
