#pragma once

#include "terminal/api/terminal_types.h"
#include "terminal/terminal_constants.h"

// Qt defines `emit` as an empty macro; libghostty names a struct field so.
#pragma push_macro("emit")
#undef emit
#include <ghostty/vt.h>
#pragma pop_macro("emit")

#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <QByteArray>
#include <QByteArrayView>
#include <QHash>
#include <QSize>
#include <QVector>
#include <Qt>

namespace span::terminal {

class GhosttyEngine final {
public:
    using OutputCallback = std::function<void(const QByteArray &)>;
    using TitleCallback = std::function<void(const QString &)>;
    using ClipboardCallback = std::function<void(const QString &)>;
    using HostEventCallback = std::function<void(const TerminalHostEvent &)>;

    explicit GhosttyEngine(int columns = kDefaultColumns, int rows = kDefaultRows);
    ~GhosttyEngine();
    GhosttyEngine(const GhosttyEngine &) = delete;
    GhosttyEngine &operator=(const GhosttyEngine &) = delete;

    bool isReady() const { return m_ready; }

    void setOutputCallback(OutputCallback callback) { m_onOutput = std::move(callback); }
    void setTitleCallback(TitleCallback callback) { m_onTitle = std::move(callback); }
    // OSC 52 writes only; clipboard reads are never answered except explicit pasteEvent.
    void setClipboardCallback(ClipboardCallback callback) { m_onClipboard = std::move(callback); }
    void setHostEventCallback(HostEventCallback callback) { m_onHostEvent = std::move(callback); }
    void setCellPixelSize(QSize size);
    void setDefaultColors(const QColor &foreground, const QColor &background);
    void setAnsiPalette(const QVector<QColor> &palette);
    void setDefaultCursorShape(CursorShape shape);
    void setMaxScrollback(int lines);

    void feed(QByteArrayView bytes);
    void resize(int columns, int rows);
    void clearDisplay();

    void setWin32InputMode(bool enabled) { m_win32InputMode = enabled; }
    void setModifyOtherKeys(int level) { m_modifyOtherKeys = level; }

    void sendKeyStroke(const TerminalKeyStroke &stroke);
    void sendText(const QString &text);
    void beginPaste();
    void endPaste();
    void sendPasteBody(const QString &text);
    using PasteRepresentation = std::pair<QByteArray, QByteArray>;
    bool pasteEvent(const QVector<PasteRepresentation> &representations);
    bool mouseTracking() const;
    void sendMouseMove(int row, int column, Qt::KeyboardModifiers modifiers);
    void sendMouseButton(TerminalMouseButton button, bool pressed, int row, int column,
                         Qt::KeyboardModifiers modifiers);
    void setFocused(bool focused);

    void scrollViewportTo(qint64 row);
    void scrollViewportToBottom();
    void scrollViewportByPrompts(int delta);

    bool selectionEvent(const TerminalSelectionEvent &event);
    bool selectionAutoscrollTick();
    void selectAll();
    void clearSelection();
    QString selectedText() const;

    void setSearchNeedle(const QString &needle);
    void selectSearchMatch(bool newer);
    bool advanceSearch();
    TerminalSearchStatus searchStatus() const;

    Frame frame();
    void setWideOverscan(bool wide);
    quint64 graphicsRevision() const { return m_graphicsRevision; }
    TerminalScrollbar scrollbar() const;
    qint64 scrollbackRows() const;
    void compressHistory(bool full);

private:
    struct CachedLine {
        Line line;
        bool seen = false;
    };
    struct FrameReadContext;

    static void writePtyCallback(GhosttyTerminal, void *user, const uint8_t *data, size_t length);
    static void bellCallback(GhosttyTerminal, void *user);
    static void titleChangedCallback(GhosttyTerminal, void *user);
    static bool sizeCallback(GhosttyTerminal, void *user, GhosttySizeReportSize *size);
    static bool colorSchemeCallback(GhosttyTerminal, void *user, GhosttyColorScheme *scheme);
    static void clipboardWriteCallback(GhosttyTerminal, void *user, const GhosttyClipboardWrite *write);
    static void clipboardReadCallback(GhosttyTerminal, void *user, const GhosttyClipboardRead *read);
    static void notificationCallback(GhosttyTerminal, void *user,
                                     const GhosttyTerminalDesktopNotification *notification);
    static void progressCallback(GhosttyTerminal, void *user, const GhosttyTerminalProgressReport *report);
    static void semanticPromptCallback(GhosttyTerminal, void *user, const GhosttyTerminalSemanticPrompt *event);
    static GhosttyString xtversionCallback(GhosttyTerminal, void *user);

    void applyColors();
    void applyOverscan(std::optional<bool> atBottom = std::nullopt);
    GhosttyColorRgb basePaletteColor(int index) const;
    void respond(const QByteArray &bytes);
    void emitHostEvent(const TerminalHostEvent &event);
    bool modeEnabled(GhosttyMode mode) const;
    bool darkSurface() const;
    void reportColorScheme();
    bool win32Channel() const;
    QSize cellSize() const;
    QByteArray encodeKey(const TerminalKeyStroke &stroke);
    void encodeMouse(GhosttyMouseAction action, std::optional<GhosttyMouseButton> button, int row, int column,
                     Qt::KeyboardModifiers modifiers);
    void installSelection(const GhosttySelection *selection);
    GhosttySelectionGestureGeometry gestureGeometry() const;
    std::optional<GhosttyGridRef> screenRef(qint64 screenRow, int column) const;
    std::optional<GhosttyPointCoordinate> screenPoint(const GhosttyGridRef &ref) const;
    void readLine(qint64 screenRow, FrameReadContext &context, Line *line);
    void convertStyle(const GhosttyStyle &style, const FrameReadContext &context, CellStyle *cellStyle) const;
    bool resolveColor(const GhosttyStyleColor &color, const FrameReadContext &context, PackedColor *resolved) const;
    void readSearchMatches(Frame &frame, qint64 firstScreenRow) const;
    void readGraphics(Frame &frame);
    void readCursor(Frame &frame) const;

    GhosttyTerminal m_terminal = nullptr;
    GhosttyRenderState m_renderState = nullptr;
    GhosttyRenderStateRowIterator m_rowIterator = nullptr;
    GhosttyRenderStateRowCells m_cells = nullptr;
    GhosttyRenderStateImageIterator m_images = nullptr;
    GhosttyKeyEncoder m_keyEncoder = nullptr;
    GhosttyKeyEvent m_keyEvent = nullptr;
    GhosttyMouseEncoder m_mouseEncoder = nullptr;
    GhosttyMouseEvent m_mouseEvent = nullptr;
    GhosttySelectionGesture m_gesture = nullptr;
    GhosttySelectionGestureEvent m_gesturePress = nullptr;
    GhosttySelectionGestureEvent m_gestureDrag = nullptr;
    GhosttySelectionGestureEvent m_gestureRelease = nullptr;
    GhosttySelectionGestureEvent m_gestureAutoscroll = nullptr;
    GhosttySearch m_search = nullptr;
    bool m_ready = false;

    OutputCallback m_onOutput;
    TitleCallback m_onTitle;
    ClipboardCallback m_onClipboard;
    HostEventCallback m_onHostEvent;

    int m_columns = kDefaultColumns;
    int m_rows = kDefaultRows;
    QSize m_cellPixelSize;
    bool m_wideOverscan = true;
    uint16_t m_overscanAbove = 0;
    uint16_t m_overscanBelow = 0;
    QColor m_defaultForeground;
    QColor m_defaultBackground;
    QVector<QColor> m_ansiPalette;
    bool m_win32InputMode = false;
    int m_modifyOtherKeys = 0;
    int m_pressedMouseButtons = 0;
    bool m_promptMarks = false;
    GhosttySurfacePosition m_dragPosition{};
    QString m_searchNeedle;
    QByteArray m_xtversion;
    QVector<PasteRepresentation> m_pasteEventContents;

    QHash<TerminalRowId, CachedLine> m_lines;
    Line m_scratchLine;
    quint64 m_nextRevision = 1;
    quint64 m_graphicsRevision = 1;
    quint64 m_placementsGeneration = 0;
    bool m_graphicsInitialized = false;
    QVector<GraphicPlacement> m_cachedGraphics;
    QHash<QString, std::shared_ptr<const GraphicResource>> m_graphicResources;
};

} // namespace span::terminal
