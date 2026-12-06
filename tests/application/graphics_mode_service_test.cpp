#include "application/git_commit_diff_row_model.h"
#include "application/git_commit_graph_item.h"
#include "application/git_history_filter_model.h"
#include "application/git_refs_list_model.h"
#include "application/graphics_mode_service.h"
#include "application/pixel_snap.h"
#include "application/preferences.h"
#include "platform/diagnostics/graphics_startup.h"
#include "platform/graphics_adapter.h"

#include <QFile>
#include <QMetaObject>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <cmath>
#include <memory>

using span::application::GraphicsModeService;
using span::application::Preferences;
using span::platform::diagnostics::GraphicsStartupWatch;

namespace {

std::unique_ptr<Preferences> openState(const QString &databasePath)
{
    auto state = std::make_unique<Preferences>();
    state->store.setDatabasePathForTesting(databasePath);
    if (!state->open(span::application::SettingsStore::Mode::Workspace)) return nullptr;
    return state;
}

} // namespace

class GraphicsModeServiceTest final : public QObject {
    Q_OBJECT

private slots:
    void storedSoftwareAppliesAtNextStart();
    void interruptedStartStoresSoftware();
    void startMarkerLivesUntilCleanExit();
    void gitHistoryFilterModelMatchesFieldsAndMapsIndices();
    void gitCommitDiffRowModelGroupsCollapsesAndUpdatesInPlace();
    void gitRefsListModelSectionsFiltersAndJoinsWorktrees();
    void gitCommitGraphDefersHiddenIndexAndTracesPath();
    void pixelSnapRealignsOnlyWhenDirty();
    void graphicsEnvironmentDefaultsRespectOverrides();
};

void GraphicsModeServiceTest::storedSoftwareAppliesAtNextStart()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString databasePath = dir.filePath(QStringLiteral("state.db"));
    {
        const auto state = openState(databasePath);
        QVERIFY(state);
        GraphicsModeService graphics(&state->workspace, false, false);
        QSignalSpy modeChanged(&graphics, &GraphicsModeService::modeChanged);
        graphics.setMode(QStringLiteral("software"));
        QCOMPARE(modeChanged.count(), 1);
        QCOMPARE(state->workspace.renderMode(), QStringLiteral("software"));
        QVERIFY(!graphics.softwareActive());
        QVERIFY(graphics.restartRequired());
        state->store.saveNow();
    }
    const auto state = openState(databasePath);
    QVERIFY(state);
    GraphicsModeService graphics(&state->workspace, false, false);
    QVERIFY(graphics.softwareActive());
    QCOMPARE(graphics.softwareReason(), QStringLiteral("setting"));
    QVERIFY(!graphics.restartRequired());

    graphics.setMode(QStringLiteral("auto"));
    QVERIFY(graphics.restartRequired());
}

void GraphicsModeServiceTest::interruptedStartStoresSoftware()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString databasePath = dir.filePath(QStringLiteral("state.db"));
    {
        const auto state = openState(databasePath);
        QVERIFY(state);
        GraphicsModeService graphics(&state->workspace, false, true);
        QVERIFY(graphics.softwareActive());
        QCOMPARE(graphics.softwareReason(), QStringLiteral("interruptedStart"));
        QCOMPARE(graphics.mode(), QStringLiteral("software"));
        QVERIFY(!graphics.restartRequired());
        QVERIFY(!graphics.fallbackNotice().isEmpty());
    }
    const auto state = openState(databasePath);
    QVERIFY(state);
    QCOMPARE(state->workspace.renderMode(), QStringLiteral("software"));
    const GraphicsModeService graphics(&state->workspace, false, false);
    QCOMPARE(graphics.softwareReason(), QStringLiteral("setting"));
    QVERIFY(graphics.fallbackNotice().isEmpty());
}

void GraphicsModeServiceTest::startMarkerLivesUntilCleanExit()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString marker = dir.filePath(QStringLiteral("SpanTui.graphics-start"));
    {
        GraphicsStartupWatch watch(marker);
        QVERIFY(!watch.previousStartInterrupted());
        watch.begin();
        QVERIFY(QFile::exists(marker));
    }
    QVERIFY(!QFile::exists(marker));

    {
        QFile left(marker);
        QVERIFY(left.open(QIODevice::WriteOnly));
    }
    GraphicsStartupWatch next(marker);
    QVERIFY(next.previousStartInterrupted());
}

void GraphicsModeServiceTest::gitHistoryFilterModelMatchesFieldsAndMapsIndices()
{
    GitItemModel source;
    source.reset({
        QVariantMap{
            {QStringLiteral("hash"), QStringLiteral("1111111aaaaaaaa")},
            {QStringLiteral("shortHash"), QStringLiteral("1111111")},
            {QStringLiteral("subject"), QStringLiteral("Fix terminal resize flicker")},
            {QStringLiteral("author"), QStringLiteral("Alice")},
            {QStringLiteral("decorations"),
             QVariantList{QVariantMap{{QStringLiteral("label"), QStringLiteral("main")},
                                      {QStringLiteral("kind"), QStringLiteral("local")},
                                      {QStringLiteral("head"), true}}}},
        },
        QVariantMap{
            {QStringLiteral("hash"), QStringLiteral("2222222bbbbbbbb")},
            {QStringLiteral("shortHash"), QStringLiteral("2222222")},
            {QStringLiteral("subject"), QStringLiteral("Add diff viewer")},
            {QStringLiteral("author"), QStringLiteral("Bob")},
            {QStringLiteral("decorations"),
             QVariantList{QVariantMap{{QStringLiteral("label"), QStringLiteral("v1.0.0")},
                                      {QStringLiteral("kind"), QStringLiteral("tag")},
                                      {QStringLiteral("head"), false}}}},
        },
        QVariantMap{
            {QStringLiteral("hash"), QStringLiteral("3333333cccccccc")},
            {QStringLiteral("shortHash"), QStringLiteral("3333333")},
            {QStringLiteral("subject"), QStringLiteral("Initial commit")},
            {QStringLiteral("author"), QStringLiteral("Carol")},
            {QStringLiteral("decorations"), QVariantList{}},
        },
    });

    GitHistoryFilterModel proxy;
    QSignalSpy countSpy(&proxy, &GitHistoryFilterModel::countChanged);
    proxy.setSourceHistory(&source);
    QCOMPARE(proxy.count(), 3);
    QVERIFY(!proxy.filtering());
    QCOMPARE(proxy.rowOfHash(QStringLiteral("2222222bbbbbbbb")), 1);

    proxy.setQuery(QStringLiteral("   "));
    QVERIFY(!proxy.filtering());
    QCOMPARE(proxy.count(), 3);

    proxy.setQuery(QStringLiteral("bob"));
    QVERIFY(proxy.filtering());
    QCOMPARE(proxy.count(), 1);
    QCOMPARE(proxy.itemAt(0).value(QStringLiteral("shortHash")).toString(), QStringLiteral("2222222"));
    QCOMPARE(proxy.sourceRowForProxyRow(0), 1);
    QCOMPARE(proxy.proxyRowForSourceRow(1), 0);
    QCOMPARE(proxy.proxyRowForSourceRow(0), -1);
    QCOMPARE(proxy.rowOfHash(QStringLiteral("2222222bbbbbbbb")), 0);
    QCOMPARE(proxy.rowOfHash(QStringLiteral("1111111aaaaaaaa")), -1);
    QCOMPARE(proxy.sourceRowOfHash(QStringLiteral("1111111aaaaaaaa")), 0);

    proxy.setQuery(QStringLiteral("v1.0.0"));
    QCOMPARE(proxy.count(), 1);
    QCOMPARE(proxy.sourceRowForProxyRow(0), 1);

    proxy.setQuery(QStringLiteral("3333333"));
    QCOMPARE(proxy.count(), 1);
    QCOMPARE(proxy.sourceRowForProxyRow(0), 2);

    source.append({QVariantMap{
        {QStringLiteral("hash"), QStringLiteral("4444444dddddddd")},
        {QStringLiteral("shortHash"), QStringLiteral("4444444")},
        {QStringLiteral("subject"), QStringLiteral("Backport 3333333 fix")},
        {QStringLiteral("author"), QStringLiteral("Dana")},
        {QStringLiteral("decorations"), QVariantList{}},
    }});
    QCOMPARE(proxy.count(), 2);
    QVERIFY(countSpy.count() >= 3);

    proxy.setQuery(QString());
    QVERIFY(!proxy.filtering());
    QCOMPARE(proxy.count(), 4);
}

void GraphicsModeServiceTest::gitCommitGraphDefersHiddenIndexAndTracesPath()
{
    GitItemModel source;
    GitHistoryFilterModel proxy;
    proxy.setSourceHistory(&source);

    QQuickWindow window;
    GitCommitGraphItem graph(window.contentItem());
    graph.setRowHeight(30.0);
    graph.setWidth(120.0);
    graph.setHeight(300.0);
    graph.setVisible(false);
    graph.setModel(&proxy);

    source.reset({
        QVariantMap{
            {QStringLiteral("hash"), QStringLiteral("aaa")},
            {QStringLiteral("parents"), QStringList{QStringLiteral("ccc")}},
            {QStringLiteral("nodeLane"), 0},
            {QStringLiteral("laneCount"), 2},
        },
        QVariantMap{
            {QStringLiteral("hash"), QStringLiteral("bbb")},
            {QStringLiteral("parents"), QStringList{QStringLiteral("ccc")}},
            {QStringLiteral("nodeLane"), 1},
            {QStringLiteral("laneCount"), 2},
        },
        QVariantMap{
            {QStringLiteral("hash"), QStringLiteral("ccc")},
            {QStringLiteral("parents"), QStringList{}},
            {QStringLiteral("nodeLane"), 0},
            {QStringLiteral("laneCount"), 1},
        },
    });
    QVERIFY(graph.isIndexDirty());
    QCOMPARE(graph.laneMax(), 1);

    graph.setVisible(true);
    QVERIFY(!graph.isIndexDirty());
    QCOMPARE(graph.laneMax(), 2);
    QVERIFY(graph.graphWidth() > 24.0);

    graph.setSelectedHash(QStringLiteral("aaa"));
    QVERIFY(graph.pathActive());
    QVERIFY(graph.isRowOnPath(QStringLiteral("aaa")));
    QVERIFY(!graph.isRowOnPath(QStringLiteral("bbb")));
    QVERIFY(graph.isRowOnPath(QStringLiteral("ccc")));

    graph.setHoverActive(true);
    graph.setHoverPosition(QPointF(graph.laneX(1), 45.0));
    QCOMPARE(graph.hoveredHash(), QStringLiteral("bbb"));
    QCOMPARE(graph.hotRow(), 1);
    QVERIFY(graph.isRowOnPath(QStringLiteral("bbb")));
    QVERIFY(!graph.isRowOnPath(QStringLiteral("aaa")));
    QVERIFY(graph.isRowOnPath(QStringLiteral("ccc")));

    proxy.setQuery(QStringLiteral("aaa"));
    QVERIFY(!graph.pathActive());
    QCOMPARE(graph.graphWidth(), 24.0);
}

void GraphicsModeServiceTest::pixelSnapRealignsOnlyWhenDirty()
{
    QQuickWindow window;
    QQuickItem host(window.contentItem());
    host.setPosition(QPointF(10.17, 20.63));
    QQuickItem child(&host);
    child.setPosition(QPointF(0.0, 0.0));

    PixelSnap snap(&child);
    snap.setItem(&child);

    const qreal dpr = window.effectiveDevicePixelRatio();
    const auto verifySnapped = [&](const QPointF &sceneOrigin) {
        const QPointF aligned = sceneOrigin + snap.offset();
        QVERIFY2(std::abs(aligned.x() * dpr - std::round(aligned.x() * dpr)) < 1e-3,
                 qPrintable(QStringLiteral("x=%1 dpr=%2").arg(aligned.x()).arg(dpr)));
        QVERIFY2(std::abs(aligned.y() * dpr - std::round(aligned.y() * dpr)) < 1e-3,
                 qPrintable(QStringLiteral("y=%1 dpr=%2").arg(aligned.y()).arg(dpr)));
    };
    verifySnapped(QPointF(10.17, 20.63));

    const quint64 initialCount = snap.realignCountForTesting();
    for (int i = 0; i < 5; ++i) QVERIFY(QMetaObject::invokeMethod(&window, "afterAnimating"));
    QCOMPARE(snap.realignCountForTesting(), initialCount);

    host.setPosition(QPointF(15.29, 8.41));
    QVERIFY(QMetaObject::invokeMethod(&window, "afterAnimating"));
    QCOMPARE(snap.realignCountForTesting(), initialCount + 1);
    verifySnapped(QPointF(15.29, 8.41));

    QVERIFY(QMetaObject::invokeMethod(&window, "afterAnimating"));
    QCOMPARE(snap.realignCountForTesting(), initialCount + 1);

    QQuickItem otherHost(window.contentItem());
    otherHost.setPosition(QPointF(4.37, 9.73));
    child.setParentItem(&otherHost);
    QVERIFY(QMetaObject::invokeMethod(&window, "afterAnimating"));
    QCOMPARE(snap.realignCountForTesting(), initialCount + 2);
    verifySnapped(QPointF(4.37, 9.73));

    child.setVisible(false);
    otherHost.setPosition(QPointF(2.19, 6.83));
    QVERIFY(QMetaObject::invokeMethod(&window, "afterAnimating"));
    QCOMPARE(snap.realignCountForTesting(), initialCount + 2);

    child.setVisible(true);
    QVERIFY(QMetaObject::invokeMethod(&window, "afterAnimating"));
    QCOMPARE(snap.realignCountForTesting(), initialCount + 3);
    verifySnapped(QPointF(2.19, 6.83));
}

void GraphicsModeServiceTest::gitCommitDiffRowModelGroupsCollapsesAndUpdatesInPlace()
{
    GitItemModel source;
    source.reset({
        QVariantMap{{QStringLiteral("path"), QStringLiteral("src/b.cpp")},
                    {QStringLiteral("oldPath"), QString()},
                    {QStringLiteral("status"), QStringLiteral("modified")},
                    {QStringLiteral("additions"), 12},
                    {QStringLiteral("deletions"), 3},
                    {QStringLiteral("binary"), false}},
        QVariantMap{{QStringLiteral("path"), QStringLiteral("README.md")},
                    {QStringLiteral("oldPath"), QString()},
                    {QStringLiteral("status"), QStringLiteral("added")},
                    {QStringLiteral("additions"), 5},
                    {QStringLiteral("deletions"), 0},
                    {QStringLiteral("binary"), false}},
        QVariantMap{{QStringLiteral("path"), QStringLiteral("src/a.cpp")},
                    {QStringLiteral("oldPath"), QStringLiteral("src/old_a.cpp")},
                    {QStringLiteral("status"), QStringLiteral("renamed")},
                    {QStringLiteral("additions"), 1},
                    {QStringLiteral("deletions"), 2},
                    {QStringLiteral("binary"), false}},
    });

    GitCommitDiffRowModel rows;
    rows.setSourceModel(&source);
    QCOMPARE(rows.count(), 3);
    QCOMPARE(rows.fileCount(), 3);
    QCOMPARE(rows.totalAdditions(), 18);
    QCOMPARE(rows.totalDeletions(), 5);
    QCOMPARE(rows.data(rows.index(1, 0), GitCommitDiffRowModel::DirPathRole).toString(), QString());
    QVERIFY(!rows.data(rows.index(1, 0), GitCommitDiffRowModel::IsHeaderRole).toBool());

    rows.setGrouped(true);
    QCOMPARE(rows.count(), 5);
    QVERIFY(rows.data(rows.index(0, 0), GitCommitDiffRowModel::IsHeaderRole).toBool());
    QCOMPARE(rows.data(rows.index(0, 0), GitCommitDiffRowModel::DirPathRole).toString(), QString());
    QCOMPARE(rows.data(rows.index(0, 0), GitCommitDiffRowModel::AdditionsRole).toInt(), 5);
    QCOMPARE(rows.data(rows.index(1, 0), GitCommitDiffRowModel::FilePathRole).toString(), QStringLiteral("README.md"));
    QVERIFY(rows.data(rows.index(2, 0), GitCommitDiffRowModel::IsHeaderRole).toBool());
    QCOMPARE(rows.data(rows.index(2, 0), GitCommitDiffRowModel::DirPathRole).toString(), QStringLiteral("src"));
    QCOMPARE(rows.data(rows.index(2, 0), GitCommitDiffRowModel::AdditionsRole).toInt(), 13);
    QCOMPARE(rows.data(rows.index(2, 0), GitCommitDiffRowModel::DeletionsRole).toInt(), 5);
    QCOMPARE(rows.data(rows.index(3, 0), GitCommitDiffRowModel::FilePathRole).toString(), QStringLiteral("src/a.cpp"));
    QCOMPARE(rows.data(rows.index(4, 0), GitCommitDiffRowModel::FilePathRole).toString(), QStringLiteral("src/b.cpp"));

    QSignalSpy resetSpy(&rows, &QAbstractItemModel::modelReset);
    QSignalSpy removedSpy(&rows, &QAbstractItemModel::rowsRemoved);
    QSignalSpy insertedSpy(&rows, &QAbstractItemModel::rowsInserted);
    QSignalSpy changedSpy(&rows, &QAbstractItemModel::dataChanged);

    rows.togglePath(QStringLiteral("src/a.cpp"));
    QVERIFY(rows.anyExpanded());
    QVERIFY(rows.data(rows.index(3, 0), GitCommitDiffRowModel::ExpandedRole).toBool());
    QCOMPARE(resetSpy.count(), 0);

    rows.toggleDir(QStringLiteral("src"));
    QVERIFY(rows.isDirCollapsed(QStringLiteral("src")));
    QCOMPARE(rows.count(), 3);
    QCOMPARE(removedSpy.count(), 1);
    QCOMPARE(resetSpy.count(), 0);
    QVERIFY(!rows.data(rows.index(2, 0), GitCommitDiffRowModel::DirOpenRole).toBool());

    rows.toggleDir(QStringLiteral("src"));
    QVERIFY(!rows.isDirCollapsed(QStringLiteral("src")));
    QCOMPARE(rows.count(), 5);
    QCOMPARE(insertedSpy.count(), 1);
    QVERIFY(rows.data(rows.index(3, 0), GitCommitDiffRowModel::ExpandedRole).toBool());

    QVariantMap updated = source.itemAt(0);
    updated.insert(QStringLiteral("additions"), 20);
    source.setItem(0, updated);
    QCoreApplication::processEvents();
    QCOMPARE(resetSpy.count(), 0);
    QVERIFY(changedSpy.count() >= 1);
    QCOMPARE(rows.totalAdditions(), 26);
    QCOMPARE(rows.data(rows.index(2, 0), GitCommitDiffRowModel::AdditionsRole).toInt(), 21);

    rows.toggleDir(QStringLiteral("src"));
    rows.setAllExpanded(true);
    QVERIFY(!rows.isDirCollapsed(QStringLiteral("src")));
    QCOMPARE(rows.count(), 5);
    QVERIFY(rows.data(rows.index(1, 0), GitCommitDiffRowModel::ExpandedRole).toBool());
    QVERIFY(rows.data(rows.index(4, 0), GitCommitDiffRowModel::ExpandedRole).toBool());
    rows.setAllExpanded(false);
    QVERIFY(!rows.anyExpanded());

    rows.setActive(false);
    QVariantMap deferred = source.itemAt(1);
    deferred.insert(QStringLiteral("additions"), 99);
    source.setItem(1, deferred);
    QCoreApplication::processEvents();
    QCOMPARE(rows.totalAdditions(), 26);
    rows.setActive(true);
    QCOMPARE(rows.totalAdditions(), 120);
}

void GraphicsModeServiceTest::gitRefsListModelSectionsFiltersAndJoinsWorktrees()
{
    GitRepositoryService repo;
    repo.branches()->reset({
        QVariantMap{{QStringLiteral("fullRef"), QStringLiteral("refs/heads/main")},
                    {QStringLiteral("name"), QStringLiteral("main")},
                    {QStringLiteral("kind"), QStringLiteral("local")},
                    {QStringLiteral("group"), QStringLiteral("local")},
                    {QStringLiteral("objectId"), QStringLiteral("1111111")},
                    {QStringLiteral("current"), true},
                    {QStringLiteral("upstream"), QStringLiteral("origin/main")},
                    {QStringLiteral("hasUpstream"), true},
                    {QStringLiteral("upstreamGone"), false},
                    {QStringLiteral("ahead"), 2},
                    {QStringLiteral("behind"), 1}},
        QVariantMap{{QStringLiteral("fullRef"), QStringLiteral("refs/heads/feature/ui")},
                    {QStringLiteral("name"), QStringLiteral("feature/ui")},
                    {QStringLiteral("kind"), QStringLiteral("local")},
                    {QStringLiteral("group"), QStringLiteral("local")},
                    {QStringLiteral("objectId"), QStringLiteral("2222222")},
                    {QStringLiteral("current"), false}},
        QVariantMap{{QStringLiteral("fullRef"), QStringLiteral("refs/remotes/origin/main")},
                    {QStringLiteral("name"), QStringLiteral("origin/main")},
                    {QStringLiteral("kind"), QStringLiteral("remote")},
                    {QStringLiteral("group"), QStringLiteral("origin")},
                    {QStringLiteral("objectId"), QStringLiteral("3333333")}},
        QVariantMap{{QStringLiteral("fullRef"), QStringLiteral("refs/tags/v1.0.0")},
                    {QStringLiteral("name"), QStringLiteral("v1.0.0")},
                    {QStringLiteral("kind"), QStringLiteral("tag")},
                    {QStringLiteral("group"), QStringLiteral("tag")},
                    {QStringLiteral("objectId"), QStringLiteral("4444444")},
                    {QStringLiteral("commitId"), QStringLiteral("5555555")}},
    });
    repo.worktrees()->reset({
        QVariantMap{{QStringLiteral("path"), QStringLiteral("D:/repo")},
                    {QStringLiteral("displayPath"), QStringLiteral("D:\\repo")},
                    {QStringLiteral("name"), QStringLiteral("repo")},
                    {QStringLiteral("branch"), QStringLiteral("main")},
                    {QStringLiteral("head"), QStringLiteral("1111111")},
                    {QStringLiteral("headId"), QStringLiteral("1111111aaaa")},
                    {QStringLiteral("main"), true},
                    {QStringLiteral("current"), true}},
        QVariantMap{{QStringLiteral("path"), QStringLiteral("D:/repo-detached")},
                    {QStringLiteral("displayPath"), QStringLiteral("D:\\repo-detached")},
                    {QStringLiteral("name"), QStringLiteral("repo-detached")},
                    {QStringLiteral("branch"), QString()},
                    {QStringLiteral("head"), QStringLiteral("9999999")},
                    {QStringLiteral("headId"), QStringLiteral("9999999bbbb")},
                    {QStringLiteral("detached"), true},
                    {QStringLiteral("main"), false},
                    {QStringLiteral("current"), false}},
    });

    GitRefsListModel model;
    model.setRepository(&repo);
    model.ensureFresh();

    QVERIFY(model.hasRows());
    QCOMPARE(model.sectionRowCount(), 4);
    QCOMPARE(model.sectionGapCount(), 3);
    QCOMPARE(model.itemRowCount(), 6);
    QCOMPARE(model.count(), 10);

    QCOMPARE(model.data(model.index(0, 0), GitRefsListModel::RowKindRole).toString(), QStringLiteral("section"));
    QCOMPARE(model.data(model.index(0, 0), GitRefsListModel::SectionIdRole).toString(), QStringLiteral("local"));
    QVERIFY(!model.data(model.index(0, 0), GitRefsListModel::TopGapRole).toBool());

    QCOMPARE(model.data(model.index(1, 0), GitRefsListModel::RowKindRole).toString(), QStringLiteral("local"));
    QCOMPARE(model.data(model.index(1, 0), GitRefsListModel::NameRole).toString(), QStringLiteral("main"));
    QVERIFY(model.data(model.index(1, 0), GitRefsListModel::HasWorktreeRole).toBool());
    QCOMPARE(model.data(model.index(1, 0), GitRefsListModel::WorktreePathRole).toString(), QStringLiteral("D:/repo"));
    QCOMPARE(model.data(model.index(1, 0), GitRefsListModel::AheadRole).toInt(), 2);

    QCOMPARE(model.data(model.index(4, 0), GitRefsListModel::RowKindRole).toString(), QStringLiteral("worktree"));
    QVERIFY(model.data(model.index(4, 0), GitRefsListModel::CanOpenWorktreeRole).toBool());

    QCOMPARE(model.data(model.index(6, 0), GitRefsListModel::RowKindRole).toString(), QStringLiteral("remoteGroup"));
    QCOMPARE(model.data(model.index(7, 0), GitRefsListModel::RowKindRole).toString(), QStringLiteral("remote"));
    QCOMPARE(model.data(model.index(7, 0), GitRefsListModel::LeafNameRole).toString(), QStringLiteral("main"));

    QCOMPARE(model.data(model.index(9, 0), GitRefsListModel::RowKindRole).toString(), QStringLiteral("tag"));
    QCOMPARE(model.data(model.index(9, 0), GitRefsListModel::ObjectIdRole).toString(), QStringLiteral("5555555"));

    model.toggleRemoteGroup(QStringLiteral("origin"));
    QVERIFY(!model.isRemoteGroupExpanded(QStringLiteral("origin")));
    QCOMPARE(model.count(), 9);

    model.setLocalExpanded(false);
    QCOMPARE(model.count(), 7);

    model.setQuery(QStringLiteral("origin/main"));
    QVERIFY(model.filtering());
    QCOMPARE(model.count(), 3);
    QCOMPARE(model.data(model.index(2, 0), GitRefsListModel::LeafNameRole).toString(), QStringLiteral("main"));

    model.setQuery(QStringLiteral("no-such-ref"));
    QVERIFY(!model.hasRows());
    QCOMPARE(model.count(), 0);

    model.setQuery(QString());
    QVERIFY(!model.filtering());
    QCOMPARE(model.count(), 7);
}

void GraphicsModeServiceTest::graphicsEnvironmentDefaultsRespectOverrides()
{
    const bool hadVar = qEnvironmentVariableIsSet("QT_D3D_NO_VBLANK_THREAD");
    const QByteArray previous = qgetenv("QT_D3D_NO_VBLANK_THREAD");

    qunsetenv("QT_D3D_NO_VBLANK_THREAD");
    span::platform::configureGraphicsEnvironment();
#ifdef Q_OS_WIN
    QCOMPARE(qgetenv("QT_D3D_NO_VBLANK_THREAD"), QByteArray("1"));
#else
    QVERIFY(!qEnvironmentVariableIsSet("QT_D3D_NO_VBLANK_THREAD"));
#endif

    qputenv("QT_D3D_NO_VBLANK_THREAD", "0");
    span::platform::configureGraphicsEnvironment();
    QCOMPARE(qgetenv("QT_D3D_NO_VBLANK_THREAD"), QByteArray("0"));

    if (hadVar) {
        qputenv("QT_D3D_NO_VBLANK_THREAD", previous);
    } else {
        qunsetenv("QT_D3D_NO_VBLANK_THREAD");
    }
}

namespace spantui::test {
std::unique_ptr<QObject> createGraphicsModeServiceTest()
{
    return std::make_unique<GraphicsModeServiceTest>();
}
} // namespace spantui::test

#include "graphics_mode_service_test.moc"
