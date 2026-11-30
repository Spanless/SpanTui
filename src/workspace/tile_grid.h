#pragma once

#include <QString>
#include <QVector>

namespace span::workspace {

struct Tile {
    QString id;
    QString kind;
    int row = 0;
    int rowSpan = 2;
    int column = 0;
    QString sessionId;
    QString projectPath;

    bool inCenter() const { return kind != QLatin1String("projects"); }
};

namespace tile_grid {

enum DropSlot { DropColumn = 0, DropUpper = 1, DropLower = 2, DropLeft = 3, DropRight = 4 };

bool isProjectBoundKind(const QString &kind);
int minWidthForKind(const QString &kind);
int columnCount(const QVector<Tile> &tiles);
QVector<int> columnOccupants(const QVector<Tile> &tiles, int column);
int columnMinWidth(const QVector<Tile> &tiles, int column);
bool vacateColumn(QVector<Tile> &tiles, QVector<int> &widths, QVector<qreal> &ratios, int column);
void fillNewColumnWidths(QVector<int> &widths, int fallback);
void openColumn(QVector<int> &widths, QVector<qreal> &ratios, int at, int splitFrom);
QVector<int> distributeWidths(const QVector<int> &weights, const QVector<Tile> &tiles, int available);
void reconcileWidths(QVector<int> &widths, const QVector<Tile> &tiles, int available);
// On false, output vectors are unspecified; callers must pass copies.
bool moveTile(QVector<Tile> &tiles, QVector<int> &widths, QVector<qreal> &ratios, const QString &id, int column,
              int slot, int available);
qreal clampedRowRatio(qreal ratio, int centerHeight);
int dropSlotAt(qreal xRatio, qreal yRatio);

}
}
