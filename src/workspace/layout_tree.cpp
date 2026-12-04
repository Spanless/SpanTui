#include "workspace/layout_tree.h"

#include "workspace/workspace_constants.h"

#include <QStringList>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <optional>

namespace span::workspace::layout_tree {
namespace {

constexpr int kMinColumnWidth = 250;
constexpr int kMinTerminalWidth = 440;
constexpr int kMinEditorWidth = 320;
constexpr qreal kTileEdgeBand = 0.35;
constexpr qreal kSourceBottomStart = 0.52;
constexpr qreal kIslandEdgeBandPx = 56.0;
constexpr qreal kIslandTopEdgeBandPx = 10.0;
constexpr qreal kPullThresholdPx = 24.0;
constexpr qreal kMinPullPx = 8.0;
constexpr qreal kHalf = 0.5;
constexpr qreal kOvershootPx = 72.0;
constexpr qreal kHysteresisPx = 10.0;
constexpr qreal kEdgeEpsilon = 0.5;
constexpr qreal kWeightEpsilon = 1e-6;

struct Location {
    LayoutNode *parent = nullptr;
    int index = -1;
    LayoutNode *node = nullptr;
};

LayoutNode leaf(const QString &id)
{
    LayoutNode node;
    node.tileId = id;
    return node;
}

LayoutNode branch(Qt::Orientation axis, LayoutNode first, LayoutNode second)
{
    LayoutNode node;
    node.axis = axis;
    node.children.push_back(std::move(first));
    node.children.push_back(std::move(second));
    node.weights = {0.5, 0.5};
    return node;
}

Qt::Orientation slotAxis(int slot)
{
    return slot == DropLeft || slot == DropRight ? Qt::Horizontal : Qt::Vertical;
}

bool slotLeads(int slot)
{
    return slot == DropLeft || slot == DropUpper;
}

bool isEdgeSlot(int slot)
{
    return slot == DropUpper || slot == DropLower || slot == DropLeft || slot == DropRight;
}

qreal along(const QSizeF &size, Qt::Orientation axis)
{
    return axis == Qt::Horizontal ? size.width() : size.height();
}

QRectF slice(const QRectF &rect, Qt::Orientation axis, qreal from, qreal to)
{
    return axis == Qt::Horizontal ? QRectF(from, rect.top(), to - from, rect.height())
                                  : QRectF(rect.left(), from, rect.width(), to - from);
}

Location locate(LayoutNode &node, const QString &id, LayoutNode *parent = nullptr, int index = -1)
{
    if (node.tileId == id) {
        return {parent, index, &node};
    }
    for (int i = 0; i < int(node.children.size()); ++i) {
        const Location found = locate(node.children[i], id, &node, i);
        if (found.node) {
            return found;
        }
    }
    return {};
}

bool holds(const LayoutNode &node, const QString &id)
{
    return node.tileId == id
        || std::any_of(node.children.cbegin(), node.children.cend(),
                       [&id](const LayoutNode &child) { return holds(child, id); });
}

void collectLeaves(const LayoutNode &node, QStringList &out)
{
    if (node.isLeaf()) {
        out.append(node.tileId);
        return;
    }
    for (const LayoutNode &child : node.children) {
        collectLeaves(child, out);
    }
}

bool insertBeside(LayoutNode &root, const QString &targetId, int slot, const QString &id)
{
    const Location at = locate(root, targetId);
    if (!at.node || !isEdgeSlot(slot)) {
        return false;
    }
    const Qt::Orientation axis = slotAxis(slot);
    const bool lead = slotLeads(slot);
    if (at.parent && at.parent->axis == axis) {
        LayoutNode &parent = *at.parent;
        const qreal half = parent.weights[at.index] / 2.0;
        const int insertAt = lead ? at.index : at.index + 1;
        parent.weights[at.index] = half;
        parent.children.insert(parent.children.begin() + insertAt, leaf(id));
        parent.weights.insert(parent.weights.begin() + insertAt, half);
    } else {
        LayoutNode target = std::move(*at.node);
        *at.node = lead ? branch(axis, leaf(id), std::move(target)) : branch(axis, std::move(target), leaf(id));
    }
    normalize(root);
    return true;
}

void insertAtEdge(LayoutNode &root, int slot, const QString &id)
{
    if (root.isEmpty()) {
        root = leaf(id);
        return;
    }
    const Qt::Orientation axis = slotAxis(slot);
    const bool lead = slotLeads(slot);
    if (!root.isLeaf() && root.axis == axis) {
        const qreal share = 1.0 / qreal(root.children.size() + 1);
        for (qreal &weight : root.weights) {
            weight *= 1.0 - share;
        }
        root.children.insert(lead ? root.children.begin() : root.children.end(), leaf(id));
        root.weights.insert(lead ? root.weights.begin() : root.weights.end(), share);
    } else {
        LayoutNode previous = std::move(root);
        root = lead ? branch(axis, leaf(id), std::move(previous)) : branch(axis, std::move(previous), leaf(id));
    }
    normalize(root);
}

std::vector<qreal> distribute(const std::vector<qreal> &weights, const std::vector<qreal> &mins, qreal extent)
{
    const size_t count = weights.size();
    std::vector<qreal> sizes(count, 0.0);
    if (count == 0) {
        return sizes;
    }
    const qreal minSum = std::accumulate(mins.cbegin(), mins.cend(), 0.0);
    if (minSum >= extent) {
        for (size_t i = 0; i < count; ++i) {
            sizes[i] = minSum > 0.0 ? extent * mins[i] / minSum : extent / qreal(count);
        }
        return sizes;
    }
    std::vector<bool> pinned(count, false);
    for (;;) {
        qreal freeExtent = extent;
        qreal freeWeight = 0.0;
        for (size_t i = 0; i < count; ++i) {
            if (pinned[i]) {
                freeExtent -= mins[i];
            } else {
                freeWeight += weights[i];
            }
        }
        bool pinnedMore = false;
        for (size_t i = 0; i < count && freeWeight > 0.0; ++i) {
            if (!pinned[i] && weights[i] / freeWeight * freeExtent < mins[i] - kWeightEpsilon) {
                pinned[i] = true;
                pinnedMore = true;
            }
        }
        if (!pinnedMore) {
            for (size_t i = 0; i < count; ++i) {
                sizes[i] = pinned[i] || freeWeight <= 0.0 ? mins[i] : weights[i] / freeWeight * freeExtent;
            }
            return sizes;
        }
    }
}

std::vector<qreal> boundaries(const LayoutNode &node, const QRectF &rect, const MinSizes &mins)
{
    const bool horizontal = node.axis == Qt::Horizontal;
    const qreal start = horizontal ? rect.left() : rect.top();
    const qreal extent = horizontal ? rect.width() : rect.height();
    std::vector<qreal> childMins;
    childMins.reserve(node.children.size());
    for (const LayoutNode &child : node.children) {
        childMins.push_back(along(minSize(child, mins), node.axis));
    }
    const std::vector<qreal> sizes = distribute(node.weights, childMins, extent);
    std::vector<qreal> edges{start};
    qreal cursor = start;
    for (size_t i = 0; i + 1 < sizes.size(); ++i) {
        cursor += sizes[i];
        edges.push_back(std::clamp(std::round(cursor), edges.back(), start + extent));
    }
    edges.push_back(start + extent);
    return edges;
}

void layoutInto(const LayoutNode &node, const QRectF &rect, const MinSizes &mins, const QString &path, Frame &frame)
{
    if (node.isLeaf()) {
        frame.cells.insert(node.tileId, rect);
        return;
    }
    if (node.children.empty()) {
        return;
    }
    const std::vector<qreal> edges = boundaries(node, rect, mins);
    for (int i = 0; i < int(node.children.size()); ++i) {
        const QString childPath = path.isEmpty() ? QString::number(i) : path + QLatin1Char('.') + QString::number(i);
        layoutInto(node.children[i], slice(rect, node.axis, edges[i], edges[i + 1]), mins, childPath, frame);
        if (i == 0) {
            continue;
        }
        Seam seam;
        seam.path = path;
        seam.index = i;
        seam.axis = node.axis;
        seam.position = edges[i];
        seam.minPosition = edges[i - 1] + along(minSize(node.children[i - 1], mins), node.axis);
        seam.maxPosition = edges[i + 1] - along(minSize(node.children[i], mins), node.axis);
        if (seam.minPosition > seam.maxPosition) {
            seam.minPosition = seam.position;
            seam.maxPosition = seam.position;
        }
        seam.line = node.axis == Qt::Horizontal ? QRectF(edges[i], rect.top(), 0.0, rect.height())
                                                : QRectF(rect.left(), edges[i], rect.width(), 0.0);
        frame.seams.append(seam);
    }
}

struct Pick {
    QString target;
    int slot = -1;
    bool overSource = false;
    bool originGuarded = false;

    bool ok() const { return slot > 0; }
};

struct Edge {
    int slot;
    qreal distance;
};

std::optional<Qt::Orientation> parentAxisOf(const LayoutNode &node, const QString &id)
{
    for (const LayoutNode &child : node.children) {
        if (child.tileId == id) {
            return node.axis;
        }
        if (const auto axis = parentAxisOf(child, id)) {
            return axis;
        }
    }
    return std::nullopt;
}

QString tileAt(const Frame &frame, const QPointF &inside, QRectF *outCell = nullptr)
{
    for (auto it = frame.cells.cbegin(); it != frame.cells.cend(); ++it) {
        const QRectF &rect = it.value();
        if (inside.x() >= rect.left() && inside.x() < rect.right() && inside.y() >= rect.top()
            && inside.y() < rect.bottom()) {
            if (outCell) {
                *outCell = rect;
            }
            return it.key();
        }
    }
    return {};
}

class DropResolver {
public:
    DropResolver(const LayoutNode &root, const MinSizes &mins, const QString &moving, const QRectF &area,
                 const std::optional<QPointF> &origin, bool guardOriginBand)
        : m_root(root),
          m_moving(moving),
          m_area(area),
          m_frame(layoutFrame(root, area, mins)),
          m_sourceParentAxis(parentAxisOf(root, moving)),
          m_origin(origin),
          m_guardOriginBand(guardOriginBand && origin.has_value())
    {
        m_remainder = root;
        removeTile(m_remainder, moving);
        if (!m_remainder.isEmpty()) {
            m_remainderFrame = layoutFrame(m_remainder, area, mins);
        }
    }

    const LayoutNode *result(const QString &target, int slot)
    {
        const QString key = target + QLatin1Char('#') + QString::number(slot);
        auto it = m_results.find(key);
        if (it == m_results.end()) {
            LayoutNode next = m_root;
            std::optional<LayoutNode> outcome;
            if (applyDrop(next, m_moving, target, slot)) {
                outcome = std::move(next);
            }
            it = m_results.insert(key, std::move(outcome));
        }
        return it->has_value() ? &it->value() : nullptr;
    }

    Pick pick(const QPointF &pos)
    {
        const qreal width = m_area.width();
        const qreal height = m_area.height();
        const QPointF p = pos - m_area.topLeft();
        if (!std::isfinite(p.x()) || !std::isfinite(p.y()) || width <= 0.0 || height <= 0.0 || p.x() < -kOvershootPx
            || p.x() > width + kOvershootPx || p.y() < -kOvershootPx || p.y() > height + kOvershootPx) {
            return {};
        }
        const QPointF inside(m_area.left() + std::clamp(p.x(), 0.0, width - kEdgeEpsilon),
                             m_area.top() + std::clamp(p.y(), 0.0, height - kEdgeEpsilon));
        QRectF cell;
        const QString target = tileAt(m_frame, inside, &cell);
        const bool onSource = target == m_moving;
        const bool overshot = p.x() < 0.0 || p.x() > width || p.y() < 0.0 || p.y() > height;
        bool suppressed = false;

        // Top edge belongs to pane headers; require overshoot or an explicit upward pull into the top rim.
        const qreal topDistance = p.y() < 0.0
            ? p.y()
            : (p.y() < kIslandTopEdgeBandPx && pulledUpToTop(pos) ? p.y() : std::numeric_limits<qreal>::infinity());
        std::array<Edge, 4> island{
            {{DropLeft, p.x()}, {DropRight, width - p.x()}, {DropLower, height - p.y()}, {DropUpper, topDistance}}};
        std::sort(island.begin(), island.end(), [](const Edge &a, const Edge &b) { return a.distance < b.distance; });
        for (const Edge &edge : island) {
            if (edge.distance >= kIslandEdgeBandPx) {
                break;
            }
            if (!result(QString(), edge.slot)) {
                continue;
            }
            if (onSource && !overshot && m_guardOriginBand && !pulledToward(edge.slot, pos, cell)) {
                suppressed = true;
                continue;
            }
            return {QString(), edge.slot, false, false};
        }
        if (target.isEmpty() || cell.isEmpty()) {
            return {};
        }
        const qreal u = (inside.x() - cell.left()) / cell.width();
        const qreal v = (inside.y() - cell.top()) / cell.height();
        if (onSource) {
            if (m_remainder.isEmpty()) {
                return {QString(), -1, true, false};
            }
            const int edges = edgesOf(cell, m_area);
            const qreal bottomBand = 1.0 - kSourceBottomStart;
            std::array<Edge, 3> sourceEdges{{{DropLeft, u / kTileEdgeBand},
                                             {DropRight, (1.0 - u) / kTileEdgeBand},
                                             {DropLower, (1.0 - v) / bottomBand}}};
            std::sort(sourceEdges.begin(), sourceEdges.end(),
                      [](const Edge &a, const Edge &b) { return a.distance < b.distance; });
            for (const Edge &edge : sourceEdges) {
                if (edge.distance >= 1.0) {
                    break;
                }
                const bool touchesIsland = (edge.slot == DropLeft && (edges & EdgeLeft))
                    || (edge.slot == DropRight && (edges & EdgeRight))
                    || (edge.slot == DropLower && (edges & EdgeBottom));
                const bool perpendicular = m_sourceParentAxis.has_value() && slotAxis(edge.slot) != *m_sourceParentAxis;
                if (!touchesIsland && !perpendicular) {
                    continue;
                }
                QString dropTarget;
                bool valid = touchesIsland && result(QString(), edge.slot);
                if (!valid) {
                    dropTarget = tileAt(m_remainderFrame, inside);
                    valid = !dropTarget.isEmpty() && result(dropTarget, edge.slot);
                }
                if (!valid) {
                    continue;
                }
                if (!overshot && m_guardOriginBand && !pulledToward(edge.slot, pos, cell)) {
                    suppressed = true;
                    continue;
                }
                return {dropTarget, edge.slot, false, false};
            }
            return {QString(), -1, true, suppressed};
        }
        std::array<Edge, 4> local{{{DropLeft, u}, {DropRight, 1.0 - u}, {DropUpper, v}, {DropLower, 1.0 - v}}};
        std::sort(local.begin(), local.end(), [](const Edge &a, const Edge &b) { return a.distance < b.distance; });
        for (const Edge &edge : local) {
            if (edge.distance < kTileEdgeBand && result(target, edge.slot)) {
                return {target, edge.slot, false, false};
            }
        }
        return result(target, DropSwap) ? Pick{target, DropSwap, false, false} : Pick{};
    }

private:
    bool pulledToward(int slot, const QPointF &pos, const QRectF &cell) const
    {
        if (!m_origin.has_value()) {
            return true;
        }
        const auto required = [](qreal room) { return std::min(kPullThresholdPx, std::max(kMinPullPx, room * kHalf)); };
        switch (slot) {
        case DropLeft: return pos.x() <= m_origin->x() - required(m_origin->x() - cell.left());
        case DropRight: return pos.x() >= m_origin->x() + required(cell.right() - m_origin->x());
        case DropLower: return pos.y() >= m_origin->y() + required(cell.bottom() - m_origin->y());
        case DropUpper: return pos.y() <= m_origin->y() - required(m_origin->y() - cell.top());
        default: return true;
        }
    }

    bool pulledUpToTop(const QPointF &pos) const
    {
        return m_origin.has_value() && pos.y() <= m_origin->y() - kPullThresholdPx * kHalf;
    }

    const LayoutNode &m_root;
    QString m_moving;
    QRectF m_area;
    Frame m_frame;
    LayoutNode m_remainder;
    Frame m_remainderFrame;
    std::optional<Qt::Orientation> m_sourceParentAxis;
    std::optional<QPointF> m_origin;
    bool m_guardOriginBand = false;
    QHash<QString, std::optional<LayoutNode>> m_results;
};

}

bool isProjectBoundKind(const QString &kind)
{
    return kind == QLatin1String("terminal") || kind == QLatin1String("editor");
}

QSizeF minSizeForKind(const QString &kind)
{
    const int width = kind == QLatin1String("terminal") ? kMinTerminalWidth
        : kind == QLatin1String("editor")               ? kMinEditorWidth
                                                        : kMinColumnWidth;
    return QSizeF(width, kMinRowHeight);
}

QStringList leafIds(const LayoutNode &root)
{
    QStringList ids;
    collectLeaves(root, ids);
    return ids;
}

bool containsTile(const LayoutNode &root, const QString &id)
{
    return !id.isEmpty() && holds(root, id);
}

bool removeTile(LayoutNode &root, const QString &id)
{
    const Location at = id.isEmpty() ? Location() : locate(root, id);
    if (!at.node) {
        return false;
    }
    at.node->tileId.clear();
    normalize(root);
    return true;
}

void placeNewTile(LayoutNode &root, const QString &id)
{
    if (root.isEmpty()) {
        root = leaf(id);
        return;
    }
    if (root.isLeaf()) {
        const QString only = root.tileId;
        insertBeside(root, only, DropLower, id);
        return;
    }
    if (root.axis == Qt::Horizontal) {
        for (const LayoutNode &column : root.children) {
            if (column.isLeaf()) {
                const QString target = column.tileId;
                insertBeside(root, target, DropLower, id);
                return;
            }
        }
    }
    insertAtEdge(root, DropRight, id);
}

void normalize(LayoutNode &node)
{
    if (node.isLeaf()) {
        node.children.clear();
        node.weights.clear();
        return;
    }
    node.weights.resize(node.children.size(), 0.0);
    std::vector<LayoutNode> flat;
    std::vector<qreal> flatWeights;
    for (size_t i = 0; i < node.children.size(); ++i) {
        LayoutNode &child = node.children[i];
        normalize(child);
        if (child.isEmpty()) {
            continue;
        }
        const qreal weight = std::isfinite(node.weights[i]) && node.weights[i] > 0.0 ? node.weights[i] : 1.0;
        if (!child.isLeaf() && child.axis == node.axis) {
            for (size_t j = 0; j < child.children.size(); ++j) {
                flat.push_back(std::move(child.children[j]));
                flatWeights.push_back(weight * child.weights[j]);
            }
        } else {
            flat.push_back(std::move(child));
            flatWeights.push_back(weight);
        }
    }
    if (flat.size() <= 1) {
        LayoutNode only = flat.empty() ? LayoutNode() : std::move(flat.front());
        node = std::move(only);
        return;
    }
    const qreal sum = std::accumulate(flatWeights.cbegin(), flatWeights.cend(), 0.0);
    for (qreal &weight : flatWeights) {
        weight /= sum;
    }
    node.children = std::move(flat);
    node.weights = std::move(flatWeights);
}

bool sameShape(const LayoutNode &a, const LayoutNode &b)
{
    if (a.tileId != b.tileId || a.children.size() != b.children.size()) {
        return false;
    }
    if (a.children.empty()) {
        return true;
    }
    if (a.axis != b.axis) {
        return false;
    }
    for (size_t i = 0; i < a.children.size(); ++i) {
        if (!sameShape(a.children[i], b.children[i])) {
            return false;
        }
    }
    return true;
}

bool applyDrop(LayoutNode &root, const QString &movingId, const QString &targetId, int slot)
{
    if (movingId.isEmpty() || movingId == targetId || !containsTile(root, movingId)
        || (!targetId.isEmpty() && !containsTile(root, targetId))) {
        return false;
    }
    LayoutNode next = root;
    if (slot == DropSwap) {
        if (targetId.isEmpty()) {
            return false;
        }
        std::swap(locate(next, movingId).node->tileId, locate(next, targetId).node->tileId);
    } else if (isEdgeSlot(slot)) {
        removeTile(next, movingId);
        if (targetId.isEmpty()) {
            insertAtEdge(next, slot, movingId);
        } else if (!insertBeside(next, targetId, slot, movingId)) {
            return false;
        }
    } else {
        return false;
    }
    if (sameShape(next, root)) {
        return false;
    }
    root = std::move(next);
    return true;
}

QSizeF minSize(const LayoutNode &node, const MinSizes &mins)
{
    if (node.isLeaf()) {
        return mins.value(node.tileId, QSizeF(kMinColumnWidth, kMinRowHeight));
    }
    QSizeF total(0.0, 0.0);
    for (const LayoutNode &child : node.children) {
        const QSizeF size = minSize(child, mins);
        total = node.axis == Qt::Horizontal
            ? QSizeF(total.width() + size.width(), std::max(total.height(), size.height()))
            : QSizeF(std::max(total.width(), size.width()), total.height() + size.height());
    }
    return total;
}

Frame layoutFrame(const LayoutNode &root, const QRectF &area, const MinSizes &mins)
{
    Frame frame;
    if (area.width() > 0.0 && area.height() > 0.0) {
        layoutInto(root, area, mins, QString(), frame);
    }
    return frame;
}

int edgesOf(const QRectF &cell, const QRectF &area)
{
    int edges = 0;
    edges |= std::abs(cell.top() - area.top()) <= kEdgeEpsilon ? EdgeTop : 0;
    edges |= std::abs(cell.left() - area.left()) <= kEdgeEpsilon ? EdgeLeft : 0;
    edges |= std::abs(cell.right() - area.right()) <= kEdgeEpsilon ? EdgeRight : 0;
    edges |= std::abs(cell.bottom() - area.bottom()) <= kEdgeEpsilon ? EdgeBottom : 0;
    return edges;
}

bool moveSeam(LayoutNode &root, const QString &path, int index, qreal position, const QRectF &area,
              const MinSizes &mins)
{
    LayoutNode *node = &root;
    QRectF rect = area;
    const QStringList steps = path.isEmpty() ? QStringList() : path.split(QLatin1Char('.'));
    for (const QString &step : steps) {
        bool ok = false;
        const int i = step.toInt(&ok);
        if (!ok || node->isLeaf() || i < 0 || i >= int(node->children.size())) {
            return false;
        }
        const std::vector<qreal> edges = boundaries(*node, rect, mins);
        rect = slice(rect, node->axis, edges[i], edges[i + 1]);
        node = &node->children[i];
    }
    if (node->isLeaf() || index <= 0 || index >= int(node->children.size()) || !std::isfinite(position)) {
        return false;
    }
    std::vector<qreal> edges = boundaries(*node, rect, mins);
    const qreal low = edges[index - 1] + along(minSize(node->children[index - 1], mins), node->axis);
    const qreal high = edges[index + 1] - along(minSize(node->children[index], mins), node->axis);
    const qreal extent = edges.back() - edges.front();
    if (low > high || extent <= 0.0) {
        return false;
    }
    const qreal snapped = std::clamp(std::round(position), low, high);
    if (std::abs(snapped - edges[index]) < kEdgeEpsilon) {
        return false;
    }
    edges[index] = snapped;
    for (size_t i = 0; i < node->weights.size(); ++i) {
        node->weights[i] = (edges[i + 1] - edges[i]) / extent;
    }
    return true;
}

DropZone resolveDrop(const LayoutNode &root, const MinSizes &mins, const QString &movingId, const QPointF &pos,
                     const QRectF &area, const AreaFor &areaFor, const QString &prevTargetId, int prevSlot,
                     const std::optional<QPointF> &origin, bool guardOriginBand)
{
    DropZone zone;
    if (!containsTile(root, movingId)) {
        return zone;
    }
    DropResolver resolver(root, mins, movingId, area, origin, guardOriginBand);
    const Pick direct = resolver.pick(pos);
    Pick chosen;
    if (prevSlot > 0 && resolver.result(prevTargetId, prevSlot)) {
        const QPointF nudges[] = {
            {0.0, 0.0}, {kHysteresisPx, 0.0}, {-kHysteresisPx, 0.0}, {0.0, kHysteresisPx}, {0.0, -kHysteresisPx}};
        for (const QPointF &nudge : nudges) {
            const Pick held = resolver.pick(pos + nudge);
            if (held.ok() && held.target == prevTargetId && held.slot == prevSlot) {
                chosen = held;
                break;
            }
        }
    }
    if (!chosen.ok()) {
        chosen = direct;
    }
    zone.overSource = !chosen.ok() && direct.overSource;
    zone.originGuarded = !chosen.ok() && direct.originGuarded;
    const LayoutNode *next = chosen.ok() ? resolver.result(chosen.target, chosen.slot) : nullptr;
    if (!next) {
        return zone;
    }
    const QRectF nextArea = areaFor ? areaFor(*next) : area;
    const QRectF landing = layoutFrame(*next, nextArea, mins).cells.value(movingId);
    if (landing.isEmpty()) {
        return zone;
    }
    zone.ok = true;
    zone.slot = chosen.slot;
    zone.targetTileId = chosen.target;
    zone.rect = landing;
    return zone;
}

}
