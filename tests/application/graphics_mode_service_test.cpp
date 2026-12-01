#include "application/graphics_mode_service.h"
#include "application/preferences.h"
#include "platform/diagnostics/graphics_startup.h"

#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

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

namespace spantui::test {
std::unique_ptr<QObject> createGraphicsModeServiceTest()
{
    return std::make_unique<GraphicsModeServiceTest>();
}
} // namespace spantui::test

#include "graphics_mode_service_test.moc"
