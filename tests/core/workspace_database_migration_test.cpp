#include "core/core_constants.h"
#include "core/workspace_database_migration.h"

#include <QSqlDatabase>
#include <QSqlQuery>
#include <QtTest>

#include <memory>

namespace {

QStringList tableColumns(QSqlDatabase &database, const QString &table)
{
    QStringList columns;
    QSqlQuery query(database);
    if (query.exec(QStringLiteral("pragma table_info(%1)").arg(table))) {
        while (query.next()) columns.push_back(query.value(1).toString());
    }
    return columns;
}

QStringList settingRows(QSqlDatabase &database)
{
    QStringList rows;
    QSqlQuery query(database);
    if (query.exec(QStringLiteral("select key, value from settings order by key"))) {
        while (query.next()) rows << query.value(0).toString() + QLatin1Char('=') + query.value(1).toString();
    }
    return rows;
}

int userVersion(QSqlDatabase &database)
{
    QSqlQuery query(database);
    return query.exec(QStringLiteral("pragma user_version")) && query.next() ? query.value(0).toInt() : -1;
}

} // namespace

class WorkspaceDatabaseMigrationTest final : public QObject {
    Q_OBJECT

private slots:
    void createsBaselineSchemaIdempotently();
    void upgradesExistingTablesWithoutTouchingRows();
    void versionNineRenamesSettingKeys();
    void failedUpgradeLeavesDatabaseUntouched();
};

void WorkspaceDatabaseMigrationTest::createsBaselineSchemaIdempotently()
{
    const QString connection = QStringLiteral("workspace_migration_fresh");
    {
        QSqlDatabase database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        database.setDatabaseName(QStringLiteral(":memory:"));
        QVERIFY(database.open());

        QString error;
        QVERIFY2(span::core::migrateWorkspaceDatabase(database, &error), qPrintable(error));
        QVERIFY2(span::core::migrateWorkspaceDatabase(database, &error), qPrintable(error));
        QCOMPARE(userVersion(database), span::core::kWorkspaceDatabaseVersion);

        QCOMPARE(tableColumns(database, QStringLiteral("settings")),
                 QStringList({QStringLiteral("key"), QStringLiteral("value")}));
        QCOMPARE(
            tableColumns(database, QStringLiteral("projects")),
            QStringList({QStringLiteral("id"), QStringLiteral("path"), QStringLiteral("name"),
                         QStringLiteral("last_opened"), QStringLiteral("expanded"), QStringLiteral("parent_path")}));
        QCOMPARE(tableColumns(database, QStringLiteral("sessions")),
                 QStringList({QStringLiteral("id"), QStringLiteral("project_path"), QStringLiteral("name"),
                              QStringLiteral("cwd"), QStringLiteral("active"), QStringLiteral("sort_order"),
                              QStringLiteral("shell_profile")}));
        QCOMPARE(
            tableColumns(database, QStringLiteral("document_tabs")),
            QStringList({QStringLiteral("path"), QStringLiteral("name"), QStringLiteral("cursor_position"),
                         QStringLiteral("sort_order"), QStringLiteral("active"), QStringLiteral("disk_mtime"),
                         QStringLiteral("utf8_bom"), QStringLiteral("owner_project"), QStringLiteral("owner_tile")}));
        QVERIFY(tableColumns(database, QStringLiteral("file_operations")).isEmpty());
        QCOMPARE(tableColumns(database, QStringLiteral("messages")),
                 QStringList({QStringLiteral("id"), QStringLiteral("kind"), QStringLiteral("title"),
                              QStringLiteral("body"), QStringLiteral("created_at"), QStringLiteral("read")}));
        QCOMPARE(
            tableColumns(database, QStringLiteral("remote_hosts")),
            QStringList({QStringLiteral("id"), QStringLiteral("name"), QStringLiteral("host"), QStringLiteral("port"),
                         QStringLiteral("user"), QStringLiteral("identity_file"), QStringLiteral("password"),
                         QStringLiteral("key_passphrase"), QStringLiteral("expanded"), QStringLiteral("sort_order")}));
        database.close();
    }
    QSqlDatabase::removeDatabase(connection);
}

void WorkspaceDatabaseMigrationTest::upgradesExistingTablesWithoutTouchingRows()
{
    const QString connection = QStringLiteral("workspace_migration_upgrade");
    {
        QSqlDatabase database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        database.setDatabaseName(QStringLiteral(":memory:"));
        QVERIFY(database.open());
        QSqlQuery query(database);
        QVERIFY(query.exec(QStringLiteral("create table settings (key text primary key, value text not null)")));
        QVERIFY(
            query.exec(QStringLiteral("insert into settings values('git.favorites', '{}'), ('themeMode', 'dark')")));
        QVERIFY(query.exec(QStringLiteral("create table projects (id integer primary key autoincrement, "
                                          "path text unique not null, name text not null, active integer default 0, "
                                          "last_opened integer default 0, expanded integer default 1, "
                                          "run_command text default '', run_cwd text default '')")));
        QVERIFY(query.exec(QStringLiteral("insert into projects(path,name,active,expanded,run_command) "
                                          "values('C:/work','work',1,0,'run.bat')")));
        QVERIFY(
            query.exec(QStringLiteral("create table sessions (id text primary key, project_path text not null "
                                      "default '', name text not null, cwd text not null, active integer default 0, "
                                      "sort_order integer default 0)")));
        QVERIFY(query.exec(QStringLiteral("insert into sessions values('s-1', 'C:/work', 'shell', 'C:/work', 1, 0)")));
        QVERIFY(query.exec(
            QStringLiteral("create table file_operations (id integer primary key autoincrement, "
                           "op text not null, source_path text, target_path text, created_at text not null)")));
        QVERIFY(query.exec(QStringLiteral("pragma user_version = 5")));

        QString error;
        QVERIFY2(span::core::migrateWorkspaceDatabase(database, &error), qPrintable(error));
        QCOMPARE(userVersion(database), span::core::kWorkspaceDatabaseVersion);
        QVERIFY(!tableColumns(database, QStringLiteral("document_tabs")).isEmpty());
        QVERIFY(!tableColumns(database, QStringLiteral("remote_hosts")).isEmpty());
        QVERIFY(tableColumns(database, QStringLiteral("file_operations")).isEmpty());
        QCOMPARE(
            tableColumns(database, QStringLiteral("projects")),
            QStringList({QStringLiteral("id"), QStringLiteral("path"), QStringLiteral("name"),
                         QStringLiteral("last_opened"), QStringLiteral("expanded"), QStringLiteral("parent_path")}));

        QCOMPARE(settingRows(database), QStringList{QStringLiteral("themeMode=dark")});
        QVERIFY(query.exec(QStringLiteral("select path, expanded, parent_path from projects")));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toString(), QStringLiteral("C:/work"));
        QCOMPARE(query.value(1).toInt(), 0);
        QCOMPARE(query.value(2).toString(), QString());

        QVERIFY(query.exec(QStringLiteral("select id, cwd, shell_profile from sessions")));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toString(), QStringLiteral("s-1"));
        QCOMPARE(query.value(1).toString(), QStringLiteral("C:/work"));
        QCOMPARE(query.value(2).toString(), QString());

        QVERIFY(
            query.exec(QStringLiteral("insert into remote_hosts(id, name, host) values('h', 'box', 'example.com')")));
        QVERIFY(query.exec(QStringLiteral("select port, user, expanded from remote_hosts where id='h'")));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toInt(), 22);
        QCOMPARE(query.value(1).toString(), QString());
        QCOMPARE(query.value(2).toInt(), 1);
        database.close();
    }
    QSqlDatabase::removeDatabase(connection);
}

void WorkspaceDatabaseMigrationTest::versionNineRenamesSettingKeys()
{
    const QString connection = QStringLiteral("workspace_migration_v9");
    {
        QSqlDatabase database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        database.setDatabaseName(QStringLiteral(":memory:"));
        QVERIFY(database.open());
        QSqlQuery query(database);
        QVERIFY(query.exec(QStringLiteral("create table settings (key text primary key, value text not null)")));
        QVERIFY(query.exec(QStringLiteral("insert into settings values('terminalCursorStyle', 'bar'), "
                                          "('scriptRunMode', 'independentWindow'), ('windowX', '10'), "
                                          "('window.x', '20'), ('themeMode', 'dark')")));
        QVERIFY(query.exec(QStringLiteral("pragma user_version = 9")));

        QString error;
        QVERIFY2(span::core::migrateWorkspaceDatabase(database, &error), qPrintable(error));
        QCOMPARE(userVersion(database), span::core::kWorkspaceDatabaseVersion);
        QCOMPARE(
            settingRows(database),
            (QStringList{QStringLiteral("terminal.cursorStyle=bar"), QStringLiteral("themeMode=dark"),
                         QStringLiteral("window.x=20"), QStringLiteral("workspace.scriptRunMode=independentWindow")}));
        database.close();
    }
    QSqlDatabase::removeDatabase(connection);
}

void WorkspaceDatabaseMigrationTest::failedUpgradeLeavesDatabaseUntouched()
{
    const QString connection = QStringLiteral("workspace_migration_rollback");
    {
        QSqlDatabase database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        database.setDatabaseName(QStringLiteral(":memory:"));
        QVERIFY(database.open());
        QSqlQuery query(database);
        QVERIFY(query.exec(QStringLiteral("create table projects (id integer primary key autoincrement, "
                                          "path text unique not null, name text not null, active integer default 0)")));
        QVERIFY(query.exec(QStringLiteral("create index projects_active on projects(active)")));
        QVERIFY(query.exec(QStringLiteral("pragma user_version = 6")));

        QString error;
        QVERIFY(!span::core::migrateWorkspaceDatabase(database, &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(userVersion(database), 6);
        QVERIFY(tableColumns(database, QStringLiteral("projects")).contains(QStringLiteral("active")));
        QVERIFY(tableColumns(database, QStringLiteral("remote_hosts")).isEmpty());
        database.close();
    }
    QSqlDatabase::removeDatabase(connection);
}

namespace spantui::test {
std::unique_ptr<QObject> createWorkspaceDatabaseMigrationTest()
{
    return std::make_unique<WorkspaceDatabaseMigrationTest>();
}
} // namespace spantui::test

#include "workspace_database_migration_test.moc"
