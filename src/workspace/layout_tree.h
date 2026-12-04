#pragma once

#include <QHash>
#include <QPointF>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
#include <optional>
#include <vector>

namespace span::workspace {

struct Tile {
    QString id;
    QString kind;
    QString sessionId;
    QString projectPath;

    bool inCenter() const { return kind != QLatin1String("projects"); }
};

struct LayoutNode {
    QString tileId;
    Qt::Orientation axis = Qt::Horizontal;
    std::vector<LayoutNode> children;
    std::vector<qreal> weights;

    bool isLeaf() const { return !tileId.isEmpty(); }
    bool isEmpty() const { return tileId.isEmpty() && children.empty(); }
};

namespace layout_tree {

enum DropSlot { DropUpper = 1, DropLower = 2, DropLeft = 3, DropRight = 4, DropSwap = 5 };
enum TileEdge { EdgeTop = 1, EdgeLeft = 2, EdgeRight = 4, EdgeBottom = 8 };

using MinSizes = QHash<QString, QSizeF>;
// Maps a candidate tree to the island it would be laid out in, relative to the current island origin.
using AreaFor = std::function<QRectF(const LayoutNode &)>;

struct Seam {
    QString path;
    int index = 0;
    Qt::Orientation axis = Qt::Horizontal;
    QRectF line;
    qreal position = 0;
    qreal minPosition = 0;
    qreal maxPosition = 0;
};

struct Frame {
    QHash<QString, QRectF> cells;
    QVector<Seam> seams;
};

struct DropZone {
    bool ok = false;
    bool overSource = false;
    bool originGuarded = false;
    int slot = -1;
    QString targetTileId;
    QRectF rect;
};

bool isProjectBoundKind(const QString &kind);
QSizeF minSizeForKind(const QString &kind);
QStringList leafIds(const LayoutNode &root);
bool containsTile(const LayoutNode &root, const QString &id);
bool removeTile(LayoutNode &root, const QString &id);
void placeNewTile(LayoutNode &root, const QString &id);
void normalize(LayoutNode &root);
bool sameShape(const LayoutNode &a, const LayoutNode &b);
// An empty target docks at the outer edge of the whole island. False when illegal or nothing would move.
bool applyDrop(LayoutNode &root, const QString &movingId, const QString &targetId, int slot);
QSizeF minSize(const LayoutNode &node, const MinSizes &mins);
Frame layoutFrame(const LayoutNode &root, const QRectF &area, const MinSizes &mins);
int edgesOf(const QRectF &cell, const QRectF &area);
bool moveSeam(LayoutNode &root, const QString &path, int index, qreal position, const QRectF &area,
              const MinSizes &mins);
DropZone resolveDrop(const LayoutNode &root, const MinSizes &mins, const QString &movingId, const QPointF &pos,
                     const QRectF &area, const AreaFor &areaFor, const QString &prevTargetId = {}, int prevSlot = -1,
                     const std::optional<QPointF> &origin = std::nullopt, bool guardOriginBand = false);

}
}
