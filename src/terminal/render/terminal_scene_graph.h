#pragma once

#include "terminal/api/terminal_types.h"
#include "terminal/render/terminal_frame_preparer.h"
#include "terminal/render/terminal_ime_composition_state.h"

#include <QColor>
#include <QFont>
#include <QVector>
#include <QRectF>

#include <optional>

class QQuickWindow;
class QSGNode;

namespace span::terminal {

class TerminalSceneGraph final {
public:
    struct PreeditPlacement {
        qreal originX = 0;
        qreal textWidth = 0;
        qreal cursorX = 0;
    };

    static PreeditPlacement placePreedit(const TerminalImeCompositionState &composition,
                                         const QFont &font,
                                         qreal anchorX,
                                         qreal cellWidth,
                                         qreal viewportWidth);

    static QRectF graphicRect(const GraphicPlacement &graphic, qreal cellWidth, qreal cellHeight);

    struct PaintState {
        quint64 sceneGeneration = 0;
        quint64 graphicsRevision = 0;
        quint64 contentPresentationSequence = 0;
        quint64 lastSnapshotSequence = 0;
        quint64 viewportEpoch = 0;
        const QVector<std::shared_ptr<const TerminalPreparedRow>> *allRows = nullptr;
        qsizetype visibleFirstIndex = 0;
        qsizetype visibleRowCount = 0;
        qreal rowOffset = 0;
        int liveRow = 0;
        bool blinkVisible = true;
        const Frame *frame = nullptr;
        qreal cellWidth = 0;
        qreal cellHeight = 0;
        qreal baseline = 0;
        qreal devicePixelRatio = 1;
        qreal itemWidth = 0;
        QVector<TerminalHighlight> selectionHighlights;
        QColor selectionColor;
        QVector<TerminalHighlight> searchHighlights;
        QColor searchMatchColor;
        QColor searchCurrentColor;
        bool showCursor = false;
        std::optional<Cursor> visualCursor;
        CursorShape cursorShape = CursorShape::Block;
        QColor cursorColor;
        qreal cursorOpacity = 1;
        bool paintPreedit = false;
        bool traceEnabled = false;
        const TerminalImeCompositionState *imeComposition = nullptr;
        QColor foreground;
        QColor background;
        QFont preeditFont;
        QQuickWindow *window = nullptr;
    };

    struct PaintResult {
        bool contentSequenceAdvanced = false;
        bool viewportTraceChanged = false;
        qsizetype rowCount = 0;
        int rowChildCount = 0;
        int updatedRows = 0;
    };

    static QSGNode *sync(QSGNode *oldNode, const PaintState &state, PaintResult &result);
};

} // namespace span::terminal
