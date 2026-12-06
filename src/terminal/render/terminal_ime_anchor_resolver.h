#pragma once

#include "terminal/api/terminal_types.h"

#include <optional>

namespace span::terminal {

enum class TerminalImeAnchorSource : quint8 {
    None,
    ProtocolCursor,
    ReverseVideoCell,
};

struct TerminalImeAnchor {
    Cursor cursor;
    TerminalImeAnchorSource source = TerminalImeAnchorSource::None;

    bool isValid() const { return source != TerminalImeAnchorSource::None; }
};

struct TerminalCursorResolution {
    std::optional<Cursor> visualCursor;
    TerminalImeAnchor imeAnchor;
};

class TerminalCursorResolver final {
public:
    static std::optional<Cursor> resolveVisualCursor(const Frame &frame, quint64 frameTransportEpoch,
                                                     bool liveViewport);
    static TerminalImeAnchor resolveImeAnchor(const Frame &frame, quint64 frameTransportEpoch, bool liveViewport);
    static TerminalCursorResolution resolve(const Frame &frame, quint64 frameTransportEpoch, bool liveViewport);
};

} // namespace span::terminal
