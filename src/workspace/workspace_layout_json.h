#pragma once

#include "workspace/tile_grid.h"
#include "workspace/workspace_constants.h"

#include <QString>
#include <QVector>

namespace span::workspace {

struct LayoutGeometry {
    QVector<int> columnWidths;
    QVector<qreal> rowRatios;
    int leftWidthStored = kMinLeftWidth;
    bool leftCollapsed = false;
    int rightWidthStored = kDefaultRightWidth;
    bool rightCollapsed = true;
    QString rightPage = QStringLiteral("files");
};

struct LayoutSnapshot {
    QVector<Tile> tiles;
    LayoutGeometry geometry;
    QString focusedTileId;
};

enum class LayoutParse {
    Restored,
    UseDefault,
    Invalid,
};

QString layoutToJson(const LayoutSnapshot &snapshot);
LayoutParse layoutFromJson(const QString &json, LayoutSnapshot *snapshot);

}
