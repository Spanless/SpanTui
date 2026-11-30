#include "workspace/workspace_constants.h"
#include "workspace/workspace_layout.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QTest>
#include <QVariantList>

#include <memory>

using namespace span::workspace;

namespace {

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

int roleInt(const WorkspaceLayout &layout, const QString &id, int role)
{
    return layout.data(tileIndex(layout, id), role).toInt();
}

QString addCenterTerminal(WorkspaceLayout &layout)
{
    const QString id = layout.addProjectTile(QStringLiteral("terminal"), QStringLiteral("C:/work"));
    if (id.isEmpty()) return {};
    static int sessionSerial = 0;
    layout.setTileSessionId(id, QStringLiteral("session-%1").arg(++sessionSerial));
    return id;
}

bool centerColumnsContiguous(const WorkspaceLayout &layout, int columnCount)
{
    QSet<int> columns;
    for (int row = 0; row < layout.rowCount(); ++row) {
        const QModelIndex idx = layout.index(row, 0);
        if (idx.data(WorkspaceLayout::ZoneRole).toString() == QStringLiteral("center"))
            columns.insert(idx.data(WorkspaceLayout::ColumnRole).toInt());
    }
    for (int column = 0; column < columnCount; ++column) {
        if (!columns.contains(column)) return false;
    }
    return columns.size() == columnCount;
}

int occupiedCenterWidth(const WorkspaceLayout &layout)
{
    int sum = 0;
    for (const QVariant &width : layout.centerColumnWidths()) sum += width.toInt();
    return sum;
}

QStringList tilePlacements(const WorkspaceLayout &layout)
{
    QStringList placements;
    for (int row = 0; row < layout.rowCount(); ++row) {
        const QModelIndex idx = layout.index(row, 0);
        placements.append(QStringLiteral("%1 %2 %3 %4+%5 %6")
                              .arg(idx.data(WorkspaceLayout::IdRole).toString(),
                                   idx.data(WorkspaceLayout::KindRole).toString(),
                                   idx.data(WorkspaceLayout::ZoneRole).toString())
                              .arg(idx.data(WorkspaceLayout::RowRole).toInt())
                              .arg(idx.data(WorkspaceLayout::RowSpanRole).toInt())
                              .arg(idx.data(WorkspaceLayout::ColumnRole).toInt()));
    }
    placements.sort();
    return placements;
}

} // namespace

class WorkspaceLayoutTest final : public QObject {
    Q_OBJECT

private slots:
    void defaultHasProjectManagerOnLeft();
    void fourthTileCompletesTwoByTwo();
    void insertUpperSplitsFullColumn();
    void roundTripsJsonWithTwoByTwo();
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
    QCOMPARE(roleInt(layout, id, WorkspaceLayout::RowRole), 0);
    QCOMPARE(roleInt(layout, id, WorkspaceLayout::RowSpanRole), 2);
    QCOMPARE(roleInt(layout, id, WorkspaceLayout::ColumnRole), 0);
    QVERIFY(layout.leftWidth() >= kMinLeftWidth);
    QVERIFY(layout.centerColumnWidths().isEmpty());

    QCOMPARE(layout.addProjectTile(QStringLiteral("projects"), QStringLiteral("C:/work")), QString());
    QCOMPARE(layout.showProjectsTile(), id);
    QCOMPARE(layout.addProjectTile(QStringLiteral("files"), QStringLiteral("C:/work")), QString());
    QCOMPARE(layout.addProjectTile(QStringLiteral("not-a-kind"), QStringLiteral("C:/work")), QString());
    QCOMPARE(layout.rowCount(), 1);
}

void WorkspaceLayoutTest::fourthTileCompletesTwoByTwo()
{
    WorkspaceLayout layout;
    addCenterTerminal(layout);
    addCenterTerminal(layout);
    const QString third = addCenterTerminal(layout);
    const QString fourth = addCenterTerminal(layout);
    QCOMPARE(layout.rowCount(), 5);
    QCOMPARE(roleInt(layout, third, WorkspaceLayout::RowSpanRole), 1);
    QCOMPARE(roleInt(layout, third, WorkspaceLayout::RowRole), 0);
    QCOMPARE(roleInt(layout, third, WorkspaceLayout::ColumnRole), 1);
    QCOMPARE(roleInt(layout, fourth, WorkspaceLayout::RowRole), 1);
    QCOMPARE(roleInt(layout, fourth, WorkspaceLayout::RowSpanRole), 1);
    QCOMPARE(roleInt(layout, fourth, WorkspaceLayout::ColumnRole), 1);

    QVERIFY(layout.setLeftWidth(250, 1600));
    QCOMPARE(layout.leftWidth(), 250);
    QVERIFY(layout.rightCollapsed());
    QCOMPARE(occupiedCenterWidth(layout), 1350);
    QVERIFY(layout.setSideCollapsed(QStringLiteral("right"), false));
    QCOMPARE(layout.rightWidth(), kDefaultRightWidth);
    QVERIFY(layout.setRightWidth(240, 1600));
    QCOMPARE(occupiedCenterWidth(layout), 1110);
    QVERIFY(layout.setRightPage(QStringLiteral("diff")));
    QCOMPARE(layout.rightPage(), QStringLiteral("diff"));
    QVERIFY(!layout.setRightPage(QStringLiteral("bogus")));
    QVERIFY(layout.setSideCollapsed(QStringLiteral("right"), true));
    QCOMPARE(layout.rightWidth(), 0);
}

void WorkspaceLayoutTest::insertUpperSplitsFullColumn()
{
    {
        WorkspaceLayout layout;
        const QString first = addCenterTerminal(layout);
        const QString second = addCenterTerminal(layout);
        QVERIFY(layout.insertCenterTile(second, 1, WorkspaceLayout::DropColumn));
        QVERIFY(layout.insertCenterTile(second, 0, WorkspaceLayout::DropUpper));
        QCOMPARE(roleInt(layout, second, WorkspaceLayout::ColumnRole), 0);
        QCOMPARE(roleInt(layout, second, WorkspaceLayout::RowRole), 0);
        QCOMPARE(roleInt(layout, second, WorkspaceLayout::RowSpanRole), 1);
        QCOMPARE(roleInt(layout, first, WorkspaceLayout::ColumnRole), 0);
        QCOMPARE(roleInt(layout, first, WorkspaceLayout::RowRole), 1);
        QCOMPARE(roleInt(layout, first, WorkspaceLayout::RowSpanRole), 1);
        QCOMPARE(layout.centerColumnWidths().size(), 1);
    }
    {
        WorkspaceLayout layout;
        const QString top = addCenterTerminal(layout);
        const QString bottom = addCenterTerminal(layout);
        const QString extra = addCenterTerminal(layout);
        QVERIFY(layout.insertCenterTile(extra, 0, WorkspaceLayout::DropUpper));
        QCOMPARE(roleInt(layout, extra, WorkspaceLayout::ColumnRole), 0);
        QCOMPARE(roleInt(layout, extra, WorkspaceLayout::RowRole), 0);
        QCOMPARE(roleInt(layout, bottom, WorkspaceLayout::ColumnRole), 0);
        QCOMPARE(roleInt(layout, bottom, WorkspaceLayout::RowRole), 1);
        QCOMPARE(roleInt(layout, top, WorkspaceLayout::ColumnRole), 1);
        QCOMPARE(roleInt(layout, top, WorkspaceLayout::RowSpanRole), 2);
        QVERIFY(layout.insertCenterTile(extra, 2, WorkspaceLayout::DropRight));
        QVERIFY(centerColumnsContiguous(layout, int(layout.centerColumnWidths().size())));
    }
}

void WorkspaceLayoutTest::roundTripsJsonWithTwoByTwo()
{
    WorkspaceLayout layout;
    addCenterTerminal(layout);
    addCenterTerminal(layout);
    addCenterTerminal(layout);
    addCenterTerminal(layout);
    QVERIFY(layout.setLeftWidth(280, 1200));
    QVERIFY(layout.setCenterRowRatio(0, 0.4));
    QVERIFY(layout.setCenterRowRatio(1, 0.35));
    const QString json = layout.toJson();
    const QJsonObject root = QJsonDocument::fromJson(json.toUtf8()).object();
    QCOMPARE(root.value(QStringLiteral("v")).toInt(), 4);

    WorkspaceLayout restored;
    QVERIFY(restored.restoreFromJson(json));
    QVERIFY(restored.previewViewport(1200, kDefaultCenterHeight));
    restored.commitViewport();
    QCOMPARE(restored.rowCount(), layout.rowCount());
    QCOMPARE(restored.leftWidth(), layout.leftWidth());
    QCOMPARE(restored.centerRowRatio(0), layout.centerRowRatio(0));
    QCOMPARE(restored.centerRowRatio(1), layout.centerRowRatio(1));
    QCOMPARE(restored.centerColumnWidths().size(), layout.centerColumnWidths().size());
    QCOMPARE(tilePlacements(restored), tilePlacements(layout));
}

void WorkspaceLayoutTest::restoreRejectsMalformedJson()
{
    WorkspaceLayout layout;
    const QString editor = layout.addProjectTile(QStringLiteral("editor"), QStringLiteral("C:/work"));
    QCOMPARE(layout.rowCount(), 2);
    QVERIFY(!layout.restoreFromJson(QStringLiteral("not-json")));
    QCOMPARE(layout.rowCount(), 2);
    QCOMPARE(roleString(layout, editor, WorkspaceLayout::KindRole), QStringLiteral("editor"));
    QVERIFY(!layout.restoreFromJson(QStringLiteral("{\"v\":4,\"tiles\":[{}]}")));
    QCOMPARE(layout.rowCount(), 2);
}

namespace spantui::test {
std::unique_ptr<QObject> createWorkspaceLayoutTest()
{
    return std::make_unique<WorkspaceLayoutTest>();
}
} // namespace spantui::test

#include "workspace_layout_test.moc"
