#include "workspace/workspace_layout_json.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <map>

namespace span::workspace {
namespace {

constexpr int kLayoutVersion = 5;
constexpr int kGridLayoutVersion = 4;
constexpr int kMaxTreeDepth = 32;

QJsonValue nodeToJson(const LayoutNode &node)
{
    if (node.isLeaf()) {
        return QJsonObject{{QStringLiteral("tile"), node.tileId}};
    }
    if (node.children.empty()) {
        return QJsonValue(QJsonValue::Null);
    }
    QJsonArray children;
    QJsonArray weights;
    for (size_t i = 0; i < node.children.size(); ++i) {
        children.append(nodeToJson(node.children[i]));
        weights.append(node.weights[i]);
    }
    return QJsonObject{
        {QStringLiteral("axis"), node.axis == Qt::Horizontal ? QStringLiteral("h") : QStringLiteral("v")},
        {QStringLiteral("children"), children},
        {QStringLiteral("weights"), weights},
    };
}

bool nodeFromJson(const QJsonValue &value, int depth, LayoutNode *node)
{
    if (depth > kMaxTreeDepth || !value.isObject()) {
        return false;
    }
    const QJsonObject object = value.toObject();
    if (object.contains(QStringLiteral("tile"))) {
        node->tileId = object.value(QStringLiteral("tile")).toString();
        return !node->tileId.isEmpty();
    }
    const QString axis = object.value(QStringLiteral("axis")).toString();
    const QJsonArray children = object.value(QStringLiteral("children")).toArray();
    const QJsonArray weights = object.value(QStringLiteral("weights")).toArray();
    if ((axis != QLatin1String("h") && axis != QLatin1String("v")) || children.size() < 2
        || weights.size() != children.size()) {
        return false;
    }
    node->axis = axis == QLatin1String("h") ? Qt::Horizontal : Qt::Vertical;
    for (int i = 0; i < children.size(); ++i) {
        const double weight = weights.at(i).toDouble(-1.0);
        LayoutNode child;
        if (!std::isfinite(weight) || weight <= 0.0 || !nodeFromJson(children.at(i), depth + 1, &child)) {
            return false;
        }
        node->children.push_back(std::move(child));
        node->weights.push_back(weight);
    }
    return true;
}

struct GridCell {
    int row = 0;
    int rowSpan = 2;
    int column = 0;
};

bool gridToTree(const QJsonObject &root, const QJsonArray &tileValues, const QVector<Tile> &tiles, LayoutNode *center)
{
    std::map<int, std::map<int, QString>> columns;
    QSet<QString> occupied;
    for (int i = 0; i < tiles.size(); ++i) {
        if (!tiles.at(i).inCenter()) {
            continue;
        }
        const QJsonObject object = tileValues.at(i).toObject();
        const GridCell cell{object.value(QStringLiteral("row")).toInt(-1),
                            object.value(QStringLiteral("rowSpan")).toInt(-1),
                            object.value(QStringLiteral("column")).toInt(-1)};
        if (cell.row < 0 || cell.row > 1 || cell.rowSpan < 1 || cell.rowSpan > 2 || cell.column < 0) {
            return false;
        }
        const QString base = QString::number(cell.column) + QLatin1Char(':');
        const QStringList spans = cell.rowSpan == 2
            ? QStringList{base + QStringLiteral("0"), base + QStringLiteral("1")}
            : QStringList{base + QString::number(cell.row)};
        for (const QString &span : spans) {
            if (occupied.contains(span)) {
                return false;
            }
            occupied.insert(span);
        }
        columns[cell.column][cell.rowSpan == 2 ? 0 : cell.row] = tiles.at(i).id;
    }
    const QJsonArray widths = root.value(QStringLiteral("columnWidths")).toArray();
    const QJsonArray ratios = root.value(QStringLiteral("rowRatios")).toArray();
    LayoutNode grid;
    grid.axis = Qt::Horizontal;
    for (const auto &[column, rows] : columns) {
        LayoutNode stack;
        stack.axis = Qt::Vertical;
        const qreal ratio = std::clamp(ratios.at(column).toDouble(0.5), 0.05, 0.95);
        for (const auto &[row, id] : rows) {
            LayoutNode leaf;
            leaf.tileId = id;
            stack.children.push_back(leaf);
            stack.weights.push_back(row == 0 ? ratio : 1.0 - ratio);
        }
        const double width = widths.at(column).toDouble(0.0);
        grid.children.push_back(stack);
        grid.weights.push_back(std::isfinite(width) && width > 0.0 ? width : 1.0);
    }
    layout_tree::normalize(grid);
    *center = grid;
    return true;
}
}

QString layoutToJson(const LayoutSnapshot &snapshot)
{
    QJsonArray tiles;
    for (const Tile &tile : snapshot.tiles) {
        QJsonObject object{{QStringLiteral("id"), tile.id}, {QStringLiteral("kind"), tile.kind}};
        if (!tile.sessionId.isEmpty()) {
            object.insert(QStringLiteral("sessionId"), tile.sessionId);
        }
        if (!tile.projectPath.isEmpty()) {
            object.insert(QStringLiteral("projectPath"), tile.projectPath);
        }
        tiles.append(object);
    }
    const LayoutGeometry &geometry = snapshot.geometry;
    const QJsonObject root{
        {QStringLiteral("v"), kLayoutVersion},
        {QStringLiteral("tiles"), tiles},
        {QStringLiteral("center"), nodeToJson(geometry.center)},
        {QStringLiteral("leftWidth"), geometry.leftWidthStored},
        {QStringLiteral("leftCollapsed"), geometry.leftCollapsed},
        {QStringLiteral("rightWidth"), geometry.rightWidthStored},
        {QStringLiteral("rightCollapsed"), geometry.rightCollapsed},
        {QStringLiteral("rightPage"), geometry.rightPage},
        {QStringLiteral("focusedTileId"), snapshot.focusedTileId},
    };
    return QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Compact));
}

LayoutParse layoutFromJson(const QString &json, LayoutSnapshot *snapshot)
{
    if (json.trimmed().isEmpty()) {
        return LayoutParse::UseDefault;
    }
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(json.toUtf8(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        return LayoutParse::Invalid;
    }
    const QJsonObject root = document.object();
    const int version = root.value(QStringLiteral("v")).toInt();
    if (version != kLayoutVersion && version != kGridLayoutVersion) {
        return LayoutParse::UseDefault;
    }
    const QJsonValue tileValues = root.value(QStringLiteral("tiles"));
    if (!tileValues.isArray()) {
        return LayoutParse::Invalid;
    }

    QVector<Tile> parsed;
    QSet<QString> ids;
    QSet<QString> centerIds;
    QSet<QString> terminalSessions;
    bool hasProjects = false;
    for (const QJsonValue &value : tileValues.toArray()) {
        if (!value.isObject()) {
            return LayoutParse::Invalid;
        }
        const QJsonObject object = value.toObject();
        Tile tile;
        tile.id = object.value(QStringLiteral("id")).toString();
        tile.kind = object.value(QStringLiteral("kind")).toString();
        tile.sessionId = object.value(QStringLiteral("sessionId")).toString();
        tile.projectPath = object.value(QStringLiteral("projectPath")).toString();
        const bool projectBound = layout_tree::isProjectBoundKind(tile.kind);
        const bool legalKind = !tile.inCenter() || projectBound;
        if (tile.id.isEmpty() || ids.contains(tile.id) || !legalKind || (projectBound && tile.projectPath.isEmpty())
            || (tile.kind == QLatin1String("terminal") && tile.sessionId.isEmpty())) {
            return LayoutParse::Invalid;
        }
        if (!tile.inCenter()) {
            if (hasProjects) {
                return LayoutParse::Invalid;
            }
            hasProjects = true;
        } else {
            centerIds.insert(tile.id);
        }
        if (!tile.sessionId.isEmpty()) {
            if (terminalSessions.contains(tile.sessionId)) {
                return LayoutParse::Invalid;
            }
            terminalSessions.insert(tile.sessionId);
        }
        ids.insert(tile.id);
        parsed.append(tile);
    }

    LayoutNode center;
    if (version == kGridLayoutVersion) {
        if (!root.value(QStringLiteral("columnWidths")).isArray() || !root.value(QStringLiteral("rowRatios")).isArray()
            || !gridToTree(root, tileValues.toArray(), parsed, &center)) {
            return LayoutParse::Invalid;
        }
    } else {
        const QJsonValue centerValue = root.value(QStringLiteral("center"));
        if (!centerValue.isNull() && !nodeFromJson(centerValue, 0, &center)) {
            return LayoutParse::Invalid;
        }
        layout_tree::normalize(center);
    }
    const QStringList leaves = layout_tree::leafIds(center);
    if (leaves.size() != centerIds.size() || QSet<QString>(leaves.cbegin(), leaves.cend()) != centerIds) {
        return LayoutParse::Invalid;
    }

    snapshot->tiles = parsed;
    snapshot->geometry.center = center;
    snapshot->geometry.leftWidthStored = root.value(QStringLiteral("leftWidth")).toInt(kMinLeftWidth);
    snapshot->geometry.leftCollapsed = root.value(QStringLiteral("leftCollapsed")).toBool();
    snapshot->geometry.rightWidthStored = root.value(QStringLiteral("rightWidth")).toInt(kDefaultRightWidth);
    snapshot->geometry.rightCollapsed = root.value(QStringLiteral("rightCollapsed")).toBool(true);
    snapshot->geometry.rightPage = root.value(QStringLiteral("rightPage")).toString();
    snapshot->focusedTileId = root.value(QStringLiteral("focusedTileId")).toString();
    return LayoutParse::Restored;
}

}
