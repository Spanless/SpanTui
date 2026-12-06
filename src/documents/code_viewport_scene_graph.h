#pragma once

#include "graphics/glyph_atlas.h"
#include "graphics/glyph_vertex.h"

#include <QColor>
#include <QRectF>

#include <memory>

class QQuickWindow;
class QSGNode;

struct CodeViewportLayerData {
    std::shared_ptr<const span::graphics::GlyphAtlas> atlas;
    span::graphics::GlyphBatch batch;
    quint64 revision = 0;
};

struct CodeViewportPaneState {
    bool active = false;
    QRectF codeClip;
    qreal codeScrollX = 0.0;
    qreal codeScrollY = 0.0;
    CodeViewportLayerData codeBackdrop;
    CodeViewportLayerData codeContent;
    bool showCursor = false;
    QRectF cursorRect;
    QColor cursorColor;
    QRectF gutterClip;
    QRectF gutterBgRect;
    qreal gutterScrollY = 0.0;
    CodeViewportLayerData gutterContent;
    CodeViewportLayerData gutterChrome;
};

struct CodeViewportSceneState {
    quint64 sceneGeneration = 0;
    qreal itemWidth = 0.0;
    qreal itemHeight = 0.0;
    qreal devicePixelRatio = 1.0;
    QColor underlayColor;
    bool showSplitDivider = false;
    QRectF splitDividerRect;
    QColor splitDividerColor;
    CodeViewportPaneState panes[2];
};

class CodeViewportSceneGraph final {
public:
    static QSGNode *sync(QSGNode *oldNode, const CodeViewportSceneState &state, QQuickWindow *window);
};
