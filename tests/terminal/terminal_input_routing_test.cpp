#include "terminal/render/terminal_input_routing.h"

#include <QCoreApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QtTest>

#include <memory>

using namespace span::terminal;

namespace {

constexpr quint32 kNativeShiftLeft = 0x00000001;
constexpr quint32 kNativeControlLeft = 0x00000002;
constexpr quint32 kNativeControlRight = 0x00000020;
constexpr quint32 kNativeAltRight = 0x00000040;
constexpr quint32 kNativeNumLock = 0x00000200;
constexpr quint32 kNativeExtendedKey = 0x01000000;

struct KeySpec {
    int key = 0;
    Qt::KeyboardModifiers modifiers = Qt::NoModifier;
    QString text;
    quint32 virtualKey = 0;
    quint32 scanCode = 0;
    quint32 nativeModifiers = 0;
    QEvent::Type type = QEvent::KeyPress;
};

std::unique_ptr<QKeyEvent> keyEvent(const KeySpec &spec)
{
    return std::make_unique<QKeyEvent>(spec.type, spec.key, spec.modifiers, spec.scanCode,
                                       spec.virtualKey, spec.nativeModifiers, spec.text);
}

std::optional<TerminalKeyStroke> translate(const KeySpec &spec, bool altGr = false,
                                           TerminalKeyEvent event = TerminalKeyEvent::Press)
{
    const auto qtEvent = keyEvent(spec);
    return TerminalInputRouting::translateKey(qtEvent.get(), altGr, event);
}

struct ScopedDontSwapCtrlAndMeta final {
    explicit ScopedDontSwapCtrlAndMeta(bool enabled)
        : m_previous(QCoreApplication::testAttribute(Qt::AA_MacDontSwapCtrlAndMeta))
    {
        QCoreApplication::setAttribute(Qt::AA_MacDontSwapCtrlAndMeta, enabled);
    }
    ~ScopedDontSwapCtrlAndMeta() { QCoreApplication::setAttribute(Qt::AA_MacDontSwapCtrlAndMeta, m_previous); }

private:
    bool m_previous = false;
};

} // namespace

class TerminalInputRoutingTest final : public QObject {
    Q_OBJECT

private slots:
    void translatesFunctionalAndTextKeys();
    void buildsNativeKeyRecordAndIdentifiesAltGr();
    void shortcutTableMapsSingleChordsAndLeavesUnboundSuper();
    void mouseStaysLocalUnlessProgramTracksIt();
    void mapsPhysicalMouseModifiers_data();
    void mapsPhysicalMouseModifiers();
};

void TerminalInputRoutingTest::translatesFunctionalAndTextKeys()
{
    const Qt::KeyboardModifiers none = Qt::NoModifier;
    const Qt::KeyboardModifiers shift = Qt::ShiftModifier;
    const Qt::KeyboardModifiers ctrl = Qt::ControlModifier;
    const Qt::KeyboardModifiers alt = Qt::AltModifier;

    struct FunctionalCase {
        int qtKey;
        Qt::KeyboardModifiers modifiers;
        TerminalKey expectedKey;
        int expectedFunction;
        Qt::KeyboardModifiers expectedModifiers;
    };
    const FunctionalCase functionalCases[] = {
        {Qt::Key_Return, none, TerminalKey::Enter, 0, none},
        {Qt::Key_Enter, Qt::KeypadModifier, TerminalKey::Enter, 0, none},
        {Qt::Key_Tab, none, TerminalKey::Tab, 0, none},
        {Qt::Key_Backtab, none, TerminalKey::Tab, 0, shift},
        {Qt::Key_Backspace, none, TerminalKey::Backspace, 0, none},
        {Qt::Key_Escape, none, TerminalKey::Escape, 0, none},
        {Qt::Key_Up, ctrl, TerminalKey::Up, 0, ctrl},
        {Qt::Key_Down, none, TerminalKey::Down, 0, none},
        {Qt::Key_Left, alt, TerminalKey::Left, 0, alt},
        {Qt::Key_Right, Qt::KeypadModifier, TerminalKey::Right, 0, none},
        {Qt::Key_Insert, none, TerminalKey::Insert, 0, none},
        {Qt::Key_Delete, none, TerminalKey::Delete, 0, none},
        {Qt::Key_Home, none, TerminalKey::Home, 0, none},
        {Qt::Key_End, none, TerminalKey::End, 0, none},
        {Qt::Key_PageUp, shift, TerminalKey::PageUp, 0, shift},
        {Qt::Key_PageDown, none, TerminalKey::PageDown, 0, none},
        {Qt::Key_F1, none, TerminalKey::Function, 1, none},
        {Qt::Key_F12, Qt::MetaModifier, TerminalKey::Function, 12, Qt::MetaModifier},
        {Qt::Key_F35, none, TerminalKey::Function, 35, none},
    };
    for (const FunctionalCase &tc : functionalCases) {
        const auto stroke = translate({tc.qtKey, tc.modifiers});
        QVERIFY(stroke.has_value());
        QVERIFY(stroke->key.has_value());
        QCOMPARE(int(*stroke->key), int(tc.expectedKey));
        QCOMPARE(stroke->functionNumber, tc.expectedFunction);
        QCOMPARE(stroke->modifiers.toInt(), tc.expectedModifiers.toInt());
        QVERIFY(stroke->text.isEmpty());
    }

    struct TextCase {
        int qtKey;
        Qt::KeyboardModifiers modifiers;
        QString text;
        int virtualKey;
        bool altGr;
        QString expectedText;
        Qt::KeyboardModifiers expectedModifiers;
        int codepoint;
        int shiftedCodepoint;
        int baseLayoutCodepoint;
    };
    const TextCase textCases[] = {
        {Qt::Key_A, none, QStringLiteral("a"), 'A', false, QStringLiteral("a"), none, 'a', 0, 'a'},
        {Qt::Key_A, shift, QStringLiteral("A"), 'A', false, QStringLiteral("A"), shift, 'a', 'A', 'a'},
        {Qt::Key_At, shift, QStringLiteral("@"), '2', false, QStringLiteral("@"), shift, '2', '@', '2'},
        {Qt::Key_QuoteDbl, shift, QStringLiteral("\""), 0xDE, false, QStringLiteral("\""), shift, '\'', '"', 0},
        {Qt::Key_C, ctrl, QStringLiteral("\x03"), 'C', false, QStringLiteral("c"), ctrl, 'c', 0, 'c'},
        {Qt::Key_BracketLeft, ctrl, QStringLiteral("\x1b"), 0xDB, false, QStringLiteral("["), ctrl, '[', 0, 0},
        {Qt::Key_2, ctrl, QString(), '2', false, QStringLiteral("2"), ctrl, '2', 0, '2'},
        {Qt::Key_X, alt, QString(), 'X', false, QStringLiteral("x"), alt, 'x', 0, 'x'},
        {Qt::Key_At, ctrl | alt, QStringLiteral("@"), 'Q', true, QStringLiteral("@"), none, '@', 0, 'q'},
        {Qt::Key_Q, ctrl | alt, QStringLiteral("@"), 'Q', false, QStringLiteral("q"), ctrl | alt, 'q', 0, 'q'},
        {0x0421, none, QString(QChar(0x0441)), 'C', false, QString(QChar(0x0441)), none, 0x0441, 0, 'c'},
        {Qt::Key_unknown, none, QStringLiteral("你好"), 0xE5, false, QStringLiteral("你好"), none, 0, 0, 0},
    };
    for (const TextCase &tc : textCases) {
        const auto stroke = translate({tc.qtKey, tc.modifiers, tc.text, quint32(tc.virtualKey)}, tc.altGr);
        QVERIFY(stroke.has_value());
        QVERIFY(!stroke->key.has_value());
        QCOMPARE(stroke->text, tc.expectedText);
        QCOMPARE(stroke->modifiers.toInt(), tc.expectedModifiers.toInt());
        QCOMPARE(stroke->textKey.codepoint, tc.codepoint);
        QCOMPARE(stroke->textKey.shiftedCodepoint, tc.shiftedCodepoint);
        QCOMPARE(stroke->textKey.baseLayoutCodepoint, tc.baseLayoutCodepoint);
    }
}

void TerminalInputRoutingTest::buildsNativeKeyRecordAndIdentifiesAltGr()
{
    namespace State = TerminalControlKeyState;
    struct NativeCase {
        int qtKey;
        Qt::KeyboardModifiers modifiers;
        QString text;
        int virtualKey;
        int scanCode;
        int nativeModifiers;
        int expectedVirtualKey;
        int expectedScanCode;
        int expectedState;
        QString expectedText;
    };
    const NativeCase cases[] = {
        {Qt::Key_A, Qt::ShiftModifier, QStringLiteral("A"), 0x41, 0x1E, int(kNativeShiftLeft | kNativeNumLock), 0x41,
         0x1E, int(State::Shift | State::NumLock), QStringLiteral("A")},
        {Qt::Key_Right, Qt::ControlModifier, QString(), 0x27, 0x14D, int(kNativeControlRight | kNativeExtendedKey),
         0x27, 0x4D, int(State::RightCtrl | State::EnhancedKey), QString()},
        {Qt::Key_At, Qt::ControlModifier | Qt::AltModifier, QStringLiteral("@"), 0x51, 0x10,
         int(kNativeControlLeft | kNativeAltRight), 0x51, 0x10, int(State::LeftCtrl | State::RightAlt),
         QStringLiteral("@")},
        {Qt::Key_A, Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier, QString(), 0x41, 0, 0, 0x41, 0,
         int(State::Shift | State::LeftCtrl | State::LeftAlt), QString()},
        {Qt::Key_unknown, Qt::NoModifier, QStringLiteral("字"), 0xE5, 0x1E, 0, 0, 0, 0, QString()},
        {Qt::Key_unknown, Qt::NoModifier, QStringLiteral("é"), 0xE7, 0, 0, 0, 0, 0, QString()},
        {Qt::Key_A, Qt::NoModifier, QStringLiteral("a"), 0, 0, 0, 0, 0, 0, QString()},
        {Qt::Key_A, Qt::NoModifier, QStringLiteral("a"), 0x1FF, 0x1E, 0, 0, 0, 0, QString()},
    };
    for (const NativeCase &tc : cases) {
        const auto stroke = translate({tc.qtKey, tc.modifiers, tc.text, quint32(tc.virtualKey), quint32(tc.scanCode),
                                       quint32(tc.nativeModifiers)});
        QVERIFY(stroke.has_value());
        QCOMPARE(int(stroke->native.virtualKey), tc.expectedVirtualKey);
        QCOMPARE(int(stroke->native.scanCode), tc.expectedScanCode);
        QCOMPARE(int(stroke->native.controlKeyState), tc.expectedState);
        QCOMPARE(stroke->native.text, tc.expectedText);
    }

    QVERIFY(!TerminalInputRouting::identifiesAltGr(nullptr));
    QVERIFY(TerminalInputRouting::identifiesAltGr(keyEvent({Qt::Key_AltGr}).get()));
    QVERIFY(TerminalInputRouting::identifiesAltGr(
        keyEvent({Qt::Key_Alt, Qt::AltModifier, QString(), 0xA5}).get()));
    QVERIFY(TerminalInputRouting::identifiesAltGr(
        keyEvent({Qt::Key_Q, Qt::GroupSwitchModifier, QStringLiteral("@")}).get()));
    QVERIFY(!TerminalInputRouting::identifiesAltGr(
        keyEvent({Qt::Key_Alt, Qt::ControlModifier | Qt::AltModifier, QString(), 0xA4}).get()));
}

void TerminalInputRoutingTest::shortcutTableMapsSingleChordsAndLeavesUnboundSuper()
{
    const QVariantMap bindings{
        {QStringLiteral("copy"), QStringLiteral("Ctrl+Shift+C")},
        {QStringLiteral("copyAlias"), QStringLiteral("Ctrl+Shift+C")},
        {QStringLiteral("paste"), QStringLiteral("Ctrl+Shift+V")},
        {QStringLiteral("multiChord"), QStringLiteral("Ctrl+K, Ctrl+S")},
        {QStringLiteral("unbound"), QString()},
    };
    const QHash<int, QStringList> table = TerminalInputRouting::shortcutTable(bindings);
    QCOMPARE(table.size(), 2);

    const auto copy = keyEvent({Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier});
    QCOMPARE(TerminalInputRouting::shortcutActions(copy.get(), table),
             (QStringList{QStringLiteral("copy"), QStringLiteral("copyAlias")}));
    const auto keypadPaste = keyEvent(
        {Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier | Qt::KeypadModifier});
    QCOMPARE(TerminalInputRouting::shortcutActions(keypadPaste.get(), table),
             QStringList{QStringLiteral("paste")});
    QVERIFY(TerminalInputRouting::shortcutActions(
                keyEvent({Qt::Key_C, Qt::ControlModifier}).get(), table).isEmpty());
    QVERIFY(TerminalInputRouting::shortcutActions(
                keyEvent({Qt::Key_K, Qt::ControlModifier}).get(), table).isEmpty());
    QVERIFY(TerminalInputRouting::shortcutActions(nullptr, table).isEmpty());
    QVERIFY(TerminalInputRouting::shortcutActions(copy.get(), {}).isEmpty());

    const QHash<int, QStringList> metaTable =
        TerminalInputRouting::shortcutTable({{QStringLiteral("copy"), QStringLiteral("Meta+C")}});
    QVERIFY(!TerminalInputRouting::claimsShortcutOverride(
        keyEvent({Qt::Key_Q, Qt::MetaModifier, QStringLiteral("q")}).get(), metaTable));
    QVERIFY(!TerminalInputRouting::claimsShortcutOverride(
        keyEvent({Qt::Key_H, Qt::MetaModifier | Qt::AltModifier}).get(), metaTable));
    QVERIFY(TerminalInputRouting::claimsShortcutOverride(keyEvent({Qt::Key_C, Qt::MetaModifier}).get(), metaTable));
    QVERIFY(TerminalInputRouting::claimsShortcutOverride(keyEvent({Qt::Key_Q, Qt::ControlModifier}).get(), metaTable));
    QVERIFY(TerminalInputRouting::claimsShortcutOverride(
        keyEvent({Qt::Key_Q, Qt::NoModifier, QStringLiteral("q")}).get(), metaTable));
    QVERIFY(!TerminalInputRouting::claimsShortcutOverride(nullptr, metaTable));

    const QHash<int, QStringList> application =
        TerminalInputRouting::shortcutTable({{QStringLiteral("app.closeTile"), QStringLiteral("Ctrl+Shift+W")},
                                             {QStringLiteral("app.copyClash"), QStringLiteral("Meta+C")}});
    QVERIFY(!TerminalInputRouting::claimsShortcutOverride(
        keyEvent({Qt::Key_W, Qt::ControlModifier | Qt::ShiftModifier}).get(), metaTable, application));
    QVERIFY(TerminalInputRouting::claimsShortcutOverride(keyEvent({Qt::Key_W, Qt::ControlModifier}).get(), metaTable,
                                                         application));
    QVERIFY(TerminalInputRouting::claimsShortcutOverride(keyEvent({Qt::Key_C, Qt::MetaModifier}).get(), metaTable,
                                                         application));
}

void TerminalInputRoutingTest::mouseStaysLocalUnlessProgramTracksIt()
{
    const QMouseEvent plain(QEvent::MouseButtonPress, QPointF(1, 1), QPointF(1, 1),
                            Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    const QMouseEvent shifted(QEvent::MouseButtonPress, QPointF(1, 1), QPointF(1, 1),
                              Qt::LeftButton, Qt::LeftButton, Qt::ShiftModifier);
    QVERIFY(TerminalInputRouting::useLocalMouse(0, &plain));
    QVERIFY(TerminalInputRouting::useLocalMouse(0, nullptr));
    QVERIFY(!TerminalInputRouting::useLocalMouse(1, &plain));
    QVERIFY(TerminalInputRouting::useLocalMouse(1, &shifted));
    QVERIFY(!TerminalInputRouting::useLocalMouse(1, nullptr));
}

void TerminalInputRoutingTest::mapsPhysicalMouseModifiers_data()
{
    QTest::addColumn<Qt::KeyboardModifiers>("reported");
    QTest::addColumn<bool>("cocoa");
    QTest::addColumn<Qt::KeyboardModifiers>("expected");

    const Qt::KeyboardModifiers none = Qt::NoModifier;
    const Qt::KeyboardModifiers shift = Qt::ShiftModifier;
    const Qt::KeyboardModifiers ctrl = Qt::ControlModifier;
    const Qt::KeyboardModifiers alt = Qt::AltModifier;
    const Qt::KeyboardModifiers meta = Qt::MetaModifier;
    const Qt::KeyboardModifiers extra = Qt::KeypadModifier | Qt::GroupSwitchModifier;

    QTest::newRow("cocoa-control-to-meta") << ctrl << true << meta;
    QTest::newRow("cocoa-meta-to-control") << meta << true << ctrl;
    QTest::newRow("cocoa-combo-strips-extra") << (meta | shift | alt | extra) << true << (ctrl | shift | alt);
    QTest::newRow("cocoa-both-swapped") << (ctrl | meta) << true << (ctrl | meta);
    QTest::newRow("cocoa-none") << none << true << none;
    QTest::newRow("non-cocoa-control") << (ctrl | extra) << false << ctrl;
    QTest::newRow("non-cocoa-meta") << (meta | shift | extra) << false << (meta | shift);
}

void TerminalInputRoutingTest::mapsPhysicalMouseModifiers()
{
    QFETCH(Qt::KeyboardModifiers, reported);
    QFETCH(bool, cocoa);
    QFETCH(Qt::KeyboardModifiers, expected);
    const ScopedDontSwapCtrlAndMeta allowSwap(false);
    QCOMPARE(TerminalInputRouting::physicalMouseModifiers(reported, cocoa).toInt(), expected.toInt());
}

std::unique_ptr<QObject> createTerminalInputRoutingTest()
{
    return std::make_unique<TerminalInputRoutingTest>();
}

#include "terminal_input_routing_test.moc"
