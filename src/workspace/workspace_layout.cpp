#include "workspace/workspace_layout.h"

#include <algorithm>
#include <cmath>

namespace span {
namespace workspace {
namespace {

const QString kZoneLeft = QStringLiteral("left");
const QString kZoneCenter = QStringLiteral("center");
const QString kZoneRight = QStringLiteral("right");
const QString kProjectsKind = QStringLiteral("projects");

}

WorkspaceLayout::WorkspaceLayout(QObject *parent)
    : QAbstractListModel(parent)
{
    connect(this, &WorkspaceLayout::geometryChanged, this, &WorkspaceLayout::syncSides);
    resetToDefault();
}

int WorkspaceLayout::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid()) {
        return 0;
    }
    return m_tiles.size();
}

QVariant WorkspaceLayout::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_tiles.size()) {
        return {};
    }
    const Tile &tile = m_tiles.at(index.row());
    switch (role) {
    case IdRole:
        return tile.id;
    case KindRole:
        return tile.kind;
    case ZoneRole:
        return tile.inCenter() ? kZoneCenter : kZoneLeft;
    case CellRole: return m_cells.value(tile.id);
    case EdgesRole:
        return tile.inCenter() ? layout_tree::edgesOf(m_cells.value(tile.id), centerArea())
                               : int(EdgeTop | EdgeLeft | EdgeBottom);
    case SessionIdRole:
        return tile.sessionId;
    case ProjectPathRole:
        return tile.projectPath;
    default:
        return {};
    }
}

QHash<int, QByteArray> WorkspaceLayout::roleNames() const
{
    return {
        {IdRole, "id"},
        {KindRole, "kind"},
        {ZoneRole, "zone"},
        {CellRole, "cell"},
        {EdgesRole, "edges"},
        {SessionIdRole, "sessionId"},
        {ProjectPathRole, "projectPath"},
    };
}

int WorkspaceLayout::leftWidth() const
{
    return sideWidths(centerMinWidth(), m_leftFloating, m_rightFloating).left;
}

int WorkspaceLayout::rightWidth() const
{
    return sideWidths(centerMinWidth(), m_leftFloating, m_rightFloating).right;
}

bool WorkspaceLayout::leftShown() const
{
    return m_leftFloating ? m_leftOverlayOpen : leftWidth() > 0;
}

bool WorkspaceLayout::rightShown() const
{
    return m_rightFloating ? m_rightOverlayOpen : !m_rightCollapsed;
}

QRectF WorkspaceLayout::centerArea() const
{
    return QRectF(0.0, 0.0, centerPixelWidth(), m_centerHeight);
}

QString WorkspaceLayout::showProjectsTile()
{
    for (const Tile &tile : m_tiles) {
        if (!tile.inCenter()) {
            setFocused(tile.id);
            return tile.id;
        }
    }
    Tile tile;
    tile.id = allocateId();
    tile.kind = kProjectsKind;
    return insertNewTile(tile);
}

QString WorkspaceLayout::addProjectTile(const QString &kind,
                                        const QString &projectPath)
{
    if (!layout_tree::isProjectBoundKind(kind) || projectPath.trimmed().isEmpty()) {
        return {};
    }
    Tile tile;
    tile.id = allocateId();
    tile.kind = kind;
    tile.projectPath = projectPath;
    return insertNewTile(tile);
}

bool WorkspaceLayout::applyCenterDrop(const QString &id, const QString &targetTileId, int slot)
{
    if (!layout_tree::applyDrop(m_center, id, targetTileId, slot)) {
        return false;
    }
    refreshCenter();
    notifyTilesChanged();
    emit geometryChanged();
    setFocused(id);
    return true;
}

QVariantMap WorkspaceLayout::resolveCenterDrop(const QString &id, qreal x, qreal y, const QString &prevTargetTileId,
                                               int prevSlot, qreal originX, qreal originY, bool guardOriginBand) const
{
    const layout_tree::MinSizes mins = centerMinSizes();
    const qreal left = leftWidth();
    const auto areaFor = [this, left, &mins](const LayoutNode &tree) {
        return centerAreaFor(tree, mins).translated(-left, 0.0);
    };
    const std::optional<QPointF> origin = std::isfinite(originX) && std::isfinite(originY)
        ? std::optional<QPointF>(QPointF(originX, originY))
        : std::nullopt;
    const layout_tree::DropZone zone = layout_tree::resolveDrop(
        m_center, mins, id, QPointF(x, y), centerArea(), areaFor, prevTargetTileId, prevSlot, origin, guardOriginBand);
    return {
        {QStringLiteral("ok"), zone.ok},
        {QStringLiteral("overSource"), zone.overSource},
        {QStringLiteral("originGuarded"), zone.originGuarded},
        {QStringLiteral("slot"), zone.slot},
        {QStringLiteral("targetTileId"), zone.targetTileId},
        {QStringLiteral("x"), zone.rect.x()},
        {QStringLiteral("y"), zone.rect.y()},
        {QStringLiteral("width"), zone.rect.width()},
        {QStringLiteral("height"), zone.rect.height()},
    };
}

bool WorkspaceLayout::closeTile(const QString &id)
{
    const int row = indexOfId(id);
    if (row < 0) {
        return false;
    }
    beginRemoveRows(QModelIndex(), row, row);
    m_tiles.removeAt(row);
    endRemoveRows();
    layout_tree::removeTile(m_center, id);
    if (m_focusedTileId == id) {
        setFocused(m_tiles.isEmpty() ? QString() : m_tiles.constLast().id);
    }
    refreshCenter();
    notifyTilesChanged();
    emit geometryChanged();
    return true;
}

bool WorkspaceLayout::setLeftWidth(int px, int windowInnerWidth)
{
    return setSideWidth(px, windowInnerWidth, m_leftWidthStored, m_leftCollapsed, kMinLeftWidth, rightWidth());
}

bool WorkspaceLayout::setRightWidth(int px, int windowInnerWidth)
{
    return setSideWidth(px, windowInnerWidth, m_rightWidthStored, m_rightCollapsed, kMinRightWidth, leftWidth());
}

int WorkspaceLayout::clampedSideWidth(const QString &zone, int px, int windowInnerWidth) const
{
    const bool left = zone == kZoneLeft;
    if (!left && zone != kZoneRight) {
        return 0;
    }
    const int window = windowInnerWidth > 0 ? windowInnerWidth : m_windowInnerWidth;
    const int minWidth = left ? kMinLeftWidth : kMinRightWidth;
    const int other = left ? rightWidth() : leftWidth();
    const int maxWidth = std::max(minWidth, window - other - centerMinWidth());
    return std::clamp(px, kSideCollapseWidth, maxWidth);
}

int WorkspaceLayout::sideMaxWidth(int otherWidth) const
{
    return m_windowInnerWidth - otherWidth - centerMinWidth();
}

bool WorkspaceLayout::setSideWidth(int px, int windowInnerWidth, int &stored, bool &collapsed,
                                   int minWidth, int otherWidth)
{
    bool changed = false;
    if (windowInnerWidth > 0 && m_windowInnerWidth != windowInnerWidth) {
        m_windowInnerWidth = windowInnerWidth;
        changed = true;
    }
    if (px < kSideCollapseWidth) {
        if (!collapsed) {
            collapsed = true;
            changed = true;
        }
    } else {
        const int maxWidth = std::max(minWidth, sideMaxWidth(otherWidth));
        const int clamped = std::clamp(px, minWidth, maxWidth);
        if (stored != clamped || collapsed) {
            stored = clamped;
            collapsed = false;
            changed = true;
        }
    }
    refreshCenter();
    if (changed || sideState() != m_announcedSides) {
        emit geometryChanged();
        commitOrDeferGeometry();
    }
    return true;
}

bool WorkspaceLayout::setSideCollapsed(const QString &zone, bool collapsed)
{
    bool *target = zone == kZoneLeft ? &m_leftCollapsed
                 : zone == kZoneRight ? &m_rightCollapsed
                                      : nullptr;
    if (!target) {
        return false;
    }
    if (*target == collapsed) {
        return true;
    }
    *target = collapsed;
    refreshCenter();
    emit geometryChanged();
    commitOrDeferGeometry();
    return true;
}

bool WorkspaceLayout::sideShown(const QString &zone) const
{
    return zone == kZoneLeft ? leftShown() : zone == kZoneRight && rightShown();
}

bool WorkspaceLayout::setSideShown(const QString &zone, bool shown)
{
    const bool left = zone == kZoneLeft;
    if (!left && zone != kZoneRight) {
        return false;
    }
    const bool &floating = left ? m_leftFloating : m_rightFloating;
    if (!floating) {
        setSideCollapsed(zone, !shown);
    }
    if (floating) {
        bool &overlay = left ? m_leftOverlayOpen : m_rightOverlayOpen;
        bool &other = left ? m_rightOverlayOpen : m_leftOverlayOpen;
        overlay = shown;
        if (shown) {
            other = false;
        }
        syncSides();
    }
    return true;
}

void WorkspaceLayout::closeOverlays()
{
    m_leftOverlayOpen = false;
    m_rightOverlayOpen = false;
    syncSides();
}

bool WorkspaceLayout::setRightPage(const QString &page)
{
    if (!isLegalRightPage(page)) {
        return false;
    }
    if (m_rightPage == page) {
        return true;
    }
    m_rightPage = page;
    emit rightPageChanged();
    commitOrDeferGeometry();
    return true;
}

bool WorkspaceLayout::setCenterSeam(const QString &path, int index, qreal position)
{
    if (!layout_tree::moveSeam(m_center, path, index, position, centerArea(), centerMinSizes())) {
        return false;
    }
    refreshCenter();
    emit geometryChanged();
    commitOrDeferGeometry();
    return true;
}

void WorkspaceLayout::beginViewportTransaction()
{
    m_viewportTransactionActive = true;
}

void WorkspaceLayout::commitOrDeferGeometry()
{
    captureCommittedGeometry();
    if (m_viewportTransactionActive) {
        m_viewportCommitPending = true;
        return;
    }
    emit layoutCommitted();
}

LayoutGeometry WorkspaceLayout::currentGeometry() const
{
    return {m_center, m_leftWidthStored, m_leftCollapsed, m_rightWidthStored, m_rightCollapsed, m_rightPage};
}

void WorkspaceLayout::captureCommittedGeometry()
{
    m_committed = currentGeometry();
}

bool WorkspaceLayout::previewViewport(int width, int height)
{
    if (width <= 0 || height < kMinRowHeight) {
        return false;
    }
    beginViewportTransaction();
    bool changed = false;
    if (m_windowInnerWidth != width) {
        m_windowInnerWidth = width;
        changed = true;
    }
    if (m_centerHeight != height) {
        m_centerHeight = height;
        changed = true;
    }
    refreshCenter();
    changed = changed || sideState() != m_announcedSides;
    if (changed) {
        emit geometryChanged();
    }
    return true;
}

void WorkspaceLayout::commitViewport()
{
    m_viewportTransactionActive = false;
    if (m_viewportCommitPending) {
        m_viewportCommitPending = false;
        captureCommittedGeometry();
        emit layoutCommitted();
    }
}

QString WorkspaceLayout::toJson() const
{
    return layoutToJson({m_tiles, m_viewportTransactionActive ? m_committed : currentGeometry(), m_focusedTileId});
}

bool WorkspaceLayout::restoreFromJson(const QString &json)
{
    LayoutSnapshot stored;
    switch (layoutFromJson(json, &stored)) {
    case LayoutParse::Invalid: return false;
    case LayoutParse::UseDefault: resetToDefault(); return true;
    case LayoutParse::Restored: break;
    }

    beginResetModel();
    m_tiles = stored.tiles;
    m_center = stored.geometry.center;
    m_leftWidthStored = std::max(kMinLeftWidth, stored.geometry.leftWidthStored);
    m_leftCollapsed = stored.geometry.leftCollapsed;
    m_rightWidthStored = std::max(kMinRightWidth, stored.geometry.rightWidthStored);
    m_rightCollapsed = stored.geometry.rightCollapsed;
    m_rightPage = isLegalRightPage(stored.geometry.rightPage) ? stored.geometry.rightPage : QStringLiteral("files");
    m_nextId = 1;
    for (const Tile &tile : m_tiles) {
        rememberId(tile.id);
    }
    if (indexOfId(stored.focusedTileId) >= 0)
        m_focusedTileId = stored.focusedTileId;
    else
        m_focusedTileId = m_tiles.isEmpty() ? QString() : m_tiles.constFirst().id;
    m_viewportTransactionActive = false;
    m_viewportCommitPending = false;
    const CenterDelta delta = relayoutCenter();
    captureCommittedGeometry();
    endResetModel();
    if (delta.seams) {
        emit centerSeamsChanged();
    }
    ++m_tilesRevision;
    emit tilesChanged();
    emit geometryChanged();
    emit rightPageChanged();
    emit focusedTileIdChanged();
    return true;
}

void WorkspaceLayout::focusTile(const QString &id)
{
    if (indexOfId(id) < 0) {
        return;
    }
    setFocused(id);
}

bool WorkspaceLayout::setTileSessionId(const QString &id, const QString &sessionId)
{
    const int row = indexOfId(id);
    if (row < 0) {
        return false;
    }
    for (const Tile &tile : m_tiles) {
        if (tile.id != id && !sessionId.isEmpty()
            && tile.sessionId == sessionId) {
            return false;
        }
    }
    if (m_tiles.at(row).sessionId == sessionId) {
        return true;
    }
    m_tiles[row].sessionId = sessionId;
    const QModelIndex idx = index(row, 0);
    emit dataChanged(idx, idx, {SessionIdRole});
    notifyTilesChanged();
    return true;
}

QString WorkspaceLayout::tileIdForSession(const QString &sessionId) const
{
    for (const Tile &tile : m_tiles) {
        if (tile.kind == QLatin1String("terminal")
            && tile.sessionId == sessionId) {
            return tile.id;
        }
    }
    return {};
}

QString WorkspaceLayout::tileIdForKindAndProject(
    const QString &kind, const QString &projectPath) const
{
    for (const Tile &tile : m_tiles) {
        if (tile.kind == kind && tile.projectPath == projectPath) {
            return tile.id;
        }
    }
    return {};
}

int WorkspaceLayout::tileCountForProject(const QString &projectPath) const
{
    return int(std::count_if(m_tiles.cbegin(), m_tiles.cend(), [&projectPath](const Tile &tile) {
        return tile.projectPath == projectPath;
    }));
}

bool WorkspaceLayout::reconcileReferences(const QStringList &scopes, const QHash<QString, QString> &sessionScopes)
{
    bool changed = false;
    for (int i = m_tiles.size() - 1; i >= 0; --i) {
        const Tile &tile = m_tiles.at(i);
        const bool missingProject = layout_tree::isProjectBoundKind(tile.kind) && !scopes.contains(tile.projectPath);
        const auto sessionScope = sessionScopes.constFind(tile.sessionId);
        const bool missingSession = tile.kind == QLatin1String("terminal")
            && (sessionScope == sessionScopes.constEnd() || *sessionScope != tile.projectPath);
        if (!missingProject && !missingSession) {
            continue;
        }
        const QString removedId = tile.id;
        beginRemoveRows(QModelIndex(), i, i);
        m_tiles.removeAt(i);
        endRemoveRows();
        layout_tree::removeTile(m_center, removedId);
        changed = true;
    }
    if (changed) {
        refreshCenter();
        if (indexOfId(m_focusedTileId) < 0) {
            setFocused(m_tiles.isEmpty() ? QString() : m_tiles.constFirst().id);
        }
        notifyTilesChanged();
        emit geometryChanged();
    }
    return changed;
}

QVariantMap WorkspaceLayout::tileToMap(const Tile &tile)
{
    return {
        {QStringLiteral("id"), tile.id},
        {QStringLiteral("kind"), tile.kind},
        {QStringLiteral("zone"), tile.inCenter() ? kZoneCenter : kZoneLeft},
        {QStringLiteral("sessionId"), tile.sessionId},
        {QStringLiteral("projectPath"), tile.projectPath},
    };
}

std::optional<WorkspaceLayout::Tile> WorkspaceLayout::tile(const QString &id) const
{
    const int row = indexOfId(id);
    return row < 0 ? std::nullopt : std::optional<Tile>(m_tiles.at(row));
}

QVariantMap WorkspaceLayout::tileById(const QString &id) const
{
    const int row = indexOfId(id);
    return row < 0 ? QVariantMap() : tileToMap(m_tiles.at(row));
}

bool WorkspaceLayout::isLegalRightPage(const QString &page)
{
    return page == QLatin1String("files") || page == QLatin1String("diff")
        || page == QLatin1String("history");
}

int WorkspaceLayout::indexOfId(const QString &id) const
{
    for (int i = 0; i < m_tiles.size(); ++i) {
        if (m_tiles.at(i).id == id) {
            return i;
        }
    }
    return -1;
}

bool WorkspaceLayout::hasProjectsTile() const
{
    return std::any_of(m_tiles.cbegin(), m_tiles.cend(),
                       [](const Tile &tile) { return !tile.inCenter(); });
}

QString WorkspaceLayout::allocateId()
{
    return QStringLiteral("tile-%1").arg(m_nextId++);
}

void WorkspaceLayout::rememberId(const QString &id)
{
    const QString prefix = QStringLiteral("tile-");
    if (!id.startsWith(prefix)) {
        return;
    }
    bool ok = false;
    const int value = QStringView(id).mid(prefix.size()).toInt(&ok);
    if (ok && value >= m_nextId) {
        m_nextId = value + 1;
    }
}

QString WorkspaceLayout::insertNewTile(const Tile &tile)
{
    const int row = m_tiles.size();
    beginInsertRows(QModelIndex(), row, row);
    m_tiles.append(tile);
    if (tile.inCenter()) {
        layout_tree::placeNewTile(m_center, tile.id);
    }
    // Lay out before the row appears so the new delegate starts at its final cell.
    const CenterDelta delta = relayoutCenter();
    endInsertRows();
    announceCenter(delta, tile.id);
    notifyTilesChanged();
    emit geometryChanged();
    setFocused(tile.id);
    return tile.id;
}

WorkspaceLayout::CenterDelta WorkspaceLayout::relayoutCenter()
{
    const layout_tree::MinSizes mins = m_center.isEmpty() ? layout_tree::MinSizes{} : centerMinSizes();
    m_centerMinWidth = centerMinWidthFor(m_center, mins);
    updateFloating(m_centerMinWidth);
    const SidePlan sides = sideWidths(m_centerMinWidth, m_leftFloating, m_rightFloating);
    const QRectF area(0.0, 0.0, std::max(0, m_windowInnerWidth - sides.left - sides.right), m_centerHeight);
    const layout_tree::Frame frame = layout_tree::layoutFrame(m_center, area, mins);
    CenterDelta delta;
    const bool areaChanged = area != m_cellArea;
    for (auto it = frame.cells.cbegin(); it != frame.cells.cend(); ++it) {
        if (areaChanged || m_cells.value(it.key()) != it.value()) {
            delta.cells.append(it.key());
        }
    }
    m_cells = frame.cells;
    m_cellArea = area;
    QVariantList seams;
    for (const layout_tree::Seam &seam : frame.seams) {
        const bool vertical = seam.axis == Qt::Horizontal;
        seams.append(QVariantMap{
            {QStringLiteral("path"), seam.path},
            {QStringLiteral("index"), seam.index},
            {QStringLiteral("vertical"), vertical},
            {QStringLiteral("x"), seam.line.x()},
            {QStringLiteral("y"), seam.line.y()},
            {QStringLiteral("length"), vertical ? seam.line.height() : seam.line.width()},
            {QStringLiteral("position"), seam.position},
            {QStringLiteral("minPosition"), seam.minPosition},
            {QStringLiteral("maxPosition"), seam.maxPosition},
        });
    }
    delta.seams = seams != m_seams;
    m_seams = seams;
    return delta;
}

void WorkspaceLayout::announceCenter(const CenterDelta &delta, const QString &skipId)
{
    for (const QString &id : delta.cells) {
        const int row = id == skipId ? -1 : indexOfId(id);
        if (row >= 0) {
            emit dataChanged(index(row, 0), index(row, 0), {CellRole, EdgesRole});
        }
    }
    if (delta.seams) {
        emit centerSeamsChanged();
    }
}

bool WorkspaceLayout::refreshCenter()
{
    const CenterDelta delta = relayoutCenter();
    announceCenter(delta);
    return !delta.cells.isEmpty();
}

layout_tree::MinSizes WorkspaceLayout::centerMinSizes() const
{
    layout_tree::MinSizes mins;
    mins.reserve(m_tiles.size());
    for (const Tile &tile : m_tiles) {
        if (tile.inCenter()) {
            mins.insert(tile.id, layout_tree::minSizeForKind(tile.kind));
        }
    }
    return mins;
}

int WorkspaceLayout::centerMinWidthFor(const LayoutNode &tree, const layout_tree::MinSizes &mins) const
{
    return std::max(kMinCenterWidth, int(std::ceil(layout_tree::minSize(tree, mins).width())));
}

QRectF WorkspaceLayout::centerAreaFor(const LayoutNode &tree, const layout_tree::MinSizes &mins) const
{
    const SidePlan plan = planSides(centerMinWidthFor(tree, mins));
    return QRectF(plan.left, 0.0, std::max(0, m_windowInnerWidth - plan.left - plan.right), m_centerHeight);
}

void WorkspaceLayout::notifyTilesChanged()
{
    ++m_tilesRevision;
    if (m_viewportTransactionActive) {
        m_viewportCommitPending = true;
    } else {
        captureCommittedGeometry();
    }
    emit tilesChanged();
}

int WorkspaceLayout::centerPixelWidth() const
{
    const SidePlan sides = sideWidths(centerMinWidth(), m_leftFloating, m_rightFloating);
    return std::max(0, m_windowInnerWidth - sides.left - sides.right);
}

namespace {

bool hasLeftZoneTile(const QVector<Tile> &tiles)
{
    return std::any_of(tiles.cbegin(), tiles.cend(), [](const Tile &tile) { return !tile.inCenter(); });
}

}

int WorkspaceLayout::centerMinWidth() const
{
    return m_centerMinWidth;
}

WorkspaceLayout::SidePlan WorkspaceLayout::planSides(int centerMin) const
{
    const int left = hasLeftZoneTile(m_tiles) && !m_leftCollapsed ? std::min(m_leftWidthStored, kMinLeftWidth) : 0;
    const int right = m_rightCollapsed ? 0 : std::min(m_rightWidthStored, kMinRightWidth);
    const int need = centerMin;
    const auto centerFor = [&](bool leftFloats, bool rightFloats) {
        return m_windowInnerWidth - (leftFloats ? 0 : left) - (rightFloats ? 0 : right);
    };
    bool leftFloats = m_leftFloating && left > 0;
    bool rightFloats = m_rightFloating && right > 0;
    if (!rightFloats && right > 0 && centerFor(leftFloats, rightFloats) < need) {
        rightFloats = true;
    }
    if (!leftFloats && left > 0 && centerFor(leftFloats, rightFloats) < need) {
        leftFloats = true;
    }
    if (leftFloats && centerFor(false, rightFloats) >= need + kSideDockHysteresis) {
        leftFloats = false;
    }
    if (rightFloats && centerFor(leftFloats, false) >= need + kSideDockHysteresis) {
        rightFloats = false;
    }
    return sideWidths(centerMin, leftFloats, rightFloats);
}

WorkspaceLayout::SidePlan WorkspaceLayout::sideWidths(int centerMin, bool leftFloats, bool rightFloats) const
{
    SidePlan plan{leftFloats, rightFloats, 0, 0};
    plan.left = hasLeftZoneTile(m_tiles) && !m_leftCollapsed && !leftFloats ? m_leftWidthStored : 0;
    plan.right = !m_rightCollapsed && !rightFloats ? m_rightWidthStored : 0;
    int excess = plan.left + plan.right - (m_windowInnerWidth - centerMin);
    const auto giveWay = [&excess](int &width, int minimum) {
        const int give = std::clamp(excess, 0, std::max(0, width - minimum));
        width -= give;
        excess -= give;
    };
    if (plan.right > 0) {
        giveWay(plan.right, kMinRightWidth);
    }
    if (plan.left > 0) {
        giveWay(plan.left, kMinLeftWidth);
    }
    return plan;
}

bool WorkspaceLayout::updateFloating(int centerMin)
{
    const SidePlan sides = planSides(centerMin);
    const bool changed = sides.leftFloats != m_leftFloating || sides.rightFloats != m_rightFloating;
    m_leftFloating = sides.leftFloats;
    m_rightFloating = sides.rightFloats;
    m_leftOverlayOpen = m_leftOverlayOpen && sides.leftFloats;
    m_rightOverlayOpen = m_rightOverlayOpen && sides.rightFloats;
    return changed;
}

int WorkspaceLayout::sideState() const
{
    return (m_leftFloating ? 1 : 0) | (m_rightFloating ? 2 : 0) | (m_leftOverlayOpen ? 4 : 0)
        | (m_rightOverlayOpen ? 8 : 0) | (leftShown() ? 16 : 0) | (rightShown() ? 32 : 0);
}

void WorkspaceLayout::syncSides()
{
    const int state = sideState();
    if (state == m_announcedSides) {
        return;
    }
    m_announcedSides = state;
    emit sidesChanged();
}

void WorkspaceLayout::resetToDefault()
{
    beginResetModel();
    ++m_tilesRevision;
    Tile projects;
    projects.id = allocateId();
    projects.kind = kProjectsKind;
    m_tiles = {projects};
    m_center = LayoutNode();
    m_cells.clear();
    m_cellArea = QRectF();
    const bool hadSeams = !m_seams.isEmpty();
    m_seams.clear();
    m_leftWidthStored = kMinLeftWidth;
    m_leftCollapsed = false;
    m_rightWidthStored = kDefaultRightWidth;
    m_rightCollapsed = true;
    m_rightPage = QStringLiteral("files");
    m_viewportTransactionActive = false;
    m_viewportCommitPending = false;
    m_centerMinWidth = kMinCenterWidth;
    updateFloating(m_centerMinWidth);
    captureCommittedGeometry();
    m_focusedTileId = projects.id;
    endResetModel();
    if (hadSeams) {
        emit centerSeamsChanged();
    }
    emit tilesChanged();
    emit geometryChanged();
    emit rightPageChanged();
    emit focusedTileIdChanged();
}

void WorkspaceLayout::setFocused(const QString &id)
{
    if (m_focusedTileId == id) {
        return;
    }
    m_focusedTileId = id;
    emit focusedTileIdChanged();
}

}
}
