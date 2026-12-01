#pragma once

#include <QColor>
#include <QHashFunctions>
#include <QPoint>
#include <QSize>
#include <QString>
#include <QStringView>
#include <QVector>
#include <QImage>
#include <QMetaType>
#include <memory>
#include <optional>
#include <type_traits>

namespace span::terminal {

enum class TerminalKey {
    Enter,
    Tab,
    Backspace,
    Escape,
    Up,
    Down,
    Left,
    Right,
    Insert,
    Delete,
    Home,
    End,
    PageUp,
    PageDown,
    Function
};

enum class TerminalKeyEvent : quint8 { Press, Repeat, Release };

struct TerminalTextKey {
    int codepoint = 0;
    int shiftedCodepoint = 0;
    int baseLayoutCodepoint = 0;
};

namespace TerminalControlKeyState {
constexpr quint32 RightAlt = 0x0001;
constexpr quint32 LeftAlt = 0x0002;
constexpr quint32 RightCtrl = 0x0004;
constexpr quint32 LeftCtrl = 0x0008;
constexpr quint32 Shift = 0x0010;
constexpr quint32 NumLock = 0x0020;
constexpr quint32 ScrollLock = 0x0040;
constexpr quint32 CapsLock = 0x0080;
constexpr quint32 EnhancedKey = 0x0100;
}

struct TerminalNativeKey {
    quint16 virtualKey = 0;
    quint16 scanCode = 0;
    quint32 controlKeyState = 0;
    QString text;
};

struct TerminalKeyStroke {
    TerminalKeyEvent event = TerminalKeyEvent::Press;
    Qt::KeyboardModifiers modifiers = Qt::NoModifier;
    std::optional<TerminalKey> key;
    int functionNumber = 0;
    QString text;
    TerminalTextKey textKey;
    bool keypad = false;
    TerminalNativeKey native;

    static TerminalKeyStroke named(TerminalKey key,
                                   Qt::KeyboardModifiers modifiers = Qt::NoModifier,
                                   int functionNumber = 0,
                                   TerminalKeyEvent event = TerminalKeyEvent::Press) {
        TerminalKeyStroke stroke;
        stroke.event = event;
        stroke.modifiers = modifiers;
        stroke.key = key;
        stroke.functionNumber = functionNumber;
        return stroke;
    }
    static TerminalKeyStroke character(const QString &text,
                                       Qt::KeyboardModifiers modifiers = Qt::NoModifier,
                                       TerminalKeyEvent event = TerminalKeyEvent::Press,
                                       TerminalTextKey textKey = {}) {
        TerminalKeyStroke stroke;
        stroke.event = event;
        stroke.modifiers = modifiers;
        stroke.text = text;
        stroke.textKey = textKey;
        return stroke;
    }
};

enum class CursorShape {
    Block,
    Underline,
    Bar
};

enum class UnderlineStyle : quint8 {
    None,
    Single,
    Double,
    Curly,
    Dotted,
    Dashed
};

enum class TerminalMouseButton : quint8 {
    Left = 1,
    Middle = 2,
    Right = 3,
    WheelUp = 4,
    WheelDown = 5,
    WheelLeft = 6,
    WheelRight = 7
};

struct PackedColor {
    quint32 bits = 0;

    static constexpr PackedColor defaultColor() noexcept { return {}; }
    static constexpr PackedColor palette(int index, quint8 r, quint8 g, quint8 b) noexcept
    {
        return {(1u << 28) | (quint32(index & 0x0f) << 24) | (quint32(r) << 16) | (quint32(g) << 8) | quint32(b)};
    }
    static constexpr PackedColor rgb(quint8 r, quint8 g, quint8 b) noexcept
    {
        return {(2u << 28) | (quint32(r) << 16) | (quint32(g) << 8) | quint32(b)};
    }
    static PackedColor fromQColor(const QColor &color) noexcept
    {
        return color.isValid() ? rgb(quint8(color.red()), quint8(color.green()), quint8(color.blue())) : defaultColor();
    }

    constexpr bool isDefault() const noexcept { return (bits >> 28) == 0u; }
    constexpr bool isPalette() const noexcept { return (bits >> 28) == 1u; }
    constexpr bool isRgb() const noexcept { return (bits >> 28) == 2u; }
    constexpr int paletteIndex() const noexcept { return isPalette() ? int((bits >> 24) & 0x0fu) : -1; }
    constexpr quint8 red() const noexcept { return quint8((bits >> 16) & 0xffu); }
    constexpr quint8 green() const noexcept { return quint8((bits >> 8) & 0xffu); }
    constexpr quint8 blue() const noexcept { return quint8(bits & 0xffu); }
    QColor toQColor() const noexcept { return isDefault() ? QColor() : QColor(int(red()), int(green()), int(blue())); }

    constexpr bool operator==(const PackedColor &other) const noexcept { return bits == other.bits; }
    constexpr bool operator!=(const PackedColor &other) const noexcept { return bits != other.bits; }
};

struct CellStyle {
    PackedColor foreground;
    PackedColor background;
    PackedColor underlineColor;
    quint16 flags = 0;
    quint16 hyperlinkIndex = 0;

    constexpr bool defaultForeground() const noexcept { return foreground.isDefault(); }
    constexpr bool defaultBackground() const noexcept { return background.isDefault(); }
    constexpr int foregroundPaletteIndex() const noexcept { return foreground.paletteIndex(); }
    constexpr int backgroundPaletteIndex() const noexcept { return background.paletteIndex(); }
    constexpr int underlineColorPaletteIndex() const noexcept { return underlineColor.paletteIndex(); }

    constexpr bool bold() const noexcept { return (flags & (1u << 0)) != 0; }
    constexpr void setBold(bool v) noexcept { flags = v ? quint16(flags | (1u << 0)) : quint16(flags & ~(1u << 0)); }
    constexpr bool faint() const noexcept { return (flags & (1u << 1)) != 0; }
    constexpr void setFaint(bool v) noexcept { flags = v ? quint16(flags | (1u << 1)) : quint16(flags & ~(1u << 1)); }
    constexpr bool italic() const noexcept { return (flags & (1u << 2)) != 0; }
    constexpr void setItalic(bool v) noexcept { flags = v ? quint16(flags | (1u << 2)) : quint16(flags & ~(1u << 2)); }
    constexpr UnderlineStyle underline() const noexcept { return UnderlineStyle((flags >> 3) & 0x07u); }
    constexpr void setUnderline(UnderlineStyle u) noexcept
    {
        flags = quint16((flags & ~(0x07u << 3)) | ((quint16(u) & 0x07u) << 3));
    }
    constexpr bool overline() const noexcept { return (flags & (1u << 6)) != 0; }
    constexpr void setOverline(bool v) noexcept
    {
        flags = v ? quint16(flags | (1u << 6)) : quint16(flags & ~(1u << 6));
    }
    constexpr bool strike() const noexcept { return (flags & (1u << 7)) != 0; }
    constexpr void setStrike(bool v) noexcept { flags = v ? quint16(flags | (1u << 7)) : quint16(flags & ~(1u << 7)); }
    constexpr bool blink() const noexcept { return (flags & (1u << 8)) != 0; }
    constexpr void setBlink(bool v) noexcept { flags = v ? quint16(flags | (1u << 8)) : quint16(flags & ~(1u << 8)); }
    constexpr bool reverse() const noexcept { return (flags & (1u << 9)) != 0; }
    constexpr void setReverse(bool v) noexcept { flags = v ? quint16(flags | (1u << 9)) : quint16(flags & ~(1u << 9)); }
    constexpr bool conceal() const noexcept { return (flags & (1u << 10)) != 0; }
    constexpr void setConceal(bool v) noexcept
    {
        flags = v ? quint16(flags | (1u << 10)) : quint16(flags & ~(1u << 10));
    }

    constexpr bool operator==(const CellStyle &other) const noexcept
    {
        return foreground == other.foreground && background == other.background
            && underlineColor == other.underlineColor && flags == other.flags && hyperlinkIndex == other.hyperlinkIndex;
    }
    constexpr bool operator!=(const CellStyle &other) const noexcept { return !(*this == other); }
};

struct Cell {
    // 0 = empty narrow cell; bits 0..20 = scalar or Line::graphemes index (bit 21);
    // bits 22..23 = widthCode (0->1, 1->2, 2->0); bit 24 = continuation.
    quint32 textToken = 0;
    CellStyle style;

    constexpr bool isGraphemeCluster() const noexcept { return (textToken & (1u << 21)) != 0; }
    constexpr bool isEmptyText() const noexcept { return !isGraphemeCluster() && (textToken & 0x1fffffu) == 0u; }
    constexpr bool isSingleCodepoint() const noexcept { return !isGraphemeCluster() && (textToken & 0x1fffffu) != 0u; }
    constexpr char32_t codepoint() const noexcept
    {
        return isSingleCodepoint() ? char32_t(textToken & 0x1fffffu) : U'\0';
    }
    constexpr int graphemeIndex() const noexcept { return isGraphemeCluster() ? int(textToken & 0x1fffffu) : -1; }

    constexpr void clearText() noexcept { textToken &= ~0x3fffffu; }
    constexpr void setCodepoint(char32_t cp) noexcept
    {
        textToken = (textToken & ~0x3fffffu) | (quint32(cp) & 0x1fffffu);
    }
    constexpr void setGraphemeIndex(int index) noexcept
    {
        textToken = (textToken & ~0x3fffffu) | (1u << 21) | (quint32(index) & 0x1fffffu);
    }

    constexpr int width() const noexcept
    {
        const quint32 code = (textToken >> 22) & 0x03u;
        return code == 0u ? 1 : (code == 1u ? 2 : 0);
    }
    constexpr void setWidth(int w) noexcept
    {
        const quint32 code = w <= 0 ? 2u : (w >= 2 ? 1u : 0u);
        textToken = (textToken & ~(0x03u << 22)) | (code << 22);
    }
    constexpr bool continuation() const noexcept { return (textToken & (1u << 24)) != 0; }
    constexpr void setContinuation(bool c) noexcept
    {
        textToken = c ? (textToken | (1u << 24)) : (textToken & ~(1u << 24));
    }

    constexpr bool operator==(const Cell &other) const noexcept
    {
        return textToken == other.textToken && style == other.style;
    }
    constexpr bool operator!=(const Cell &other) const noexcept { return !(*this == other); }
};

static_assert(sizeof(PackedColor) == 4);
static_assert(sizeof(CellStyle) == 16);
static_assert(sizeof(Cell) == 20);
static_assert(std::is_trivially_copyable_v<Cell>);
static_assert(std::has_unique_object_representations_v<Cell>);

} // namespace span::terminal

Q_DECLARE_TYPEINFO(span::terminal::PackedColor, Q_PRIMITIVE_TYPE);
Q_DECLARE_TYPEINFO(span::terminal::CellStyle, Q_PRIMITIVE_TYPE);
Q_DECLARE_TYPEINFO(span::terminal::Cell, Q_PRIMITIVE_TYPE);

namespace span::terminal {

struct TerminalRowId {
    quint64 high = 0;
    quint64 low = 0;

    bool isNull() const { return high == 0 && low == 0; }
    bool operator==(const TerminalRowId &other) const { return high == other.high && low == other.low; }
    bool operator!=(const TerminalRowId &other) const { return !(*this == other); }
};

inline size_t qHash(const TerminalRowId &id, size_t seed = 0) noexcept
{
    return qHashMulti(seed, id.high, id.low);
}

struct Line {
    TerminalRowId id;
    quint64 revision = 0;
    QVector<Cell> cells;
    QVector<QString> graphemes;
    QVector<QString> hyperlinks;
    bool softWrapped = false;
    bool hasBlink = false;
    int wrapColumns = -1;

    int usedColumns() const
    {
        const int columns = int(cells.size());
        return softWrapped && wrapColumns >= 0 ? qMin(wrapColumns, columns) : columns;
    }

    QString cellText(int column) const
    {
        if (column < 0 || column >= cells.size()) return {};
        const Cell &cell = cells.at(column);
        if (cell.isEmptyText()) return {};
        if (cell.isSingleCodepoint()) {
            const char32_t cp = cell.codepoint();
            return cp <= 0xffffu ? QString(QChar(char16_t(cp))) : QString::fromUcs4(&cp, 1);
        }
        return graphemes.value(cell.graphemeIndex());
    }

    void appendCellText(int column, QString &target) const
    {
        if (column < 0 || column >= cells.size()) return;
        const Cell &cell = cells.at(column);
        if (cell.isEmptyText()) return;
        if (cell.isSingleCodepoint()) {
            const char32_t cp = cell.codepoint();
            if (cp <= 0xffffu) {
                target.append(QChar(char16_t(cp)));
            } else {
                target.append(QChar(QChar::highSurrogate(cp)));
                target.append(QChar(QChar::lowSurrogate(cp)));
            }
            return;
        }
        const int index = cell.graphemeIndex();
        if (index >= 0 && index < graphemes.size()) target.append(graphemes.at(index));
    }

    bool cellHasNonSpaceText(int column) const noexcept
    {
        if (column < 0 || column >= cells.size()) return false;
        const Cell &cell = cells.at(column);
        if (cell.isEmptyText()) return false;
        if (cell.isSingleCodepoint()) return !QChar::isSpace(char32_t(cell.codepoint()));
        const int index = cell.graphemeIndex();
        if (index < 0 || index >= graphemes.size()) return false;
        const QStringView view(graphemes.at(index));
        for (qsizetype i = 0; i < view.size(); ++i) {
            const QChar ch = view.at(i);
            char32_t cp = ch.unicode();
            if (ch.isHighSurrogate() && i + 1 < view.size() && view.at(i + 1).isLowSurrogate()) {
                cp = QChar::surrogateToUcs4(ch, view.at(++i));
            }
            if (!QChar::isSpace(cp)) return true;
        }
        return false;
    }

    QString cellHyperlink(int column) const
    {
        if (column < 0 || column >= cells.size()) return {};
        const quint16 index = cells.at(column).style.hyperlinkIndex;
        return index == 0 ? QString() : hyperlinks.value(int(index) - 1);
    }

    int internGrapheme(QString cluster)
    {
        const int index = int(graphemes.size());
        graphemes.push_back(std::move(cluster));
        return index;
    }

    quint16 internHyperlink(const QString &uri)
    {
        if (uri.isEmpty()) return 0;
        if (!hyperlinks.isEmpty() && hyperlinks.constLast() == uri) return quint16(hyperlinks.size());
        for (qsizetype i = 0; i < hyperlinks.size(); ++i) {
            if (hyperlinks.at(i) == uri) return quint16(i + 1);
        }
        if (hyperlinks.size() >= 65535) return 0;
        hyperlinks.push_back(uri);
        return quint16(hyperlinks.size());
    }

    bool sameContent(const Line &other) const
    {
        return softWrapped == other.softWrapped && wrapColumns == other.wrapColumns && hasBlink == other.hasBlink
            && cells == other.cells && graphemes == other.graphemes && hyperlinks == other.hyperlinks;
    }
};

struct GraphicResource {
    QString id;
    QImage image;
    qint64 byteSize() const { return image.sizeInBytes(); }
};

struct GraphicPlacement {
    QString id;
    std::shared_ptr<const GraphicResource> resource;
    int row = 0;
    int column = 0;
    int columns = 0;
    int rows = 0;
    QPoint cellOffset;
    QSize pixelSize;
    int zIndex = 0;
};

struct Cursor {
    int row = 0;
    int column = 0;
    bool visible = true;
    bool blink = true;
    CursorShape shape = CursorShape::Block;
    QColor color;
};

struct TerminalScrollbar {
    qint64 total = 0;
    qint64 offset = 0;
    int rows = 0;

    bool atBottom() const { return offset + rows >= total; }
};

struct TerminalHighlight {
    int line = 0;
    int startColumn = 0;
    int endColumn = 0;
    bool current = false;

    bool operator==(const TerminalHighlight &other) const
    {
        return line == other.line && startColumn == other.startColumn && endColumn == other.endColumn
            && current == other.current;
    }
};

struct Frame {
    int columns = 0;
    int rows = 0;
    QVector<Line> lines;
    int viewportRow = 0;
    TerminalScrollbar scrollbar;
    Cursor cursor;
    bool alternateScreen = false;
    bool promptMarks = false;
    bool hasSelection = false;
    QVector<TerminalHighlight> selection;
    QVector<TerminalHighlight> searchMatches;
    QVector<GraphicPlacement> graphics;
};

struct TerminalSearchStatus {
    QString needle;
    int total = 0;
    int selected = -1;
    bool complete = true;
};

enum class TerminalProgressState : quint8 { None, Normal, Error, Indeterminate, Paused };

struct TerminalHostEvent {
    enum class Kind : quint8 { Bell, Notification, Progress };
    Kind kind = Kind::Bell;
    QString title;
    QString text;
    TerminalProgressState progress = TerminalProgressState::None;
    int progressValue = 0;
};

struct TerminalFrameSnapshot {
    Frame frame;
    TerminalSearchStatus search;
    quint64 sequence = 0;
    quint64 graphicsRevision = 0;
    quint64 transportEpoch = 0;
    quint64 viewportEpoch = 0;
    quint64 scrollRequest = 0;
    quint64 viewportJump = 0;
    int mouseMode = 0;
    bool synchronizedUpdateActive = false;
    bool fullRefresh = true;
};

struct TerminalViewportCell {
    int row = 0;
    int column = 0;
};

struct TerminalSelectionEvent {
    enum class Kind : quint8 { Press, Drag, Release };
    Kind kind = Kind::Press;
    int row = 0;
    int column = 0;
    qint64 offset = 0;
    qreal x = 0;
    qreal y = 0;
    qint64 timeMs = 0;
    int repeatIntervalMs = 400;
    bool rectangle = false;
};

} // namespace span::terminal

Q_DECLARE_METATYPE(span::terminal::TerminalHostEvent)
Q_DECLARE_METATYPE(span::terminal::TerminalSelectionEvent)
