#include "workspace/workspace_constants.h"
#include "workspace/workspace_layout.h"

#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRectF>
#include <QSignalSpy>
#include <QTest>
#include <QVariantList>

#include <limits>
#include <memory>

using namespace span::workspace;

namespace {

constexpr int kWideWidth = 1800;
constexpr int kWideHeight = 800;

QModelIndex tileIndex(const WorkspaceLayout &layout, const QString &id)
{
    for (int row = 0; row < layout.rowCount(); ++row) {
        const QModelIndex index = layout.index(row, 0);
        if (layout.data(index, WorkspaceLayout::IdRole).toString() == id) return index;
    }
    return {};
}

QString roleString(const WorkspaceLayout &layout, const QString &id, int role)
{
    return layout.data(tileIndex(layout, id), role).toString();
}

QRectF cellOf(const WorkspaceLayout &layout, const QString &id)
{
    return layout.data(tileIndex(layout, id), WorkspaceLayout::CellRole).toRectF();
}

int edgesOf(const WorkspaceLayout &layout, const QString &id)
{
    return layout.data(tileIndex(layout, id), WorkspaceLayout::EdgesRole).toInt();
}

QString addCenterTerminal(WorkspaceLayout &layout)
{
    const QString id = layout.addProjectTile(QStringLiteral("terminal"), QStringLiteral("C:/work"));
    if (id.isEmpty()) return {};
    static int sessionSerial = 0;
    layout.setTileSessionId(id, QStringLiteral("session-%1").arg(++sessionSerial));
    return id;
}

QString addEditor(WorkspaceLayout &layout, const QString &project)
{
    return layout.addProjectTile(QStringLiteral("editor"), project);
}

QStringList leafIdsOf(const WorkspaceLayout &layout)
{
    return layout_tree::leafIds(layout.centerTree());
}

void setViewport(WorkspaceLayout &layout, int width, int height)
{
    layout.previewViewport(width, height);
    layout.commitViewport();
}

QRectF zoneRect(const QVariantMap &zone)
{
    return QRectF(zone.value(QStringLiteral("x")).toDouble(), zone.value(QStringLiteral("y")).toDouble(),
                  zone.value(QStringLiteral("width")).toDouble(), zone.value(QStringLiteral("height")).toDouble());
}

int zoneSlot(const QVariantMap &zone)
{
    return zone.value(QStringLiteral("slot")).toInt();
}

QString zoneTarget(const QVariantMap &zone)
{
    return zone.value(QStringLiteral("targetTileId")).toString();
}

bool zoneOk(const QVariantMap &zone)
{
    return zone.value(QStringLiteral("ok")).toBool();
}

QVariantMap resolveAt(const WorkspaceLayout &layout, const QString &moving, const QPointF &pointer,
                      const QString &prevTarget = {}, int prevSlot = -1)
{
    return layout.resolveCenterDrop(moving, pointer.x(), pointer.y(), prevTarget, prevSlot);
}

QRectF landingOnCopy(const WorkspaceLayout &layout, int width, int height, const QString &moving,
                     const QVariantMap &zone)
{
    WorkspaceLayout copy;
    if (!copy.restoreFromJson(layout.toJson())) return {};
    setViewport(copy, width, height);
    if (!copy.applyCenterDrop(moving, zoneTarget(zone), zoneSlot(zone))) return {};
    return copy.tileCell(moving).translated(copy.leftWidth() - layout.leftWidth(), 0.0);
}

struct Columns {
    QString terminal;
    QString first;
    QString second;
};

Columns threeColumns(WorkspaceLayout &layout)
{
    setViewport(layout, kWideWidth, kWideHeight);
    Columns ids;
    ids.terminal = addCenterTerminal(layout);
    ids.first = addEditor(layout, QStringLiteral("C:/work"));
    layout.applyCenterDrop(ids.first, ids.terminal, WorkspaceLayout::DropRight);
    ids.second = addEditor(layout, QStringLiteral("C:/other"));
    layout.applyCenterDrop(ids.second, ids.first, WorkspaceLayout::DropRight);
    return ids;
}

} // namespace

class WorkspaceLayoutTest final : public QObject {
    Q_OBJECT

private slots:
    void defaultHasProjectManagerOnLeft();
    void newPanesFillTwoByTwo();
    void dropPreviewIsTheLandingCell();
    void bottomEdgeSpansFullWidth();
    void nearestUsefulEdgeWins();
    void swapTradesPlaces();
    void dropPreviewHoldsNearBoundaries();
    void sourceEdgesDockWithoutFullTraversal();
    void originGuardPreventsFalseStartFlash();
    void topRimDocksFullWidthOnUpwardPull();
    void seamsResizeWithinMinimums();
    void roundTripsJson();
    void migratesGridLayout();
    void restoreRejectsMalformedJson();
};

void WorkspaceLayoutTest::defaultHasProjectManagerOnLeft()
{
    WorkspaceLayout layout;
    QCOMPARE(layout.rowCount(), 1);
    const QString id = layout.data(layout.index(0, 0), WorkspaceLayout::IdRole).toString();
    QVERIFY(!id.isEmpty());
    QCOMPARE(roleString(layout, id, WorkspaceLayout::KindRole), QStringLiteral("projects"));
    QCOMPARE(roleString(layout, id, WorkspaceLayout::ZoneRole), QStringLiteral("left"));
    QVERIFY(edgesOf(layout, id) & WorkspaceLayout::EdgeTop);
    QVERIFY(layout.leftWidth() >= kMinLeftWidth);
    QVERIFY(layout.centerTree().isEmpty());
    QVERIFY(layout.centerSeams().isEmpty());

    QCOMPARE(layout.addProjectTile(QStringLiteral("projects"), QStringLiteral("C:/work")), QString());
    QCOMPARE(layout.showProjectsTile(), id);
    QCOMPARE(layout.addProjectTile(QStringLiteral("files"), QStringLiteral("C:/work")), QString());
    QCOMPARE(layout.addProjectTile(QStringLiteral("not-a-kind"), QStringLiteral("C:/work")), QString());
    QCOMPARE(layout.rowCount(), 1);
}

void WorkspaceLayoutTest::newPanesFillTwoByTwo()
{
    WorkspaceLayout layout;
    setViewport(layout, 1600, kWideHeight);
    const QString first = addCenterTerminal(layout);
    const QString second = addCenterTerminal(layout);
    const QString third = addCenterTerminal(layout);
    const QString fourth = addCenterTerminal(layout);
    QCOMPARE(layout.rowCount(), 5);
    const QRectF island = layout.centerArea();
    QCOMPARE(island, QRectF(0, 0, 1600 - layout.leftWidth(), kWideHeight));
    QCOMPARE(cellOf(layout, first).topLeft(), QPointF(0, 0));
    QCOMPARE(cellOf(layout, second).left(), 0.0);
    QCOMPARE(cellOf(layout, second).top(), cellOf(layout, first).bottom());
    QCOMPARE(cellOf(layout, third).top(), 0.0);
    QCOMPARE(cellOf(layout, third).left(), cellOf(layout, first).right());
    QCOMPARE(cellOf(layout, fourth).bottomRight(), island.bottomRight());
    QCOMPARE(edgesOf(layout, fourth), int(WorkspaceLayout::EdgeRight | WorkspaceLayout::EdgeBottom));

    QVERIFY(layout.closeTile(third));
    QCOMPARE(cellOf(layout, fourth).top(), 0.0);
    QCOMPARE(cellOf(layout, fourth).bottomRight(), island.bottomRight());

    QVERIFY(layout.setLeftWidth(250, 1600));
    QCOMPARE(layout.centerArea().width(), 1350.0);
    QVERIFY(layout.setSideCollapsed(QStringLiteral("right"), false));
    QVERIFY(layout.setRightWidth(240, 1600));
    QCOMPARE(layout.centerArea().width(), 1110.0);
    QCOMPARE(cellOf(layout, fourth).right(), 1110.0);
    QSignalSpy rightPageSpy(&layout, &WorkspaceLayout::rightPageChanged);
    QSignalSpy geometrySpy(&layout, &WorkspaceLayout::geometryChanged);
    QSignalSpy commitSpy(&layout, &WorkspaceLayout::layoutCommitted);
    QVERIFY(layout.setRightPage(QStringLiteral("diff")));
    QCOMPARE(layout.rightPage(), QStringLiteral("diff"));
    QCOMPARE(rightPageSpy.count(), 1);
    QCOMPARE(geometrySpy.count(), 0);
    QCOMPARE(commitSpy.count(), 1);
    QVERIFY(!layout.setRightPage(QStringLiteral("bogus")));
    QCOMPARE(rightPageSpy.count(), 1);
    QCOMPARE(geometrySpy.count(), 0);
}

void WorkspaceLayoutTest::dropPreviewIsTheLandingCell()
{
    QVector<std::shared_ptr<WorkspaceLayout>> layouts;
    for (int arrangement = 0; arrangement < 3; ++arrangement) {
        auto layout = std::make_shared<WorkspaceLayout>();
        setViewport(*layout, kWideWidth, kWideHeight);
        const Columns ids = threeColumns(*layout);
        if (arrangement == 1) {
            layout->applyCenterDrop(ids.terminal, QString(), WorkspaceLayout::DropLower);
        } else if (arrangement == 2) {
            layout->applyCenterDrop(ids.second, ids.first, WorkspaceLayout::DropLower);
            addCenterTerminal(*layout);
        }
        layouts.append(layout);
    }
    for (const auto &layout : layouts) {
        const QRectF island = layout->centerArea();
        for (const QString &moving : leafIdsOf(*layout)) {
            QHash<QString, QRectF> landings;
            for (qreal x = -60.0; x < island.width() + 60.0; x += 23.0) {
                for (qreal y = -60.0; y < island.height() + 60.0; y += 23.0) {
                    const QPointF pointer(x, y);
                    const QVariantMap zone = resolveAt(*layout, moving, pointer);
                    const QString where = QStringLiteral(" moving %1 at (%2, %3)").arg(moving).arg(x).arg(y);
                    const bool inside = island.contains(pointer) && !layout->tileCell(moving).contains(pointer);
                    QVERIFY2(zoneOk(zone) || !inside, qPrintable(QStringLiteral("dead zone") + where));
                    if (!zoneOk(zone)) continue;
                    const QString key = zoneTarget(zone) + QLatin1Char('#') + QString::number(zoneSlot(zone));
                    if (!landings.contains(key))
                        landings.insert(key, landingOnCopy(*layout, kWideWidth, kWideHeight, moving, zone));
                    QVERIFY2(!landings.value(key).isEmpty(), qPrintable(QStringLiteral("preview cannot drop") + where));
                    QVERIFY2(landings.value(key) == zoneRect(zone),
                             qPrintable(QStringLiteral("preview differs from landing") + where));
                }
            }
        }
    }

    WorkspaceLayout layout;
    const Columns ids = threeColumns(layout);
    const QVariantMap own = resolveAt(layout, ids.first, layout.tileCell(ids.first).center());
    QVERIFY(!zoneOk(own));
    QVERIFY(own.value(QStringLiteral("overSource")).toBool());
    const qreal nan = std::numeric_limits<qreal>::quiet_NaN();
    for (const QPointF &outside : {QPointF(-200.0, 300.0), QPointF(400.0, kWideHeight + 200.0), QPointF(nan, nan)})
        QVERIFY(!zoneOk(resolveAt(layout, ids.first, outside)));
}

void WorkspaceLayoutTest::bottomEdgeSpansFullWidth()
{
    WorkspaceLayout layout;
    const Columns ids = threeColumns(layout);
    const QRectF island = layout.centerArea();
    const QRectF last = layout.tileCell(ids.second);

    const QVariantMap edge = resolveAt(layout, ids.terminal, QPointF(last.center().x(), island.bottom() - 10.0));
    QVERIFY(zoneOk(edge));
    QCOMPARE(zoneTarget(edge), QString());
    QCOMPARE(zoneSlot(edge), int(WorkspaceLayout::DropLower));
    QCOMPARE(zoneRect(edge).left(), 0.0);
    QCOMPARE(zoneRect(edge).width(), island.width());
    QCOMPARE(zoneRect(edge).bottom(), island.bottom());

    const QVariantMap local = resolveAt(layout, ids.terminal, QPointF(last.center().x(), island.height() * 0.8));
    QCOMPARE(zoneTarget(local), ids.second);
    QCOMPARE(zoneSlot(local), int(WorkspaceLayout::DropLower));
    QVERIFY(zoneRect(local).width() < island.width());

    QVERIFY(layout.applyCenterDrop(ids.terminal, QString(), WorkspaceLayout::DropLower));
    QCOMPARE(layout.tileCell(ids.terminal), zoneRect(edge));
    QCOMPARE(edgesOf(layout, ids.terminal),
             int(WorkspaceLayout::EdgeLeft | WorkspaceLayout::EdgeRight | WorkspaceLayout::EdgeBottom));
    QCOMPARE(layout.tileCell(ids.first).top(), 0.0);
    QCOMPARE(layout.focusedTileId(), ids.terminal);
}

void WorkspaceLayoutTest::nearestUsefulEdgeWins()
{
    WorkspaceLayout layout;
    setViewport(layout, 1400, 700);
    const QString terminal = addCenterTerminal(layout);
    const QString editor = addEditor(layout, QStringLiteral("C:/work"));
    QVERIFY(layout.applyCenterDrop(editor, terminal, WorkspaceLayout::DropRight));
    const QRectF left = layout.tileCell(terminal);
    const QRectF island = layout.centerArea();

    const QPointF lowerRight(left.left() + left.width() * 0.97, left.height() * 0.82);
    const QVariantMap zone = resolveAt(layout, editor, lowerRight);
    QCOMPARE(zoneTarget(zone), terminal);
    QCOMPARE(zoneSlot(zone), int(WorkspaceLayout::DropLower));
    QCOMPARE(zoneRect(zone).width(), island.width());
    QCOMPARE(zoneRect(zone).bottom(), island.bottom());

    const QVariantMap rightEdge = resolveAt(layout, terminal, QPointF(island.right() - 8.0, island.height() / 2));
    QCOMPARE(zoneSlot(rightEdge), int(WorkspaceLayout::DropRight));
    QVERIFY(!layout.applyCenterDrop(editor, terminal, WorkspaceLayout::DropRight));
    QVERIFY(!layout.applyCenterDrop(editor, editor, WorkspaceLayout::DropSwap));
    QVERIFY(!layout.applyCenterDrop(editor, QStringLiteral("tile-missing"), WorkspaceLayout::DropLeft));
}

void WorkspaceLayoutTest::swapTradesPlaces()
{
    WorkspaceLayout layout;
    const Columns ids = threeColumns(layout);
    const QVariantMap seam = layout.centerSeams().value(1).toMap();
    QVERIFY(layout.setCenterSeam(seam.value(QStringLiteral("path")).toString(),
                                 seam.value(QStringLiteral("index")).toInt(),
                                 seam.value(QStringLiteral("position")).toDouble() + 60.0));
    const QRectF firstCell = layout.tileCell(ids.first);
    const QRectF secondCell = layout.tileCell(ids.second);
    QVERIFY(firstCell.width() > secondCell.width());
    const QVariantMap middle = resolveAt(layout, ids.first, secondCell.center());
    QCOMPARE(zoneSlot(middle), int(WorkspaceLayout::DropSwap));
    QCOMPARE(zoneRect(middle), secondCell);

    QVERIFY(layout.applyCenterDrop(ids.first, ids.second, WorkspaceLayout::DropSwap));
    QCOMPARE(layout.tileCell(ids.first), secondCell);
    QCOMPARE(layout.tileCell(ids.second), firstCell);
}

void WorkspaceLayoutTest::dropPreviewHoldsNearBoundaries()
{
    WorkspaceLayout layout;
    const Columns ids = threeColumns(layout);
    const QRectF target = layout.tileCell(ids.first);
    const qreal x = target.center().x();
    qreal boundary = 0.0;
    while (boundary < target.height()
           && zoneSlot(resolveAt(layout, ids.terminal, QPointF(x, boundary))) == int(WorkspaceLayout::DropUpper)) {
        boundary += 1.0;
    }
    QVERIFY(boundary > 40.0 && boundary < target.height() / 2);
    const QPointF justAbove(x, boundary - 4.0);
    QCOMPARE(zoneSlot(resolveAt(layout, ids.terminal, justAbove)), int(WorkspaceLayout::DropUpper));
    QCOMPARE(zoneSlot(resolveAt(layout, ids.terminal, justAbove, ids.first, WorkspaceLayout::DropSwap)),
             int(WorkspaceLayout::DropSwap));
    QCOMPARE(
        zoneSlot(resolveAt(layout, ids.terminal, QPointF(x, boundary - 30.0), ids.first, WorkspaceLayout::DropSwap)),
        int(WorkspaceLayout::DropUpper));
    QCOMPARE(
        zoneSlot(resolveAt(layout, ids.terminal, QPointF(x, boundary + 3.0), ids.first, WorkspaceLayout::DropUpper)),
        int(WorkspaceLayout::DropUpper));
}

void WorkspaceLayoutTest::sourceEdgesDockWithoutFullTraversal()
{
    WorkspaceLayout stacked;
    setViewport(stacked, 1400, 800);
    const QString top = addCenterTerminal(stacked);
    addEditor(stacked, QStringLiteral("C:/work"));
    const QRectF topCell = stacked.tileCell(top);

    const QVariantMap rightInSource = resolveAt(stacked, top, QPointF(topCell.width() * 0.72, topCell.height() * 0.25));
    QVERIFY(zoneOk(rightInSource));
    QCOMPARE(zoneTarget(rightInSource), QString());
    QCOMPARE(zoneSlot(rightInSource), int(WorkspaceLayout::DropRight));
    QCOMPARE(zoneRect(rightInSource), landingOnCopy(stacked, 1400, 800, top, rightInSource));

    const QVariantMap lowerRightInSource =
        resolveAt(stacked, top, QPointF(topCell.width() * 0.85, topCell.height() * 0.92));
    QVERIFY(zoneOk(lowerRightInSource));
    QCOMPARE(zoneSlot(lowerRightInSource), int(WorkspaceLayout::DropRight));

    const QVariantMap centerInSource = resolveAt(stacked, top, topCell.center());
    QVERIFY(!zoneOk(centerInSource));
    QVERIFY(centerInSource.value(QStringLiteral("overSource")).toBool());

    WorkspaceLayout sideBySide;
    setViewport(sideBySide, 1400, 800);
    const QString left = addCenterTerminal(sideBySide);
    const QString right = addEditor(sideBySide, QStringLiteral("C:/work"));
    QVERIFY(sideBySide.applyCenterDrop(right, left, WorkspaceLayout::DropRight));
    const QRectF leftCell = sideBySide.tileCell(left);
    const QVariantMap upperInLeft =
        resolveAt(sideBySide, left, QPointF(leftCell.center().x(), leftCell.height() * 0.45));
    QVERIFY(!zoneOk(upperInLeft));
    QVERIFY(upperInLeft.value(QStringLiteral("overSource")).toBool());

    const QVariantMap bottomInLeft =
        resolveAt(sideBySide, left, QPointF(leftCell.center().x(), leftCell.height() * 0.56));
    QVERIFY(zoneOk(bottomInLeft));
    QCOMPARE(zoneTarget(bottomInLeft), QString());
    QCOMPARE(zoneSlot(bottomInLeft), int(WorkspaceLayout::DropLower));
    QCOMPARE(zoneRect(bottomInLeft), landingOnCopy(sideBySide, 1400, 800, left, bottomInLeft));

    WorkspaceLayout threePane;
    setViewport(threePane, 1800, 800);
    const QString topLeft = addCenterTerminal(threePane);
    const QString bottomLeft = addEditor(threePane, QStringLiteral("C:/work"));
    const QString rightCol = addEditor(threePane, QStringLiteral("C:/other"));
    const QRectF topLeftCell = threePane.tileCell(topLeft);
    QVERIFY(topLeftCell.right() < threePane.centerArea().right());
    const QVariantMap betweenCols =
        resolveAt(threePane, topLeft, QPointF(topLeftCell.width() * 0.80, topLeftCell.height() * 0.40));
    QVERIFY(zoneOk(betweenCols));
    QCOMPARE(zoneTarget(betweenCols), bottomLeft);
    QCOMPARE(zoneSlot(betweenCols), int(WorkspaceLayout::DropRight));
    QCOMPARE(zoneRect(betweenCols), landingOnCopy(threePane, 1800, 800, topLeft, betweenCols));
    QVERIFY(zoneRect(betweenCols).right() <= threePane.tileCell(rightCol).right());
}

void WorkspaceLayoutTest::originGuardPreventsFalseStartFlash()
{
    WorkspaceLayout layout;
    setViewport(layout, 1400, 800);
    const QString top = addCenterTerminal(layout);
    addEditor(layout, QStringLiteral("C:/work"));
    const QRectF topCell = layout.tileCell(top);

    const QVariantMap movingRightFromLeft = layout.resolveCenterDrop(top, 120.0, 22.0, {}, -1, 40.0, 18.0, true);
    QVERIFY(!zoneOk(movingRightFromLeft));
    QVERIFY(movingRightFromLeft.value(QStringLiteral("overSource")).toBool());
    QVERIFY(movingRightFromLeft.value(QStringLiteral("originGuarded")).toBool());

    const QVariantMap pulledLeft = layout.resolveCenterDrop(top, 16.0, 18.0, {}, -1, 40.0, 18.0, true);
    QVERIFY(zoneOk(pulledLeft));
    QCOMPARE(zoneSlot(pulledLeft), int(WorkspaceLayout::DropLeft));

    const QVariantMap neutralCenter =
        layout.resolveCenterDrop(top, topCell.center().x(), topCell.center().y(), {}, -1, 40.0, 18.0, true);
    QVERIFY(!zoneOk(neutralCenter));
    QVERIFY(neutralCenter.value(QStringLiteral("overSource")).toBool());
    QVERIFY(!neutralCenter.value(QStringLiteral("originGuarded")).toBool());

    const QVariantMap returnedLeftAfterClear = layout.resolveCenterDrop(top, 120.0, 120.0, {}, -1, 40.0, 18.0, false);
    QVERIFY(zoneOk(returnedLeftAfterClear));
    QCOMPARE(zoneSlot(returnedLeftAfterClear), int(WorkspaceLayout::DropLeft));
}

void WorkspaceLayoutTest::topRimDocksFullWidthOnUpwardPull()
{
    WorkspaceLayout layout;
    const Columns ids = threeColumns(layout);
    const QRectF island = layout.centerArea();
    const QRectF midCell = layout.tileCell(ids.first);

    const QVariantMap pulledToTopRim = layout.resolveCenterDrop(ids.terminal, 200.0, 6.0, {}, -1, 200.0, 24.0, true);
    QVERIFY(zoneOk(pulledToTopRim));
    QCOMPARE(zoneTarget(pulledToTopRim), QString());
    QCOMPARE(zoneSlot(pulledToTopRim), int(WorkspaceLayout::DropUpper));
    QCOMPARE(zoneRect(pulledToTopRim).width(), island.width());
    QCOMPARE(zoneRect(pulledToTopRim).top(), 0.0);

    const QVariantMap draggedAcrossHeader =
        layout.resolveCenterDrop(ids.terminal, midCell.center().x(), 8.0, {}, -1, 200.0, 8.0, false);
    QVERIFY(zoneOk(draggedAcrossHeader));
    QCOMPARE(zoneTarget(draggedAcrossHeader), ids.first);
    QCOMPARE(zoneSlot(draggedAcrossHeader), int(WorkspaceLayout::DropUpper));
    QVERIFY(zoneRect(draggedAcrossHeader).width() < island.width());
}

void WorkspaceLayoutTest::seamsResizeWithinMinimums()
{
    WorkspaceLayout layout;
    const Columns ids = threeColumns(layout);
    QCOMPARE(layout.centerSeams().size(), 2);
    const QVariantMap seam = layout.centerSeams().value(0).toMap();
    QVERIFY(seam.value(QStringLiteral("vertical")).toBool());
    const QString path = seam.value(QStringLiteral("path")).toString();
    const QRectF secondBefore = layout.tileCell(ids.second);

    QVERIFY(layout.setCenterSeam(path, 1, 0.0));
    QCOMPARE(layout.tileCell(ids.terminal).width(), 440.0);
    QCOMPARE(layout.tileCell(ids.second), secondBefore);
    QVERIFY(!layout.setCenterSeam(path, 1, 0.0));
    QVERIFY(!layout.setCenterSeam(QStringLiteral("7"), 1, 300.0));

    QVERIFY(layout.applyCenterDrop(ids.second, ids.first, WorkspaceLayout::DropLower));
    QVariantMap stacked;
    for (const QVariant &value : layout.centerSeams()) {
        if (!value.toMap().value(QStringLiteral("vertical")).toBool()) stacked = value.toMap();
    }
    QVERIFY(!stacked.isEmpty());
    QVERIFY(layout.setCenterSeam(stacked.value(QStringLiteral("path")).toString(), 1, 600.0));
    QCOMPARE(layout.tileCell(ids.first).height(), 600.0);
    QCOMPARE(layout.tileCell(ids.second).top(), 600.0);
}

void WorkspaceLayoutTest::roundTripsJson()
{
    WorkspaceLayout layout;
    const Columns ids = threeColumns(layout);
    QVERIFY(layout.applyCenterDrop(ids.terminal, QString(), WorkspaceLayout::DropLower));
    QVERIFY(layout.setLeftWidth(280, kWideWidth));
    const QString json = layout.toJson();
    QCOMPARE(QJsonDocument::fromJson(json.toUtf8()).object().value(QStringLiteral("v")).toInt(), 5);

    WorkspaceLayout restored;
    QVERIFY(restored.restoreFromJson(json));
    setViewport(restored, kWideWidth, kWideHeight);
    QCOMPARE(restored.rowCount(), layout.rowCount());
    QCOMPARE(restored.leftWidth(), layout.leftWidth());
    for (const QString &id : {ids.terminal, ids.first, ids.second})
        QCOMPARE(restored.tileCell(id), layout.tileCell(id));
}

void WorkspaceLayoutTest::migratesGridLayout()
{
    const QString grid = QStringLiteral(
        R"({"v":4,"tiles":[{"id":"tile-1","kind":"projects","row":0,"rowSpan":2,"column":0},)"
        R"({"id":"tile-2","kind":"terminal","sessionId":"s1","projectPath":"C:/work","row":0,"rowSpan":1,"column":0},)"
        R"({"id":"tile-3","kind":"terminal","sessionId":"s2","projectPath":"C:/work","row":1,"rowSpan":1,"column":0},)"
        R"({"id":"tile-4","kind":"editor","projectPath":"C:/work","row":0,"rowSpan":2,"column":1}],)"
        R"("columnWidths":[900,600],"rowRatios":[0.4,0.5],"leftWidth":250,"rightCollapsed":true,"rightPage":"files"})");
    WorkspaceLayout layout;
    QVERIFY(layout.restoreFromJson(grid));
    setViewport(layout, 1750, kWideHeight);
    QCOMPARE(layout.tileCell(QStringLiteral("tile-2")), QRectF(0, 0, 900, 320));
    QCOMPARE(layout.tileCell(QStringLiteral("tile-3")), QRectF(0, 320, 900, 480));
    QCOMPARE(layout.tileCell(QStringLiteral("tile-4")), QRectF(900, 0, 600, kWideHeight));
    QCOMPARE(layout.addProjectTile(QStringLiteral("editor"), QStringLiteral("C:/work")), QStringLiteral("tile-5"));
}

void WorkspaceLayoutTest::restoreRejectsMalformedJson()
{
    WorkspaceLayout layout;
    const QString editor = addEditor(layout, QStringLiteral("C:/work"));
    QCOMPARE(layout.rowCount(), 2);
    const QString tiles = QStringLiteral(
        R"("tiles":[{"id":"tile-1","kind":"projects"},{"id":"tile-2","kind":"editor","projectPath":"C:/work"},)"
        R"({"id":"tile-3","kind":"editor","projectPath":"C:/work"}])");
    const QStringList broken = {
        QStringLiteral("not-json"),
        QStringLiteral(R"({"v":4,"tiles":[{}]})"),
        QStringLiteral(R"({"v":5,%1,"center":{"tile":"tile-2"}})").arg(tiles),
        QStringLiteral(
            R"({"v":5,%1,"center":{"axis":"h","children":[{"tile":"tile-2"},{"tile":"tile-2"}],"weights":[1,1]}})")
            .arg(tiles),
        QStringLiteral(
            R"({"v":5,%1,"center":{"axis":"h","children":[{"tile":"tile-2"},{"tile":"tile-9"}],"weights":[1,1]}})")
            .arg(tiles),
        QStringLiteral(
            R"({"v":5,%1,"center":{"axis":"h","children":[{"tile":"tile-2"},{"tile":"tile-3"}],"weights":[1]}})")
            .arg(tiles),
    };
    for (const QString &json : broken) {
        QVERIFY2(!layout.restoreFromJson(json), qPrintable(json));
        QCOMPARE(layout.rowCount(), 2);
        QCOMPARE(roleString(layout, editor, WorkspaceLayout::KindRole), QStringLiteral("editor"));
    }
}

namespace spantui::test {
std::unique_ptr<QObject> createWorkspaceLayoutTest()
{
    return std::make_unique<WorkspaceLayoutTest>();
}
} // namespace spantui::test

#include "workspace_layout_test.moc"
