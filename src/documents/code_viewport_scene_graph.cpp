#include "documents/code_viewport_scene_graph.h"

#include "graphics/scene_graph_mesh.h"

#include <QMatrix4x4>
#include <QQuickWindow>
#include <QSGClipNode>
#include <QSGNode>
#include <QSGRendererInterface>
#include <QSGSimpleRectNode>
#include <QSGTransformNode>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace {

using span::graphics::GlyphAtlas;
using span::graphics::GlyphMaterialPool;
using span::graphics::GlyphMeshNode;

constexpr qreal kNearlyEqualEpsilon = 0.0001;

bool nearlyEqual(qreal left, qreal right)
{
    return std::abs(left - right) <= kNearlyEqualEpsilon;
}

struct CachedMeshSlot {
    GlyphMeshNode mesh;
    quint64 revision = 0;
    qreal dpr = 0.0;
    QRectF softwareClip;

    void clear()
    {
        mesh.clear();
        revision = 0;
        dpr = 0.0;
        softwareClip = {};
    }
};

struct PaneSceneNodes {
    QSGClipNode *codeClip = nullptr;
    QSGTransformNode *codeBackdropTransform = nullptr;
    CachedMeshSlot codeBackdrop;
    QSGTransformNode *codeContentTransform = nullptr;
    CachedMeshSlot codeContent;
    QSGSimpleRectNode *cursorNode = nullptr;

    QSGClipNode *gutterClip = nullptr;
    QSGSimpleRectNode *gutterBgNode = nullptr;
    QSGTransformNode *gutterContentTransform = nullptr;
    CachedMeshSlot gutterContent;
    CachedMeshSlot gutterChrome;

    QRectF lastCodeClip;
    qreal lastCodeScrollX = 0.0;
    qreal lastCodeScrollY = 0.0;
    QRectF lastGutterClip;
    qreal lastGutterScrollY = 0.0;

    void init(QSGNode *parent)
    {
        codeClip = new QSGClipNode;
        codeClip->setIsRectangular(true);
        parent->appendChildNode(codeClip);

        codeBackdropTransform = new QSGTransformNode;
        codeClip->appendChildNode(codeBackdropTransform);

        codeContentTransform = new QSGTransformNode;
        codeClip->appendChildNode(codeContentTransform);

        cursorNode = new QSGSimpleRectNode;
        codeClip->appendChildNode(cursorNode);

        gutterClip = new QSGClipNode;
        gutterClip->setIsRectangular(true);
        parent->appendChildNode(gutterClip);

        gutterBgNode = new QSGSimpleRectNode;
        gutterClip->appendChildNode(gutterBgNode);

        gutterContentTransform = new QSGTransformNode;
        gutterClip->appendChildNode(gutterContentTransform);
    }

    void clearMeshes()
    {
        codeBackdrop.clear();
        codeContent.clear();
        gutterContent.clear();
        gutterChrome.clear();
    }

    void hide()
    {
        clearMeshes();
        cursorNode->setRect(QRectF());
        cursorNode->setColor(Qt::transparent);
        gutterBgNode->setRect(QRectF());
        gutterBgNode->setColor(Qt::transparent);
    }
};

class CodeViewportSceneNode final : public QSGClipNode {
public:
    explicit CodeViewportSceneNode(quint64 generation) : sceneGeneration(generation)
    {
        setIsRectangular(true);
        underlayNode = new QSGSimpleRectNode;
        appendChildNode(underlayNode);
        for (PaneSceneNodes &pane : panes) pane.init(this);
        splitDividerNode = new QSGSimpleRectNode;
        appendChildNode(splitDividerNode);
    }

    ~CodeViewportSceneNode() override
    {
        // Detach mesh children before destroying shared textures and materials.
        for (PaneSceneNodes &pane : panes) pane.clearMeshes();
    }

    void pruneAtlasMaterials()
    {
        QSet<const GlyphAtlas *> shown;
        const auto record = [&shown](const CachedMeshSlot &slot) {
            if (slot.mesh.atlas()) shown.insert(slot.mesh.atlas().get());
        };
        for (const PaneSceneNodes &pane : panes) {
            record(pane.codeBackdrop);
            record(pane.codeContent);
            record(pane.gutterContent);
            record(pane.gutterChrome);
        }
        materials.prune(shown);
    }

    quint64 sceneGeneration = 0;
    QRectF rootClip;
    QSGSimpleRectNode *underlayNode = nullptr;
    PaneSceneNodes panes[2];
    QSGSimpleRectNode *splitDividerNode = nullptr;
    GlyphMaterialPool materials;
};

void setTranslation(QSGTransformNode *node, qreal x, qreal y)
{
    QMatrix4x4 matrix;
    matrix.translate(float(x), float(y));
    node->setMatrix(matrix);
}

void syncRectNode(QSGSimpleRectNode *node, const QRectF &rect, const QColor &color)
{
    if (node->rect() != rect) node->setRect(rect);
    if (node->color() != color) node->setColor(color);
}

void syncMesh(CodeViewportSceneNode *root, QSGNode *parent, CachedMeshSlot &slot, const CodeViewportLayerData &layer,
              const QRectF &softwareClip, qreal dpr, QSGRendererInterface::GraphicsApi api, QQuickWindow *window)
{
    if (!layer.atlas || layer.batch.isEmpty()) {
        slot.clear();
        slot.revision = layer.revision;
        return;
    }

    const bool software = api == QSGRendererInterface::Software;
    if (slot.mesh.hasVisualChild() && slot.revision == layer.revision && slot.mesh.atlas() == layer.atlas
        && nearlyEqual(slot.dpr, dpr) && (!software || slot.softwareClip == softwareClip)) {
        return;
    }

    slot.revision = layer.revision;
    slot.dpr = dpr;
    slot.softwareClip = software ? softwareClip : QRectF();
    slot.mesh.syncBatch(parent, layer.atlas, layer.batch.vertices, layer.batch.indices, root->materials, api, window,
                        dpr, true, softwareClip);
}

} // namespace

QSGNode *CodeViewportSceneGraph::sync(QSGNode *oldNode, const CodeViewportSceneState &state, QQuickWindow *window)
{
    auto *root = static_cast<CodeViewportSceneNode *>(oldNode);
    if (!root || root->sceneGeneration != state.sceneGeneration) {
        delete root;
        root = new CodeViewportSceneNode(state.sceneGeneration);
    }

    const QRectF bounds(0.0, 0.0, std::max<qreal>(0.0, state.itemWidth), std::max<qreal>(0.0, state.itemHeight));
    if (root->rootClip != bounds) {
        root->rootClip = bounds;
        root->setClipRect(bounds);
    }
    syncRectNode(root->underlayNode, bounds, state.underlayColor);

    const QSGRendererInterface::GraphicsApi api =
        window ? window->rendererInterface()->graphicsApi() : QSGRendererInterface::Unknown;

    for (int i = 0; i < 2; ++i) {
        const CodeViewportPaneState &paneState = state.panes[i];
        PaneSceneNodes &paneNode = root->panes[i];
        if (!paneState.active || bounds.isEmpty()) {
            paneNode.hide();
            continue;
        }

        if (paneNode.lastCodeClip != paneState.codeClip) {
            paneNode.lastCodeClip = paneState.codeClip;
            paneNode.codeClip->setClipRect(paneState.codeClip);
        }
        if (!nearlyEqual(paneNode.lastCodeScrollY, paneState.codeScrollY)) {
            setTranslation(paneNode.codeBackdropTransform, 0.0, paneState.codeScrollY);
        }
        if (!nearlyEqual(paneNode.lastCodeScrollX, paneState.codeScrollX)
            || !nearlyEqual(paneNode.lastCodeScrollY, paneState.codeScrollY)) {
            paneNode.lastCodeScrollX = paneState.codeScrollX;
            paneNode.lastCodeScrollY = paneState.codeScrollY;
            setTranslation(paneNode.codeContentTransform, paneState.codeScrollX, paneState.codeScrollY);
        }

        if (paneState.codeClip.isEmpty()) {
            paneNode.codeBackdrop.clear();
            paneNode.codeContent.clear();
            syncRectNode(paneNode.cursorNode, QRectF(), Qt::transparent);
        } else {
            const QRectF backdropClip(paneState.codeClip.left(), paneState.codeClip.top() - paneState.codeScrollY,
                                      paneState.codeClip.width(), paneState.codeClip.height());
            const QRectF contentClip(paneState.codeClip.left() - paneState.codeScrollX,
                                     paneState.codeClip.top() - paneState.codeScrollY, paneState.codeClip.width(),
                                     paneState.codeClip.height());
            syncMesh(root, paneNode.codeBackdropTransform, paneNode.codeBackdrop, paneState.codeBackdrop, backdropClip,
                     state.devicePixelRatio, api, window);
            syncMesh(root, paneNode.codeContentTransform, paneNode.codeContent, paneState.codeContent, contentClip,
                     state.devicePixelRatio, api, window);

            if (paneState.showCursor && !paneState.cursorRect.isEmpty()) {
                syncRectNode(paneNode.cursorNode, paneState.cursorRect, paneState.cursorColor);
            } else {
                syncRectNode(paneNode.cursorNode, QRectF(), Qt::transparent);
            }
        }

        if (paneNode.lastGutterClip != paneState.gutterClip) {
            paneNode.lastGutterClip = paneState.gutterClip;
            paneNode.gutterClip->setClipRect(paneState.gutterClip);
        }

        if (!nearlyEqual(paneNode.lastGutterScrollY, paneState.gutterScrollY)) {
            paneNode.lastGutterScrollY = paneState.gutterScrollY;
            setTranslation(paneNode.gutterContentTransform, 0.0, paneState.gutterScrollY);
        }
        if (paneState.gutterClip.isEmpty()) {
            paneNode.gutterContent.clear();
            paneNode.gutterChrome.clear();
            syncRectNode(paneNode.gutterBgNode, QRectF(), Qt::transparent);
        } else {
            syncRectNode(paneNode.gutterBgNode, paneState.gutterBgRect, state.underlayColor);
            const QRectF gutterContentClip(paneState.gutterClip.left(),
                                           paneState.gutterClip.top() - paneState.gutterScrollY,
                                           paneState.gutterClip.width(), paneState.gutterClip.height());
            syncMesh(root, paneNode.gutterContentTransform, paneNode.gutterContent, paneState.gutterContent,
                     gutterContentClip, state.devicePixelRatio, api, window);
            syncMesh(root, paneNode.gutterClip, paneNode.gutterChrome, paneState.gutterChrome, paneState.gutterClip,
                     state.devicePixelRatio, api, window);
        }
    }

    if (state.showSplitDivider && !state.splitDividerRect.isEmpty() && !bounds.isEmpty()) {
        syncRectNode(root->splitDividerNode, state.splitDividerRect, state.splitDividerColor);
    } else {
        syncRectNode(root->splitDividerNode, QRectF(), Qt::transparent);
    }

    root->pruneAtlasMaterials();
    return root;
}
