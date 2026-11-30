#pragma once

#include "terminal/api/terminal_types.h"

#include <QHash>
#include <QKeyEvent>
#include <QString>
#include <QStringList>
#include <QVariantMap>

#include <optional>

class QInputEvent;

namespace span::terminal {

class TerminalInputRouting final {
public:
    static bool useLocalMouse(int mouseMode, const QInputEvent *event);
    static TerminalMouseButton mouseButton(Qt::MouseButton button);
    static Qt::KeyboardModifiers physicalMouseModifiers(Qt::KeyboardModifiers modifiers);
    static Qt::KeyboardModifiers physicalMouseModifiers(Qt::KeyboardModifiers modifiers, bool cocoa);
    static std::optional<TerminalKeyStroke> translateKey(const QKeyEvent *event,
                                                         bool altGrActive,
                                                         TerminalKeyEvent keyEvent);
    static quint32 physicalKey(const QKeyEvent *event);
    static bool identifiesAltGr(const QKeyEvent *event);
    static QHash<int, QStringList> shortcutTable(const QVariantMap &bindings);
    static QStringList shortcutActions(const QKeyEvent *event,
                                       const QHash<int, QStringList> &table);
    static bool isPlainCtrlC(const QKeyEvent *event, Qt::KeyboardModifiers modifiers);
    static bool claimsShortcutOverride(const QKeyEvent *event, const QHash<int, QStringList> &table,
                                       const QHash<int, QStringList> &applicationTable = {});
    static QVector<TerminalKeyStroke> alternateScrollKeys(int rows);
};

} // namespace span::terminal
