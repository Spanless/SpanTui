#pragma once

#include "terminal/api/terminal_types.h"

#include <QByteArray>
#include <QString>

namespace span::terminal {

namespace TerminalWin32Input {

QByteArray keyRecords(const TerminalKeyStroke &stroke);
QByteArray text(const QString &text);

} // namespace TerminalWin32Input

} // namespace span::terminal
