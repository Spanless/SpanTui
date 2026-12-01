#include "application/preferences.h"
#include "workspace/session_model.h"

#include <QColor>
#include <QFileInfo>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using span::application::AppearanceSettings;
using span::application::Preferences;
using span::application::SettingsStore;
using span::application::TerminalSettings;

namespace {

bool openAt(Preferences &preferences, const QString &databasePath,
            SettingsStore::Mode mode = SettingsStore::Mode::Workspace, SessionModel *sessions = nullptr)
{
    preferences.store.setDatabasePathForTesting(databasePath);
    preferences.store.setSessionModel(sessions);
    return preferences.open(mode);
}

void seedSetting(const QString &databasePath, const QString &connectionName, const QString &key, const QString &value)
{
    {
        QSqlDatabase database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
        database.setDatabaseName(databasePath);
        QVERIFY(database.open());
        QSqlQuery query(database);
        query.prepare(QStringLiteral("insert or replace into settings(key, value) values(?, ?)"));
        query.addBindValue(key);
        query.addBindValue(value);
        QVERIFY(query.exec());
        database.close();
    }
    QSqlDatabase::removeDatabase(connectionName);
}

} // namespace

class SettingsTest final : public QObject {
    Q_OBJECT

private slots:
    void readOnlyPreferencesDoNotCreateDatabase();
    void readOnlyPreferencesDoNotMutateWorkspace();
    void restoresPerProjectActiveSessionAcrossRestart();
    void recoversFromCorruptStoredColorSchemes();
};

void SettingsTest::readOnlyPreferencesDoNotCreateDatabase()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString databasePath = dir.filePath(QStringLiteral("missing-parent/state.db"));

    {
        Preferences preferences;
        QVERIFY(openAt(preferences, databasePath, SettingsStore::Mode::ReadOnly));
        QCOMPARE(preferences.appearance.themeMode(), QStringLiteral("system"));
        preferences.appearance.setThemeMode(QStringLiteral("dark"));
        preferences.store.saveNow();
    }

    QVERIFY(!QFileInfo::exists(databasePath));
    QVERIFY(!QFileInfo::exists(QFileInfo(databasePath).absolutePath()));
}

void SettingsTest::readOnlyPreferencesDoNotMutateWorkspace()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString databasePath = dir.filePath(QStringLiteral("state.db"));

    {
        SessionModel sessions;
        Preferences workspace;
        QVERIFY(openAt(workspace, databasePath, SettingsStore::Mode::Workspace, &sessions));
        workspace.appearance.setThemeMode(QStringLiteral("dark"));
        sessions.addSession(QStringLiteral("shell"), dir.path(), dir.path());
        workspace.store.saveNow();
    }

    {
        Preferences terminalPreferences;
        QVERIFY(openAt(terminalPreferences, databasePath, SettingsStore::Mode::ReadOnly));
        QCOMPARE(terminalPreferences.appearance.themeMode(), QStringLiteral("dark"));
        terminalPreferences.appearance.setThemeMode(QStringLiteral("light"));
        terminalPreferences.store.saveNow();
    }

    SessionModel sessions;
    Preferences reloaded;
    QVERIFY(openAt(reloaded, databasePath, SettingsStore::Mode::Workspace, &sessions));
    QCOMPARE(reloaded.appearance.themeMode(), QStringLiteral("dark"));
    QCOMPARE(sessions.rowCount(), 1);
}

void SettingsTest::restoresPerProjectActiveSessionAcrossRestart()
{
    QTemporaryDir first;
    QTemporaryDir second;
    QVERIFY(first.isValid());
    QVERIFY(second.isValid());
    const QString databasePath = first.filePath(QStringLiteral("state.db"));
    QString firstProjectActive;
    QString secondProjectActive;

    {
        SessionModel sessions;
        Preferences preferences;
        QVERIFY(openAt(preferences, databasePath, SettingsStore::Mode::Workspace, &sessions));
        const QString a1 = sessions.addSession(QStringLiteral("a1"), first.path(), first.path());
        sessions.addSession(QStringLiteral("a2"), first.path(), first.path());
        sessions.addSession(QStringLiteral("b1"), second.path(), second.path());
        const QString b2 = sessions.addSession(QStringLiteral("b2"), second.path(), second.path());
        sessions.activateById(a1);
        sessions.activateById(b2);
        sessions.activateById(a1);
        firstProjectActive = a1;
        secondProjectActive = b2;
        preferences.appearance.setThemeMode(QStringLiteral("dark"));
        preferences.appearance.setLanguage(QStringLiteral("en"));
        preferences.appearance.setUiFontSize(15);
        preferences.store.saveWindowGeometry(120, 80, 1320, 820, false);
        preferences.store.saveNow();
        QVERIFY(preferences.store.saveSessionsNow());
    }

    {
        SessionModel sessions;
        Preferences preferences;
        QVERIFY(openAt(preferences, databasePath, SettingsStore::Mode::Workspace, &sessions));
        QCOMPARE(sessions.rowCount(), 4);
        QCOMPARE(sessions.activeSessionId(), firstProjectActive);
        QCOMPARE(sessions.activeIndexForProject(first.path()), sessions.indexForSessionId(firstProjectActive));
        QCOMPARE(sessions.activeIndexForProject(second.path()), sessions.indexForSessionId(secondProjectActive));
        QCOMPARE(preferences.appearance.themeMode(), QStringLiteral("dark"));
        QCOMPARE(preferences.appearance.language(), QStringLiteral("en"));
        QCOMPARE(preferences.appearance.uiFontSize(), 15);
        QCOMPARE(preferences.store.windowGeometry(), QRect(120, 80, 1320, 820));
        QVERIFY(!preferences.store.windowMaximized());

        // Atomic batch rollback when any window geometry key write fails.
        const QString blocker = QStringLiteral("geometry_blocker");
        {
            QSqlDatabase database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), blocker);
            database.setDatabaseName(databasePath);
            QVERIFY(database.open());
            QSqlQuery query(database);
            QVERIFY(query.exec(QStringLiteral("create trigger block_maximized before insert on settings "
                                              "when new.key = 'window.maximized' "
                                              "begin select raise(abort, 'blocked'); end")));
            QVERIFY(query.exec(QStringLiteral("create trigger block_maximized_update before update on settings "
                                              "when new.key = 'window.maximized' "
                                              "begin select raise(abort, 'blocked'); end")));
            database.close();
        }
        QSqlDatabase::removeDatabase(blocker);

        QSignalSpy errors(&preferences.store, &SettingsStore::errorOccurred);
        preferences.store.saveWindowGeometry(10, 20, 640, 480, true);
        QVERIFY(!errors.isEmpty());
        QCOMPARE(preferences.store.persistenceQueueDepth(), 1);
    }

    Preferences reloaded;
    QVERIFY(openAt(reloaded, databasePath));
    QCOMPARE(reloaded.store.windowGeometry(), QRect(120, 80, 1320, 820));
    QVERIFY(!reloaded.store.windowMaximized());
}

void SettingsTest::recoversFromCorruptStoredColorSchemes()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString databasePath = dir.filePath(QStringLiteral("state.db"));
    {
        Preferences preferences;
        QVERIFY(openAt(preferences, databasePath));
    }

    const QString validScheme = QStringLiteral("{\"foreground\":\"#ff000000\",\"background\":\"#ff0c0c0c\","
                                               "\"cursor\":\"#ffffffff\",\"selection\":\"#ffffffff\","
                                               "\"ansi\":[\"#0c0c0c\",\"#c50f1f\",\"#13a10e\",\"#c19c00\","
                                               "\"#0037da\",\"#881798\",\"#3a96dd\",\"#cccccc\","
                                               "\"#767676\",\"#e74856\",\"#16c60c\",\"#f9f1a5\","
                                               "\"#3b78ff\",\"#b4009e\",\"#61d6d6\",\"#f2f2f2\"]}");
    seedSetting(databasePath, QStringLiteral("corrupt_scheme_seed"), QStringLiteral("terminal.colorSchemes"),
                QStringLiteral("{\"Good\":%1,\"Bad\":{\"foreground\":\"nope\"}}").arg(validScheme));
    seedSetting(databasePath, QStringLiteral("missing_slot_seed"), QStringLiteral("terminal.colorSchemeDark"),
                QStringLiteral("Workbench"));

    Preferences preferences;
    QVERIFY(openAt(preferences, databasePath));
    const TerminalSettings &reloaded = preferences.terminal;

    QCOMPARE(reloaded.colorSchemeDark(), QStringLiteral("Span Dark"));
    QCOMPARE(reloaded.colorScheme(QStringLiteral("Good")).value(QStringLiteral("background")).value<QColor>(),
             QColor(QStringLiteral("#0c0c0c")));
    QCOMPARE(reloaded.colorScheme(QStringLiteral("Bad")), QVariantMap());
}

namespace spantui::test {
std::unique_ptr<QObject> createSettingsTest()
{
    return std::make_unique<SettingsTest>();
}
} // namespace spantui::test

#include "settings_test.moc"
