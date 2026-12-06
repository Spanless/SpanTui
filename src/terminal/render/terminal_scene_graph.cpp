#include "terminal/render/terminal_scene_graph.h"

#include "graphics/scene_graph_mesh.h"
#include "terminal/render/terminal_drawn_glyphs.h"

#include <QColor>
#include <QHash>
#include <QImage>
#include <QMatrix4x4>
#include <QQuickWindow>
#include <QSGClipNode>
#include <QSGNode>
#include <QSGRendererInterface>
#include <QSGSimpleRectNode>
#include <QSGSimpleTextureNode>
#include <QSGTextNode>
#include <QSGTransformNode>
#include <QSGTexture>
#include <QSet>
#include <QTextLayout>
#include <QTextLine>
#include <QTextOption>
#include <QVarLengthArray>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

namespace span::terminal {

namespace {

using span::graphics::ColoredMeshNode;
using span::graphics::GlyphAtlas;
using span::graphics::GlyphInk;
using span::graphics::GlyphMaterialPool;
using span::graphics::GlyphMeshNode;
using span::graphics::GlyphVertex;

constexpr qreal kNearlyEqualEpsilon = 0.0001;
constexpr qsizetype kScrollWindowPadRows = 8;
constexpr int kMinGeometryVertices = 1024;
constexpr int kMinGeometryIndices = 1536;
constexpr int kGeometryGrowthDivisor = 4;
constexpr int kGeometryShrinkFactor = 4;
constexpr GlyphMeshNode::CapacityPolicy kCellMeshCapacity{kMinGeometryVertices, kMinGeometryIndices,
                                                          kGeometryGrowthDivisor, kGeometryShrinkFactor};
constexpr qreal kCursorVisibleOpacityThreshold = 0.001;

bool nearlyEqual(qreal left, qreal right)
{
    return qAbs(left - right) <= kNearlyEqualEpsilon;
}

bool sameImeFormats(const QVector<TerminalImeTextFormat> &left, const QVector<TerminalImeTextFormat> &right)
{
    if (left.size() != right.size()) return false;
    for (qsizetype i = 0; i < left.size(); ++i) {
        if (left.at(i).start != right.at(i).start || left.at(i).length != right.at(i).length
            || left.at(i).format != right.at(i).format) {
            return false;
        }
    }
    return true;
}

TerminalSceneGraph::PreeditPlacement placePreeditFromMetrics(qreal naturalTextWidth, qreal metricsCursorX,
                                                             qreal anchorX, qreal cellWidth, qreal viewportWidth)
{
    TerminalSceneGraph::PreeditPlacement result;
    result.textWidth = std::max(cellWidth, naturalTextWidth);
    result.originX = std::max<qreal>(0.0, anchorX);
    const qreal caretWidth = std::max<qreal>(1.0, cellWidth * 0.12);

    if (result.textWidth <= viewportWidth) {
        result.originX = std::min(result.originX, std::max<qreal>(0.0, viewportWidth - result.textWidth));
    } else {
        const qreal desiredRight = std::max<qreal>(caretWidth, viewportWidth - caretWidth);
        if (result.originX + metricsCursorX > desiredRight) {
            result.originX = desiredRight - metricsCursorX;
        }
        result.originX = std::clamp(result.originX, viewportWidth - result.textWidth, qreal(0.0));
    }
    const qreal maxCursorX = std::max<qreal>(0.0, viewportWidth - caretWidth);
    result.cursorX = std::clamp(result.originX + metricsCursorX, qreal(0.0), maxCursorX);
    return result;
}

void updateHighlightNode(QSGNode *layer, ColoredMeshNode &mesh, const QVector<TerminalHighlight> &highlights,
                         qsizetype rowCount, qreal cellWidth, qreal cellHeight, const QColor &color,
                         const QColor &currentColor)
{
    qsizetype quadCount = 0;
    for (const TerminalHighlight &mark : highlights) {
        if (mark.line >= 0 && mark.line < rowCount && mark.endColumn > mark.startColumn) ++quadCount;
    }
    const ColoredMeshNode::WriteTarget target = mesh.beginWrite(layer, int(quadCount * 4), int(quadCount * 6));
    if (!target) return;

    const GlyphInk normalInk = span::graphics::premultiplyColor(color);
    const GlyphInk currentInk = span::graphics::premultiplyColor(currentColor);
    int v = 0;
    int idx = 0;
    for (const TerminalHighlight &mark : highlights) {
        if (mark.line < 0 || mark.line >= rowCount || mark.endColumn <= mark.startColumn) continue;
        const float left = float(mark.startColumn * cellWidth);
        const float top = float(mark.line * cellHeight);
        const float right = float(mark.endColumn * cellWidth);
        const float bottom = float(top + cellHeight);
        const GlyphInk &ink = mark.current ? currentInk : normalInk;
        const quint32 base = quint32(v);
        target.vertices[v++].set(left, top, ink.r, ink.g, ink.b, ink.a);
        target.vertices[v++].set(right, top, ink.r, ink.g, ink.b, ink.a);
        target.vertices[v++].set(left, bottom, ink.r, ink.g, ink.b, ink.a);
        target.vertices[v++].set(right, bottom, ink.r, ink.g, ink.b, ink.a);
        target.indices[idx++] = base;
        target.indices[idx++] = base + 1;
        target.indices[idx++] = base + 2;
        target.indices[idx++] = base + 2;
        target.indices[idx++] = base + 1;
        target.indices[idx++] = base + 3;
    }
    mesh.endWrite(layer, target);
}

struct PreeditCacheKey {
    QString preedit;
    QVector<TerminalImeTextFormat> formats;
    int cursorPosition = 0;
    bool cursorVisible = true;
    QColor imeCursorColor;
    int anchorRow = 0;
    int anchorColumn = 0;
    int liveRow = 0;
    int frameColumns = 0;
    qreal cellWidth = 0;
    qreal cellHeight = 0;
    qreal baseline = 0;
    qreal devicePixelRatio = 1;
    qreal itemWidth = 0;
    QColor foreground;
    QColor background;
    QColor cursorColor;
    QFont font;

    bool operator==(const PreeditCacheKey &other) const
    {
        return preedit == other.preedit && cursorPosition == other.cursorPosition
            && cursorVisible == other.cursorVisible && imeCursorColor == other.imeCursorColor
            && anchorRow == other.anchorRow && anchorColumn == other.anchorColumn && liveRow == other.liveRow
            && frameColumns == other.frameColumns && nearlyEqual(cellWidth, other.cellWidth)
            && nearlyEqual(cellHeight, other.cellHeight) && nearlyEqual(baseline, other.baseline)
            && nearlyEqual(devicePixelRatio, other.devicePixelRatio) && nearlyEqual(itemWidth, other.itemWidth)
            && foreground == other.foreground && background == other.background && cursorColor == other.cursorColor
            && font == other.font && sameImeFormats(formats, other.formats);
    }
    bool operator!=(const PreeditCacheKey &other) const { return !(*this == other); }
};

class TerminalSceneNode final : public QSGClipNode {
public:
    explicit TerminalSceneNode(quint64 sceneGeneration) : sceneGeneration(sceneGeneration)
    {
        setIsRectangular(true);
        content = new QSGTransformNode;
        appendChildNode(content);
        graphicsLayer = new QSGClipNode;
        graphicsLayer->setIsRectangular(true);
        content->appendChildNode(graphicsLayer);
        searchLayer = new QSGNode;
        content->appendChildNode(searchLayer);
        selectionLayer = new QSGNode;
        content->appendChildNode(selectionLayer);
        cellsLayer = new QSGTransformNode;
        content->appendChildNode(cellsLayer);
        cursor = new QSGSimpleRectNode;
        cursor->setRect(QRectF());
        cursor->setColor(Qt::transparent);
        content->appendChildNode(cursor);
        preeditLayer = new QSGNode;
        content->appendChildNode(preeditLayer);
    }

    void setContentOffset(qreal y)
    {
        if (contentOffset == y) return;
        contentOffset = y;
        QMatrix4x4 matrix;
        matrix.translate(0.0f, float(y));
        content->setMatrix(matrix);
    }

    void setCellsOffset(qreal y)
    {
        if (cellsOffset == y) return;
        cellsOffset = y;
        QMatrix4x4 matrix;
        matrix.translate(0.0f, float(y));
        cellsLayer->setMatrix(matrix);
    }

    ~TerminalSceneNode() override
    {
        // Detach child nodes before destroying shared textures/materials.
        for (auto *node : std::as_const(graphicNodes)) {
            graphicsLayer->removeChildNode(node);
            delete node;
        }
        for (const auto &texture : std::as_const(graphicTextures)) {
            delete texture.texture;
        }
        for (GlyphMeshNode &mesh : cellNodes) {
            mesh.clear();
        }
        cellNodes.clear();
    }

    void pruneAtlasMaterials()
    {
        QSet<const GlyphAtlas *> shown;
        for (const GlyphMeshNode &mesh : cellNodes) {
            if (mesh.atlas()) shown.insert(mesh.atlas().get());
        }
        materials.prune(shown);
    }

    GlyphMaterialPool materials;

    struct GraphicTexture {
        QSGTexture *texture = nullptr;
        qint64 imageKey = 0;
    };
    QHash<QString, QSGSimpleTextureNode *> graphicNodes;
    QHash<QString, GraphicTexture> graphicTextures;

    QVector<std::shared_ptr<const TerminalPreparedRow>> shownRows;
    qsizetype windowFirstIndex = 0;
    bool windowValid = false;
    std::vector<GlyphMeshNode> cellNodes;
    qreal cellMeshRowHeight = 0;
    qreal cellMeshDpr = 0;
    bool cellMeshBlinkVisible = true;
    QSGTransformNode *content = nullptr;
    qreal contentOffset = 0;
    QSGTransformNode *cellsLayer = nullptr;
    qreal cellsOffset = 0;
    QRectF gridClip;
    QSGClipNode *graphicsLayer = nullptr;
    QSGNode *searchLayer = nullptr;
    QSGNode *selectionLayer = nullptr;
    ColoredMeshNode searchMesh;
    ColoredMeshNode selectionMesh;
    QSGSimpleRectNode *cursor = nullptr;
    QRectF cursorRect;
    QColor cursorColor = Qt::transparent;
    QSGNode *preeditLayer = nullptr;
    bool preeditActive = false;
    PreeditCacheKey preeditCache;
    quint64 graphicsRevision = 0;
    quint64 graphicSnapshotSequence = std::numeric_limits<quint64>::max();
    qreal graphicCellWidth = 0;
    qreal graphicCellHeight = 0;
    QRectF graphicViewport;
    int graphicLiveRow = 0;
    quint64 contentSequence = 0;
    quint64 viewportTraceSequence = std::numeric_limits<quint64>::max();
    quint64 viewportTraceEpoch = std::numeric_limits<quint64>::max();
    bool searchValid = false;
    QVector<TerminalHighlight> searchHighlights;
    QColor searchMatchColor;
    QColor searchCurrentColor;
    qreal searchCellWidth = 0;
    qreal searchCellHeight = 0;
    bool selectionValid = false;
    QVector<TerminalHighlight> selectionHighlights;
    QColor selectionColor;
    qreal selectionCellWidth = 0;
    qreal selectionCellHeight = 0;
    quint64 sceneGeneration = 0;
    std::vector<std::unique_ptr<QTextLayout>> preeditLayouts;
};

void clearChildren(QSGNode *node)
{
    while (node && node->firstChild()) {
        QSGNode *child = node->firstChild();
        node->removeChildNode(child);
        delete child;
    }
}

std::optional<qsizetype> findReusableWindowOffset(const TerminalSceneNode &root,
                                                  const QVector<std::shared_ptr<const TerminalPreparedRow>> *allRows,
                                                  qsizetype visStart, qsizetype visCount)
{
    if (!root.windowValid || visCount <= 0 || root.shownRows.size() < visCount) return std::nullopt;
    const qsizetype allCount = allRows ? allRows->size() : 0;
    const auto rowAt = [allRows, allCount](qsizetype index) -> const TerminalPreparedRow * {
        return allRows && index >= 0 && index < allCount ? allRows->at(index).get() : nullptr;
    };
    const auto matchesAt = [&](qsizetype offset) {
        if (offset < 0 || offset + visCount > root.shownRows.size()) return false;
        for (qsizetype r = 0; r < visCount; ++r) {
            if (root.shownRows.at(offset + r).get() != rowAt(visStart + r)) return false;
        }
        return true;
    };

    const qsizetype expected = visStart - root.windowFirstIndex;
    if (matchesAt(expected)) return expected;

    const TerminalPreparedRow *firstVisible = rowAt(visStart);
    if (!firstVisible) return std::nullopt;
    const qsizetype maxOffset = root.shownRows.size() - visCount;
    for (qsizetype offset = 0; offset <= maxOffset; ++offset) {
        if (offset != expected && root.shownRows.at(offset).get() == firstVisible && matchesAt(offset)) {
            return offset;
        }
    }
    return std::nullopt;
}

} // namespace

QRectF TerminalSceneGraph::graphicRect(const GraphicPlacement &graphic, qreal cellWidth, qreal cellHeight)
{
    if (graphic.pixelSize.isEmpty() || cellWidth <= 0 || cellHeight <= 0) {
        return {};
    }
    const qreal scaleX = cellWidth / std::max(1, qRound(cellWidth));
    const qreal scaleY = cellHeight / std::max(1, qRound(cellHeight));
    return QRectF(graphic.column * cellWidth + graphic.cellOffset.x() * scaleX,
                  graphic.row * cellHeight + graphic.cellOffset.y() * scaleY, graphic.pixelSize.width() * scaleX,
                  graphic.pixelSize.height() * scaleY);
}

TerminalSceneGraph::PreeditPlacement TerminalSceneGraph::placePreedit(const TerminalImeCompositionState &composition,
                                                                      const QFont &font, qreal anchorX, qreal cellWidth,
                                                                      qreal viewportWidth)
{
    const TerminalImeLayoutMetrics metrics = composition.layoutMetrics(font);
    return placePreeditFromMetrics(metrics.textWidth, metrics.cursorX, anchorX, cellWidth, viewportWidth);
}

QSGNode *TerminalSceneGraph::sync(QSGNode *oldNode, const PaintState &state, PaintResult &result)
{
    if (!state.frame || !state.imeComposition) {
        return oldNode;
    }
    result = {};

    auto *root = static_cast<TerminalSceneNode *>(oldNode);
    const bool rebuildScene = !root || root->sceneGeneration != state.sceneGeneration;
    if (rebuildScene) {
        delete root;
        root = new TerminalSceneNode(state.sceneGeneration);
    }

    if (state.contentPresentationSequence != 0 && root->contentSequence != state.contentPresentationSequence) {
        root->contentSequence = state.contentPresentationSequence;
        result.contentSequenceAdvanced = true;
    }

    const qreal dpr = state.devicePixelRatio;
    const qreal rowHeight = state.cellHeight;
    const QRectF gridClip(0, 0, state.itemWidth, state.frame->rows * rowHeight);
    if (root->gridClip != gridClip) {
        root->gridClip = gridClip;
        root->setClipRect(gridClip);
    }
    root->setContentOffset(TerminalGlyphGeometry::snap(state.rowOffset, dpr));

    const qsizetype visStart = state.visibleFirstIndex;
    const qsizetype rowCount = state.visibleRowCount;
    const qsizetype allCount = state.allRows ? state.allRows->size() : 0;
    const QSGRendererInterface::GraphicsApi api =
        state.window ? state.window->rendererInterface()->graphicsApi() : QSGRendererInterface::Unknown;
    const bool software = api == QSGRendererInterface::Software;

    const bool metricsMatch = nearlyEqual(root->cellMeshRowHeight, rowHeight) && nearlyEqual(root->cellMeshDpr, dpr);
    const std::optional<qsizetype> reusableOffset =
        metricsMatch ? findReusableWindowOffset(*root, state.allRows, visStart, rowCount) : std::nullopt;
    const bool emptyMatch = rowCount == 0 && root->windowValid && root->shownRows.isEmpty() && metricsMatch;
    const bool rowsChanged = !(reusableOffset.has_value() || emptyMatch);

    const bool blinkChanged = root->cellMeshBlinkVisible != state.blinkVisible;
    bool anyRowHasBlink = false;
    if (software && blinkChanged && !rowsChanged) {
        for (const auto &source : std::as_const(root->shownRows)) {
            if (source && source->hasBlink) {
                anyRowHasBlink = true;
                break;
            }
        }
    }

    if (rowsChanged || (software && blinkChanged && anyRowHasBlink)) {
        const qsizetype pad = software ? 0 : kScrollWindowPadRows;
        const qsizetype desiredStart = allCount > 0 ? std::clamp<qsizetype>(visStart - pad, 0, allCount) : visStart;
        const qsizetype desiredEnd =
            allCount > 0 ? std::clamp<qsizetype>(visStart + rowCount + pad, desiredStart, allCount) : visStart;
        const qsizetype buildStart = software ? visStart : std::min(visStart, desiredStart);
        const qsizetype buildEnd = software ? (visStart + rowCount) : std::max(visStart + rowCount, desiredEnd);
        const qsizetype buildCount = std::max<qsizetype>(0, buildEnd - buildStart);

        using RowPtr = std::shared_ptr<const TerminalPreparedRow>;
        const auto sourceRow = [allRows = state.allRows, allCount](qsizetype index) -> const RowPtr & {
            static const RowPtr empty;
            return allRows && index >= 0 && index < allCount ? allRows->at(index) : empty;
        };

        struct AtlasPlan {
            std::shared_ptr<const GlyphAtlas> atlas;
            qsizetype totalVertices = 0;
            qsizetype totalIndices = 0;
            qsizetype writtenVertices = 0;
            qsizetype writtenIndices = 0;
        };
        QVarLengthArray<AtlasPlan, 2> plans;
        const auto findPlanIndex = [&plans](const GlyphAtlas *atlas) -> qsizetype {
            for (qsizetype i = 0; i < plans.size(); ++i) {
                if (plans[i].atlas.get() == atlas) return i;
            }
            return -1;
        };

        for (qsizetype r = 0; r < buildCount; ++r) {
            const auto &source = sourceRow(buildStart + r);
            if (!source || !source->geometry.atlas || source->geometry.vertices.isEmpty()
                || source->geometry.indices.isEmpty()) {
                continue;
            }
            qsizetype planIdx = findPlanIndex(source->geometry.atlas.get());
            if (planIdx < 0) {
                planIdx = plans.size();
                plans.push_back({source->geometry.atlas, 0, 0, 0, 0});
            }
            plans[planIdx].totalVertices += source->geometry.vertices.size();
            plans[planIdx].totalIndices += source->geometry.indices.size();
        }

        while (root->cellNodes.size() > size_t(plans.size())) {
            root->cellNodes.back().clear();
            root->cellNodes.pop_back();
        }
        while (root->cellNodes.size() < size_t(plans.size())) {
            root->cellNodes.emplace_back();
        }

        if (software) {
            struct SoftwareBatch {
                QVector<GlyphVertex> vertices;
                QVector<quint32> indices;
            };
            QVarLengthArray<SoftwareBatch, 2> batches(plans.size());
            for (qsizetype i = 0; i < plans.size(); ++i) {
                batches[i].vertices.reserve(plans[i].totalVertices);
                batches[i].indices.reserve(plans[i].totalIndices);
            }
            for (qsizetype r = 0; r < buildCount; ++r) {
                const auto &source = sourceRow(buildStart + r);
                if (!source || !source->geometry.atlas || source->geometry.vertices.isEmpty()
                    || source->geometry.indices.isEmpty()) {
                    continue;
                }
                const qsizetype planIdx = findPlanIndex(source->geometry.atlas.get());
                SoftwareBatch &batch = batches[planIdx];
                const float yOffset = float(TerminalGlyphGeometry::snap(r * rowHeight, dpr));
                const quint32 baseVertex = quint32(batch.vertices.size());
                const QVector<GlyphVertex> &srcVerts = source->geometry.vertices;
                const qsizetype oldVerts = batch.vertices.size();
                batch.vertices.resize(oldVerts + srcVerts.size());
                GlyphVertex *dstVerts = batch.vertices.data() + oldVerts;
                for (qsizetype i = 0; i < srcVerts.size(); ++i) {
                    GlyphVertex v = srcVerts.at(i);
                    v.y += yOffset;
                    dstVerts[i] = v;
                }
                const QVector<quint16> &srcIdx = source->geometry.indices;
                const qsizetype oldIdx = batch.indices.size();
                batch.indices.resize(oldIdx + srcIdx.size());
                quint32 *dstIdx = batch.indices.data() + oldIdx;
                for (qsizetype i = 0; i < srcIdx.size(); ++i) {
                    dstIdx[i] = baseVertex + quint32(srcIdx.at(i));
                }
            }
            for (qsizetype index = 0; index < plans.size(); ++index) {
                root->cellNodes[size_t(index)].syncSoftware(
                    root->cellsLayer, plans[index].atlas, batches[index].vertices, batches[index].indices,
                    root->materials, api, state.window, dpr, state.blinkVisible);
            }
        } else {
            QVarLengthArray<GlyphMeshNode::HardwareWriteTarget, 2> targets(plans.size());
            for (qsizetype index = 0; index < plans.size(); ++index) {
                const AtlasPlan &plan = plans[index];
                targets[index] = root->cellNodes[size_t(index)].beginHardwareWrite(
                    root->cellsLayer, plan.atlas, int(plan.totalVertices), int(plan.totalIndices), kCellMeshCapacity);
            }

            for (qsizetype r = 0; r < buildCount; ++r) {
                const auto &source = sourceRow(buildStart + r);
                if (!source || !source->geometry.atlas || source->geometry.vertices.isEmpty()
                    || source->geometry.indices.isEmpty()) {
                    continue;
                }
                const qsizetype planIdx = findPlanIndex(source->geometry.atlas.get());
                AtlasPlan &plan = plans[planIdx];
                const GlyphMeshNode::HardwareWriteTarget &target = targets[planIdx];
                if (!target) continue;
                const float yOffset = float(TerminalGlyphGeometry::snap(r * rowHeight, dpr));
                const quint32 baseVertex = quint32(plan.writtenVertices);
                const QVector<GlyphVertex> &srcVerts = source->geometry.vertices;
                GlyphVertex *dstVerts = target.vertices + plan.writtenVertices;
                for (qsizetype i = 0; i < srcVerts.size(); ++i) {
                    GlyphVertex v = srcVerts.at(i);
                    v.y += yOffset;
                    dstVerts[i] = v;
                }
                plan.writtenVertices += srcVerts.size();

                const QVector<quint16> &srcIdx = source->geometry.indices;
                quint32 *dstIdx = target.indices + plan.writtenIndices;
                for (qsizetype i = 0; i < srcIdx.size(); ++i) {
                    dstIdx[i] = baseVertex + quint32(srcIdx.at(i));
                }
                plan.writtenIndices += srcIdx.size();
            }

            for (qsizetype index = 0; index < plans.size(); ++index) {
                root->cellNodes[size_t(index)].endHardwareWrite(root->cellsLayer, targets[index],
                                                                int(plans[index].writtenIndices), root->materials, api,
                                                                state.blinkVisible);
            }
        }

        root->shownRows.resize(buildCount);
        for (qsizetype r = 0; r < buildCount; ++r) {
            root->shownRows[r] = sourceRow(buildStart + r);
        }
        root->windowFirstIndex = buildStart;
        root->windowValid = true;
        root->setCellsOffset(TerminalGlyphGeometry::snap((buildStart - visStart) * rowHeight, dpr));
        root->cellMeshRowHeight = rowHeight;
        root->cellMeshDpr = dpr;
        root->cellMeshBlinkVisible = state.blinkVisible;
        root->pruneAtlasMaterials();
        result.updatedRows = int(buildCount);
    } else {
        if (reusableOffset.has_value()) {
            root->setCellsOffset(TerminalGlyphGeometry::snap(-(*reusableOffset) * rowHeight, dpr));
        }
        if (blinkChanged) {
            root->cellMeshBlinkVisible = state.blinkVisible;
            if (!software) {
                for (GlyphMeshNode &mesh : root->cellNodes) {
                    mesh.setBlinkVisible(root->materials, api, state.blinkVisible);
                }
            }
        }
    }

    if (state.traceEnabled
        && (root->viewportTraceSequence != state.lastSnapshotSequence
            || root->viewportTraceEpoch != state.viewportEpoch)) {
        root->viewportTraceSequence = state.lastSnapshotSequence;
        root->viewportTraceEpoch = state.viewportEpoch;
        result.viewportTraceChanged = true;
        result.rowCount = rowCount;
        for (const GlyphMeshNode &mesh : root->cellNodes) {
            if (mesh.hasVisualChild()) {
                ++result.rowChildCount;
            }
        }
    }

    const bool hasAnyGraphics =
        !state.frame->graphics.isEmpty() || !root->graphicNodes.isEmpty() || !root->graphicTextures.isEmpty();
    if (!hasAnyGraphics) {
        root->graphicsRevision = state.graphicsRevision;
        root->graphicSnapshotSequence = state.lastSnapshotSequence;
    } else {
        const QRectF graphicViewport(0, 0, std::min(state.itemWidth, state.frame->columns * state.cellWidth),
                                     rowCount * state.cellHeight);
        if (state.window
            && (root->graphicsRevision != state.graphicsRevision
                || root->graphicSnapshotSequence != state.lastSnapshotSequence
                || root->graphicCellWidth != state.cellWidth || root->graphicCellHeight != state.cellHeight
                || root->graphicViewport != graphicViewport || root->graphicLiveRow != state.liveRow)) {
            if (root->graphicViewport != graphicViewport) {
                root->graphicsLayer->setClipRect(graphicViewport);
            }
            QSet<QString> liveNodes;
            QSet<QString> liveTextures;
            QVector<QSGTexture *> retiredTextures;
            QVector<const GraphicPlacement *> ordered;
            ordered.reserve(state.frame->graphics.size());
            for (const auto &graphic : state.frame->graphics) {
                ordered.append(&graphic);
            }
            std::stable_sort(ordered.begin(), ordered.end(),
                             [](const auto *left, const auto *right) { return left->zIndex < right->zIndex; });
            QSGNode *previousNode = nullptr;
            for (const auto *placement : std::as_const(ordered)) {
                const auto &graphic = *placement;
                if (!graphic.resource || liveNodes.contains(graphic.id)) {
                    continue;
                }
                const QImage &image = graphic.resource->image;
                if (image.isNull()) {
                    continue;
                }
                const QString &resourceId = graphic.resource->id;
                liveTextures.insert(resourceId);
                const QRectF rect = graphicRect(graphic, state.cellWidth, state.cellHeight)
                                        .translated(0, state.liveRow * state.cellHeight);
                if (!rect.intersects(graphicViewport)) {
                    continue;
                }
                auto texture = root->graphicTextures.find(resourceId);
                if (texture == root->graphicTextures.end() || texture->imageKey != image.cacheKey()) {
                    QSGTexture *uploaded = state.window->createTextureFromImage(image);
                    if (!uploaded) {
                        continue;
                    }
                    if (texture != root->graphicTextures.end()) {
                        retiredTextures.append(texture->texture);
                    }
                    texture = root->graphicTextures.insert(resourceId, {uploaded, image.cacheKey()});
                }
                auto *node = root->graphicNodes.value(graphic.id);
                if (!node) {
                    node = new QSGSimpleTextureNode;
                    node->setOwnsTexture(false);
                    node->setFiltering(QSGTexture::Linear);
                    root->graphicNodes.insert(graphic.id, node);
                }
                if (node->texture() != texture->texture) {
                    node->setTexture(texture->texture);
                }
                if (node->rect() != rect) {
                    node->setRect(rect);
                }
                QSGNode *expected = previousNode ? previousNode->nextSibling() : root->graphicsLayer->firstChild();
                if (expected != node) {
                    if (node->parent()) {
                        root->graphicsLayer->removeChildNode(node);
                    }
                    if (previousNode) {
                        root->graphicsLayer->insertChildNodeAfter(node, previousNode);
                    } else {
                        root->graphicsLayer->prependChildNode(node);
                    }
                }
                previousNode = node;
                liveNodes.insert(graphic.id);
            }
            for (auto it = root->graphicNodes.begin(); it != root->graphicNodes.end();) {
                if (!liveNodes.contains(it.key())) {
                    root->graphicsLayer->removeChildNode(it.value());
                    delete it.value();
                    it = root->graphicNodes.erase(it);
                } else {
                    ++it;
                }
            }
            for (auto it = root->graphicTextures.begin(); it != root->graphicTextures.end();) {
                if (!liveTextures.contains(it.key())) {
                    delete it->texture;
                    it = root->graphicTextures.erase(it);
                } else {
                    ++it;
                }
            }
            qDeleteAll(retiredTextures);
            root->graphicsRevision = state.graphicsRevision;
            root->graphicSnapshotSequence = state.lastSnapshotSequence;
            root->graphicCellWidth = state.cellWidth;
            root->graphicCellHeight = state.cellHeight;
            root->graphicViewport = graphicViewport;
            root->graphicLiveRow = state.liveRow;
        }
    }

    const bool searchUnchanged = root->searchValid && root->searchHighlights == state.searchHighlights
        && root->searchMatchColor == state.searchMatchColor && root->searchCurrentColor == state.searchCurrentColor
        && qFuzzyCompare(root->searchCellWidth, state.cellWidth)
        && qFuzzyCompare(root->searchCellHeight, state.cellHeight);
    if (!searchUnchanged) {
        updateHighlightNode(root->searchLayer, root->searchMesh, state.searchHighlights, rowCount, state.cellWidth,
                            state.cellHeight, state.searchMatchColor, state.searchCurrentColor);
        root->searchValid = true;
        root->searchHighlights = state.searchHighlights;
        root->searchMatchColor = state.searchMatchColor;
        root->searchCurrentColor = state.searchCurrentColor;
        root->searchCellWidth = state.cellWidth;
        root->searchCellHeight = state.cellHeight;
    }

    const bool selectionUnchanged = root->selectionValid && root->selectionHighlights == state.selectionHighlights
        && root->selectionColor == state.selectionColor && qFuzzyCompare(root->selectionCellWidth, state.cellWidth)
        && qFuzzyCompare(root->selectionCellHeight, state.cellHeight);
    if (!selectionUnchanged) {
        updateHighlightNode(root->selectionLayer, root->selectionMesh, state.selectionHighlights, rowCount,
                            state.cellWidth, state.cellHeight, state.selectionColor, state.selectionColor);
        root->selectionValid = true;
        root->selectionHighlights = state.selectionHighlights;
        root->selectionColor = state.selectionColor;
        root->selectionCellWidth = state.cellWidth;
        root->selectionCellHeight = state.cellHeight;
    }

    QRectF desiredCursorRect;
    QColor desiredCursorColor = Qt::transparent;
    const std::optional<Cursor> visualCursor = state.visualCursor;
    if (state.showCursor && visualCursor) {
        const Cursor &cursor = *visualCursor;
        const qreal opacity = cursor.blink ? state.cursorOpacity : 1.0;
        if (opacity > kCursorVisibleOpacityThreshold) {
            QRectF rect(cursor.column * state.cellWidth, (state.liveRow + cursor.row) * state.cellHeight,
                        state.cellWidth, state.cellHeight);
            if (state.cursorShape == CursorShape::Underline) {
                const qreal height = std::max<qreal>(2.0, state.cellHeight * 0.12);
                rect.setY(rect.bottom() - height);
                rect.setHeight(height);
            } else if (state.cursorShape == CursorShape::Bar) {
                rect.setWidth(std::max<qreal>(2.0, state.cellWidth * 0.18));
            }
            desiredCursorRect = rect;
            desiredCursorColor = state.cursorColor;
            desiredCursorColor.setAlphaF(desiredCursorColor.alphaF() * opacity);
        }
    }
    if (root->cursorRect != desiredCursorRect) {
        root->cursorRect = desiredCursorRect;
        root->cursor->setRect(desiredCursorRect);
    }
    if (root->cursorColor != desiredCursorColor) {
        root->cursorColor = desiredCursorColor;
        root->cursor->setColor(desiredCursorColor);
    }

    const TerminalImeCompositionState &ime = *state.imeComposition;
    const TerminalImeAnchor &imeAnchor = ime.anchor();
    const bool showPreedit = state.paintPreedit && state.window && imeAnchor.isValid() && imeAnchor.cursor.row >= 0
        && imeAnchor.cursor.row < state.frame->rows;
    if (!showPreedit) {
        if (root->preeditActive) {
            clearChildren(root->preeditLayer);
            root->preeditLayouts.clear();
            root->preeditActive = false;
        }
        return root;
    }

    PreeditCacheKey preeditKey;
    preeditKey.preedit = ime.preedit();
    preeditKey.formats = ime.formats();
    preeditKey.cursorPosition = ime.cursorPosition();
    preeditKey.cursorVisible = ime.cursorVisible();
    preeditKey.imeCursorColor = ime.cursorColor();
    preeditKey.anchorRow = imeAnchor.cursor.row;
    preeditKey.anchorColumn = imeAnchor.cursor.column;
    preeditKey.liveRow = state.liveRow;
    preeditKey.frameColumns = state.frame->columns;
    preeditKey.cellWidth = state.cellWidth;
    preeditKey.cellHeight = state.cellHeight;
    preeditKey.baseline = state.baseline;
    preeditKey.devicePixelRatio = state.devicePixelRatio;
    preeditKey.itemWidth = state.itemWidth;
    preeditKey.foreground = state.foreground;
    preeditKey.background = state.background;
    preeditKey.cursorColor = state.cursorColor;
    preeditKey.font = state.preeditFont;

    if (root->preeditActive && root->preeditCache == preeditKey) {
        return root;
    }

    clearChildren(root->preeditLayer);
    root->preeditLayouts.clear();

    const Cursor &preeditCursor = imeAnchor.cursor;
    const qreal preeditDpr = std::max<qreal>(1.0, state.devicePixelRatio);
    // Keep layout and cache QFonts detached from GUI-thread preeditFont handles.
    const QFont preeditFont = TerminalFontSet::isolatedCopy(state.preeditFont);
    preeditKey.font = TerminalFontSet::isolatedCopy(state.preeditFont);
    const qreal viewportWidth = std::max<qreal>(1.0, std::min(state.itemWidth, state.frame->columns * state.cellWidth));

    auto layout = std::make_unique<QTextLayout>(ime.preedit(), preeditFont);
    QTextOption option;
    option.setWrapMode(QTextOption::NoWrap);
    layout->setTextOption(option);
    layout->setFormats(ime.layoutFormats());
    layout->beginLayout();
    QTextLine line = layout->createLine();
    qreal naturalTextWidth = 0.0;
    qreal metricsCursorX = 0.0;
    if (line.isValid()) {
        line.setLineWidth(std::numeric_limits<qreal>::max());
        line.setPosition(QPointF());
        naturalTextWidth = line.naturalTextWidth();
        metricsCursorX = line.cursorToX(ime.cursorPosition());
    }
    layout->endLayout();

    const PreeditPlacement placement = placePreeditFromMetrics(
        naturalTextWidth, metricsCursorX, preeditCursor.column * state.cellWidth, state.cellWidth, viewportWidth);
    const qreal textWidth = TerminalGlyphGeometry::snap(
        std::min(placement.textWidth, std::max<qreal>(0.0, viewportWidth - placement.originX)), preeditDpr);
    const qreal textHeight = state.cellHeight;
    const qreal originX = TerminalGlyphGeometry::snap(placement.originX, preeditDpr);
    const qreal originY = (state.liveRow + preeditCursor.row) * state.cellHeight;
    const qreal thickness = std::max<qreal>(1.0 / preeditDpr, textHeight * 0.08);

    QColor backdrop = state.background;
    if (backdrop.alpha() < 255) {
        backdrop = QColor(state.background.rgb());
        backdrop.setAlpha(255);
    }
    const QRectF preeditRect(originX, originY, textWidth, textHeight);
    root->preeditLayer->appendChildNode(new QSGSimpleRectNode(preeditRect, backdrop));

    QColor wash = state.cursorColor;
    wash.setAlpha(state.background.lightness() > 128 ? 36 : 56);
    root->preeditLayer->appendChildNode(new QSGSimpleRectNode(preeditRect, wash));

    if (line.isValid()) {
        for (const TerminalImeTextFormat &range : ime.formats()) {
            if (range.format.background().style() == Qt::NoBrush) {
                continue;
            }
            const qreal startX = line.cursorToX(range.start);
            const qreal endX = line.cursorToX(range.start + range.length);
            const qreal left = std::clamp(originX + std::min(startX, endX), qreal(0.0), viewportWidth);
            const qreal right = std::clamp(originX + std::max(startX, endX), qreal(0.0), viewportWidth);
            const QRectF formatRect(left, originY, std::max<qreal>(0.0, right - left), textHeight);
            if (!formatRect.isEmpty()) {
                root->preeditLayer->appendChildNode(
                    new QSGSimpleRectNode(formatRect, range.format.background().color()));
            }
        }
    }
    const qreal underlineY = originY + textHeight - std::max<qreal>(thickness, textHeight * 0.12);
    const QRectF underlineRect(originX, underlineY, textWidth, thickness);
    root->preeditLayer->appendChildNode(new QSGSimpleRectNode(underlineRect, state.cursorColor));

    if (line.isValid()) {
        QSGTextNode *textNode = state.window->createTextNode();
        textNode->setRenderType(QSGTextNode::QtRendering);
        textNode->setFiltering(QSGTexture::Linear);
        textNode->setColor(state.foreground);
        textNode->addTextLayout(QPointF(originX, originY + state.baseline - line.ascent()), layout.get());
        root->preeditLayer->appendChildNode(textNode);
        root->preeditLayouts.push_back(std::move(layout));
    }

    if (ime.cursorVisible()) {
        QColor caretColor = ime.cursorColor();
        if (!caretColor.isValid()) {
            caretColor = state.cursorColor;
        }
        const qreal caretWidth = std::max<qreal>(1.0 / preeditDpr, state.cellWidth * 0.12);
        root->preeditLayer->appendChildNode(
            new QSGSimpleRectNode(QRectF(placement.cursorX, originY, caretWidth, textHeight), caretColor));
    }
    root->preeditActive = true;
    root->preeditCache = std::move(preeditKey);
    return root;
}

} // namespace span::terminal
