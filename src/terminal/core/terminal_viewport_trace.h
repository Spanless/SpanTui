#pragma once

#include "terminal/api/terminal_types.h"
#include <QJsonObject>

namespace span::terminal {

// Metadata only: never records terminal text or input bytes.
class TerminalViewportTrace final {
public:
    static bool enabled();
    static void setEnabled(bool enabled);
    static void record(const QString &session, const QString &stage,
                       QJsonObject details);
    static QJsonObject describeFrame(const Frame &frame);
};

} // namespace span::terminal
