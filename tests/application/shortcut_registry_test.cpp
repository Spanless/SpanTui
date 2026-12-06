#include "application/preferences.h"
#include "application/shortcut_registry.h"
#include "platform/keyboard_conventions.h"

#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using span::application::Preferences;
using span::application::ShortcutRegistry;

namespace {

QString hostDefault(const char *command, const char *ctrlShift)
{
    return QString::fromLatin1(span::platform::hasCommandKey() ? command : ctrlShift);
}

bool openAt(Preferences &preferences, const QString &databasePath)
{
    preferences.store.setDatabasePathForTesting(databasePath);
    return preferences.open(span::application::SettingsStore::Mode::Workspace);
}

QStringList bindingErrors(ShortcutRegistry &registry, const QString &id, const QStringList &texts)
{
    QStringList errors;
    for (const QString &text : texts) {
        const QVariantMap result = registry.setBinding(id, text);
        errors.append(result.value(QStringLiteral("ok")).toBool() ? QStringLiteral("ok")
                                                                  : result.value(QStringLiteral("error")).toString());
    }
    return errors;
}

void seedSetting(const QString &databasePath, const QString &key, const QString &value)
{
    const QString connection = QStringLiteral("shortcut-seed");
    {
        QSqlDatabase database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        database.setDatabaseName(databasePath);
        QVERIFY(database.open());
        QSqlQuery query(database);
        query.prepare(QStringLiteral("insert or replace into settings(key, value) values(?, ?)"));
        query.addBindValue(key);
        query.addBindValue(value);
        QVERIFY(query.exec());
        database.close();
    }
    QSqlDatabase::removeDatabase(connection);
}

} // namespace

class ShortcutRegistryTest final : public QObject {
    Q_OBJECT

private slots:
    void rejectsUnacceptableSequences();
};

void ShortcutRegistryTest::rejectsUnacceptableSequences()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("state.db"));
    {
        Preferences state;
        QVERIFY(openAt(state, path));
    }
    seedSetting(path, QStringLiteral("shortcuts.bindings"),
                QStringLiteral(R"({"terminal.find":"F","editor.find":"Ctrl+K, Ctrl+F","ghost":"Ctrl+Q"})"));

    Preferences state;
    QVERIFY(openAt(state, path));
    ShortcutRegistry registry(&state.workspace);
    QCOMPARE(registry.commandKey(), span::platform::hasCommandKey());
    QCOMPARE(registry.nativeMenuBar(), span::platform::hasNativeMenuBar());
    QVERIFY(!registry.nativeMenuBar());
    QCOMPARE(registry.sequence(QStringLiteral("terminal.find")), hostDefault("Ctrl+F", "Ctrl+Shift+F"));
    QCOMPARE(registry.sequence(QStringLiteral("editor.find")), QStringLiteral("Ctrl+F"));

    QVERIFY(registry.matches(QStringLiteral("editor.find"), Qt::Key_F, int(Qt::ControlModifier | Qt::KeypadModifier)));
    QVERIFY(!registry.matches(QStringLiteral("editor.find"), Qt::Key_Control, int(Qt::ControlModifier)));

    QCOMPARE(bindingErrors(registry, QStringLiteral("editor.find"),
                           {QStringLiteral("F"), QStringLiteral("Shift+F"), QStringLiteral("Ctrl+K, Ctrl+F"),
                            QStringLiteral("Nonsense+Key")}),
             (QStringList{QStringLiteral("invalid"), QStringLiteral("invalid"), QStringLiteral("invalid"),
                          QStringLiteral("invalid")}));
    QCOMPARE(registry.setBinding(QStringLiteral("missing"), QStringLiteral("Ctrl+F"))
                 .value(QStringLiteral("error")).toString(),
             QStringLiteral("unknown"));
    QVERIFY(registry.setBinding(QStringLiteral("editor.find"), QStringLiteral("F7"))
                .value(QStringLiteral("ok")).toBool());
    QVERIFY(state.workspace.shortcutOverrides().contains(QStringLiteral("editor.find")));
}

namespace spantui::test {
std::unique_ptr<QObject> createShortcutRegistryTest()
{
    return std::make_unique<ShortcutRegistryTest>();
}
} // namespace spantui::test

#include "shortcut_registry_test.moc"
