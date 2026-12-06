#include "terminal/render/terminal_ime_anchor_resolver.h"

#include <algorithm>

namespace span::terminal {

namespace {

bool cursorIsInside(const Cursor &cursor, const Frame &frame) {
    return cursor.row >= 0 && cursor.row < frame.rows
        && cursor.column >= 0 && cursor.column < frame.columns;
}

struct ReverseRunCandidate {
    int row = 0;
    int column = 0;
};

std::optional<ReverseRunCandidate> uniqueSingleCellReverseRun(const Frame &frame)
{
    std::optional<ReverseRunCandidate> unique;
    for (int row = 0; row < frame.rows && frame.viewportRow + row < frame.lines.size(); ++row) {
        const QVector<Cell> &cells = frame.lines.at(frame.viewportRow + row).cells;
        const int lineColumns = std::min(frame.columns, int(cells.size()));
        int column = 0;
        while (column < lineColumns) {
            const Cell &cell = cells.at(column);
            if (cell.continuation()) {
                ++column;
                continue;
            }

            const int occupiedColumns = std::max(1, cell.width());
            if (!cell.style.reverse()) {
                column += occupiedColumns;
                continue;
            }

            const int runStart = column;
            int logicalCells = 0;
            while (column < lineColumns) {
                const Cell &runCell = cells.at(column);
                if (runCell.continuation()) {
                    ++column;
                    continue;
                }
                if (!runCell.style.reverse()) {
                    break;
                }
                ++logicalCells;
                column += std::max(1, runCell.width());
            }
            if (logicalCells == 1) {
                if (unique) return std::nullopt;
                unique = ReverseRunCandidate{row, runStart};
            }
        }
    }
    return unique;
}

} // namespace

std::optional<Cursor> TerminalCursorResolver::resolveVisualCursor(const Frame &frame, quint64 frameTransportEpoch,
                                                                  bool liveViewport)
{
    if (!liveViewport || frameTransportEpoch == 0 || !frame.cursor.visible || !cursorIsInside(frame.cursor, frame)) {
        return std::nullopt;
    }
    return frame.cursor;
}

TerminalImeAnchor TerminalCursorResolver::resolveImeAnchor(const Frame &frame, quint64 frameTransportEpoch,
                                                           bool liveViewport)
{
    if (!liveViewport || frameTransportEpoch == 0 || frame.rows <= 0 || frame.columns <= 0) {
        return {};
    }
    if (frame.cursor.visible) {
        return cursorIsInside(frame.cursor, frame)
            ? TerminalImeAnchor{frame.cursor, TerminalImeAnchorSource::ProtocolCursor}
            : TerminalImeAnchor{};
    }
    if (const std::optional<ReverseRunCandidate> candidate = uniqueSingleCellReverseRun(frame)) {
        Cursor imeCursor = frame.cursor;
        imeCursor.row = candidate->row;
        imeCursor.column = candidate->column;
        return {imeCursor, TerminalImeAnchorSource::ReverseVideoCell};
    }
    // Never guess a visible IME anchor from a hidden protocol cursor.
    return {};
}

TerminalCursorResolution TerminalCursorResolver::resolve(const Frame &frame, quint64 frameTransportEpoch,
                                                         bool liveViewport)
{
    TerminalCursorResolution result;
    result.visualCursor = resolveVisualCursor(frame, frameTransportEpoch, liveViewport);
    result.imeAnchor = resolveImeAnchor(frame, frameTransportEpoch, liveViewport);
    return result;
}

} // namespace span::terminal
