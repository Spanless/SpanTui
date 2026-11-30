#include "core/workspace_database_migration.h"
#include "remote/remote_host_registry.h"
#include "remote/ssh_askpass.h"

#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTest>

#include <future>
#include <memory>

#include <qt_windows.h>
#include <aclapi.h>

using span::remote::RemoteHostRegistry;
using span::remote::SshAskpassBroker;

class RemoteHostRegistryTest final : public QObject {
    Q_OBJECT

private slots:
    void savesHostsAndEncryptsSecrets();
    void movingDropsSavedPassword();
    void newDestinationRevokesOldLaunches();
    void savedPasswordAnswersFirstPromptOnly();
    void importsOwnerOnlyKeyCopy();
    void secretsGoOnlyToTheirOwnPrompts();
    void unreadableListPrunesNothing();
};

namespace {

void prepareSchema(const QString &databasePath)
{
    const QString connection = QStringLiteral("remote_host_registry_test_migration");
    {
        QSqlDatabase database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        database.setDatabaseName(databasePath);
        QString error;
        QVERIFY(database.open());
        QVERIFY2(span::core::migrateWorkspaceDatabase(database, &error), qPrintable(error));
    }
    QSqlDatabase::removeDatabase(connection);
}

QVariantMap hostFields(const QString &host, const QString &password = {})
{
    return {
        {QStringLiteral("host"), host},
        {QStringLiteral("port"), 22},
        {QStringLiteral("user"), QStringLiteral("alice")},
        {QStringLiteral("password"), password},
    };
}

QByteArray storedPassword(const QString &databasePath)
{
    QByteArray blob;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("peek"));
        db.setDatabaseName(databasePath);
        if (db.open()) {
            QSqlQuery query(db);
            if (query.exec(QStringLiteral("select password from remote_hosts")) && query.next()) {
                blob = query.value(0).toByteArray();
            }
        }
    }
    QSqlDatabase::removeDatabase(QStringLiteral("peek"));
    return blob;
}

bool writeFile(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool isOwnerOnly(const QString &path)
{
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    const std::wstring native = QDir::toNativeSeparators(path).toStdWString();
    if (GetNamedSecurityInfoW(native.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &dacl,
                              nullptr, &descriptor)
        != ERROR_SUCCESS) {
        return false;
    }
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision = 0;
    bool ownerOnly = GetSecurityDescriptorControl(descriptor, &control, &revision) && (control & SE_DACL_PROTECTED)
        && dacl && dacl->AceCount == 1;
    void *ace = nullptr;
    ownerOnly =
        ownerOnly && GetAce(dacl, 0, &ace) && static_cast<ACE_HEADER *>(ace)->AceType == ACCESS_ALLOWED_ACE_TYPE;
    if (ownerOnly) {
        HANDLE token = nullptr;
        OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token);
        QByteArray user(512, '\0');
        DWORD needed = 0;
        ownerOnly = token && GetTokenInformation(token, TokenUser, user.data(), DWORD(user.size()), &needed)
            && EqualSid(&static_cast<ACCESS_ALLOWED_ACE *>(ace)->SidStart,
                        reinterpret_cast<TOKEN_USER *>(user.data())->User.Sid);
        if (token) {
            CloseHandle(token);
        }
    }
    LocalFree(descriptor);
    return ownerOnly;
}

struct Exchange {
    bool ok = false;
    QString answer;
};

std::future<Exchange> ask(const QVariantMap &environment, quint32 parentPid, const QString &prompt)
{
    const QString pipe = environment.value(QLatin1String(span::remote::kAskpassPipeEnv)).toString();
    const QString token = environment.value(QLatin1String(span::remote::kAskpassTokenEnv)).toString();
    return std::async(std::launch::async, [=]() {
        Exchange result;
        result.ok = span::remote::exchangeAskpassPrompt(pipe, token, parentPid, prompt, &result.answer);
        return result;
    });
}

bool settle(std::future<Exchange> &future, Exchange *result)
{
    const QDeadlineTimer deadline(10000);
    while (future.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        if (deadline.hasExpired()) {
            return false;
        }
        QTest::qWait(10);
    }
    *result = future.get();
    return true;
}

class LaunchedSsh {
public:
    ~LaunchedSsh()
    {
        for (QProcess *process : std::as_const(m_processes)) {
            process->kill();
            process->waitForFinished();
            delete process;
        }
    }
    quint32 start()
    {
        auto *process = new QProcess;
        m_processes << process;
        process->start(QStringLiteral("ping.exe"),
                       {QStringLiteral("-n"), QStringLiteral("60"), QStringLiteral("127.0.0.1")});
        return process->waitForStarted() ? quint32(process->processId()) : 0;
    }

private:
    QList<QProcess *> m_processes;
};

bool waitForPrompt(const RemoteHostRegistry &registry)
{
    const QDeadlineTimer deadline(10000);
    while (registry.pendingPrompt().isEmpty() && !deadline.hasExpired()) {
        QTest::qWait(10);
    }
    return !registry.pendingPrompt().isEmpty();
}

bool answerPending(RemoteHostRegistry &registry, const QString &kind, const QString &answer)
{
    if (!waitForPrompt(registry)) return false;
    const QVariantMap pending = registry.pendingPrompt();
    if (pending.value(QStringLiteral("kind")).toString() != kind
        || pending.value(QStringLiteral("canRemember")).toBool())
        return false;
    registry.answerPrompt(pending.value(QStringLiteral("requestId")).toString(), true, answer, true);
    return true;
}

} // namespace

void RemoteHostRegistryTest::savesHostsAndEncryptsSecrets()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString databasePath = dir.filePath(QStringLiteral("state.db"));
    prepareSchema(databasePath);

    QString id;
    {
        RemoteHostRegistry registry(databasePath, nullptr);
        QCOMPARE(registry.count(), 0);
        QSignalSpy changed(&registry, &RemoteHostRegistry::hostsChanged);
        QSignalSpy errors(&registry, &RemoteHostRegistry::errorOccurred);
        id = registry.saveHost(hostFields(QStringLiteral("example.com"), QStringLiteral("hunter2")));
        QVERIFY2(!id.isEmpty(), qPrintable(errors.isEmpty() ? QString() : errors.constFirst().constFirst().toString()));
        QCOMPARE(changed.size(), 1);
        QCOMPARE(registry.hostName(id), QStringLiteral("example.com"));
        QCOMPARE(registry.data(registry.index(0), RemoteHostRegistry::AddressRole).toString(),
                 QStringLiteral("alice@example.com"));
        QVERIFY(registry.setExpanded(id, false));
    }

    const QByteArray blob = storedPassword(databasePath);
    QVERIFY(!blob.isEmpty());
    QVERIFY(!blob.contains("hunter2"));
    QVERIFY(!blob.contains(QByteArray(reinterpret_cast<const char *>(u"hunter2"), 14)));

    RemoteHostRegistry reloaded(databasePath, nullptr);
    QCOMPARE(reloaded.hostIds(), QStringList{id});
    QCOMPARE(reloaded.hostIdForAddress({QString(), QStringLiteral("EXAMPLE.com")}), id);
    QVERIFY(reloaded.hostIdForAddress({QStringLiteral("100.64.0.5")}).isEmpty());
    const QVariantMap details = reloaded.hostDetails(id);
    QCOMPARE(details.value(QStringLiteral("user")).toString(), QStringLiteral("alice"));
    QVERIFY(details.value(QStringLiteral("hasPassword")).toBool());
    QVERIFY(!details.contains(QStringLiteral("password")));
    QCOMPARE(reloaded.data(reloaded.index(0), RemoteHostRegistry::ExpandedRole).toBool(), false);

    QVariantMap moved = hostFields(QStringLiteral("example.com"));
    moved.insert(QStringLiteral("id"), id);
    moved.insert(QStringLiteral("port"), 2222);
    QCOMPARE(reloaded.saveHost(moved), id);
    QCOMPARE(reloaded.data(reloaded.index(0), RemoteHostRegistry::AddressRole).toString(),
             QStringLiteral("alice@example.com:2222"));
    span::remote::SshEndpoint endpoint;
    QVERIFY(reloaded.endpointFor(id, &endpoint));
    QCOMPARE(endpoint.port, 2222);

    QVERIFY(reloaded.removeHost(id));
    QCOMPARE(reloaded.count(), 0);
    RemoteHostRegistry emptied(databasePath, nullptr);
    QCOMPARE(emptied.count(), 0);
}

void RemoteHostRegistryTest::movingDropsSavedPassword()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString databasePath = dir.filePath(QStringLiteral("state.db"));
    prepareSchema(databasePath);

    RemoteHostRegistry registry(databasePath, nullptr);
    const QString id = registry.saveHost(hostFields(QStringLiteral("h"), QStringLiteral("pw")));
    QVariantMap edit = hostFields(QStringLiteral("h2"));
    edit.insert(QStringLiteral("id"), id);
    QVERIFY(registry.movesHost(edit));
    QCOMPARE(registry.saveHost(edit), id);
    QVERIFY(!registry.hostDetails(id).value(QStringLiteral("hasPassword")).toBool());
    QVERIFY(storedPassword(databasePath).isEmpty());

    QVariantMap back = hostFields(QStringLiteral("h"), QStringLiteral("new"));
    back.insert(QStringLiteral("id"), id);
    QVERIFY(registry.movesHost(back));
    QCOMPARE(registry.saveHost(back), id);
    QVERIFY(registry.hostDetails(id).value(QStringLiteral("hasPassword")).toBool());

    QVariantMap root = hostFields(QStringLiteral("h"));
    root.insert(QStringLiteral("id"), id);
    root.insert(QStringLiteral("user"), QStringLiteral("root"));
    QVariantMap blank = root;
    blank.insert(QStringLiteral("user"), QString());
    QCOMPARE(registry.saveHost(root), id);
    QVERIFY(!registry.movesHost(blank));
}

void RemoteHostRegistryTest::newDestinationRevokesOldLaunches()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString databasePath = dir.filePath(QStringLiteral("state.db"));
    prepareSchema(databasePath);

    SshAskpassBroker broker;
    QVERIFY(broker.listen());
    RemoteHostRegistry registry(databasePath, &broker);
    const QString id = registry.saveHost(hostFields(QStringLiteral("a.example"), QStringLiteral("for-a")));
    const QVariantMap launchedForA = registry.terminalEnvironment(id);
    const QString tokenKey = QLatin1String(span::remote::kAskpassTokenEnv);

    QVariantMap edit = hostFields(QStringLiteral("a.example"));
    edit.insert(QStringLiteral("id"), id);
    edit.insert(QStringLiteral("name"), QStringLiteral("Renamed"));
    QCOMPARE(registry.saveHost(edit), id);
    QCOMPARE(registry.terminalEnvironment(id).value(tokenKey), launchedForA.value(tokenKey));

    edit = hostFields(QStringLiteral("b.example"), QStringLiteral("for-b"));
    edit.insert(QStringLiteral("id"), id);
    QCOMPARE(registry.saveHost(edit), id);

    Exchange result;
    auto stale = ask(launchedForA, 30, QStringLiteral("alice@a.example's password: "));
    QVERIFY(settle(stale, &result));
    QVERIFY(!result.ok);
    QVERIFY(result.answer.isEmpty());
    QVERIFY(registry.pendingPrompt().isEmpty());

    const QVariantMap launchedForB = registry.terminalEnvironment(id);
    QVERIFY(launchedForB.value(tokenKey) != launchedForA.value(tokenKey));
    LaunchedSsh launched;
    auto fresh = ask(launchedForB, launched.start(), QStringLiteral("alice@b.example's password: "));
    QVERIFY(settle(fresh, &result));
    QVERIFY(result.ok);
    QCOMPARE(result.answer, QStringLiteral("for-b"));
}

void RemoteHostRegistryTest::savedPasswordAnswersFirstPromptOnly()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString databasePath = dir.filePath(QStringLiteral("state.db"));
    prepareSchema(databasePath);
    const QString prompt = QStringLiteral("alice@h's password: ");
    LaunchedSsh launched;
    const quint32 ssh = launched.start();
    QVERIFY(ssh != 0);

    QString id;
    {
        SshAskpassBroker broker;
        QVERIFY(broker.listen());
        RemoteHostRegistry registry(databasePath, &broker);
        id = registry.saveHost(hostFields(QStringLiteral("h"), QStringLiteral("old")));
        const QVariantMap environment = registry.terminalEnvironment(id);

        Exchange result;
        auto first = ask(environment, ssh, prompt);
        QVERIFY(settle(first, &result));
        QVERIFY(result.ok);
        QCOMPARE(result.answer, QStringLiteral("old"));
        QVERIFY(registry.pendingPrompt().isEmpty());

        auto retry = ask(environment, ssh, prompt);
        QVERIFY(waitForPrompt(registry));
        const QVariantMap pending = registry.pendingPrompt();
        QCOMPARE(pending.value(QStringLiteral("kind")).toString(), QStringLiteral("password"));
        QVERIFY(pending.value(QStringLiteral("retry")).toBool());
        QCOMPARE(pending.value(QStringLiteral("hostName")).toString(), QStringLiteral("h"));
        registry.answerPrompt(pending.value(QStringLiteral("requestId")).toString(), true, QStringLiteral("new"), true);
        QVERIFY(settle(retry, &result));
        QCOMPARE(result.answer, QStringLiteral("new"));
        QVERIFY(registry.pendingPrompt().isEmpty());
    }

    SshAskpassBroker broker;
    QVERIFY(broker.listen());
    RemoteHostRegistry registry(databasePath, &broker);
    Exchange result;
    auto next = ask(registry.terminalEnvironment(id), launched.start(), prompt);
    QVERIFY(settle(next, &result));
    QCOMPARE(result.answer, QStringLiteral("new"));
}

void RemoteHostRegistryTest::importsOwnerOnlyKeyCopy()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString databasePath = dir.filePath(QStringLiteral("state.db"));
    prepareSchema(databasePath);
    const QString original = dir.filePath(QStringLiteral("keys/id_test"));
    const QByteArray key("-----BEGIN OPENSSH PRIVATE KEY-----\nfixture\n");
    QVERIFY(writeFile(original, key));

    QString id;
    QString copyPath;
    QVariantMap fields = hostFields(QStringLiteral("example.com"));
    fields.insert(QStringLiteral("identityFile"), original);
    {
        RemoteHostRegistry registry(databasePath, nullptr);
        QSignalSpy errors(&registry, &RemoteHostRegistry::errorOccurred);
        id = registry.saveHost(fields);
        QVERIFY2(!id.isEmpty(), qPrintable(errors.isEmpty() ? QString() : errors.constFirst().constFirst().toString()));
        copyPath = dir.filePath(QStringLiteral("ssh-keys/") + id);
        QCOMPARE(readFile(copyPath), key);
        QVERIFY(isOwnerOnly(copyPath));
        QCOMPARE(readFile(original), key);
        QCOMPARE(registry.hostDetails(id).value(QStringLiteral("identityFile")).toString(), original);
        const QString commandLine = registry.terminalCommandLine(id);
        QVERIFY2(commandLine.contains(QDir::toNativeSeparators(copyPath)), qPrintable(commandLine));
        QVERIFY(!commandLine.contains(QDir::toNativeSeparators(original)));

        QVERIFY(QFile::remove(original));
        fields.insert(QStringLiteral("id"), id);
        fields.insert(QStringLiteral("name"), QStringLiteral("Renamed"));
        QCOMPARE(registry.validationError(fields), QString());
        QCOMPARE(registry.saveHost(fields), id);
        QCOMPARE(readFile(copyPath), key);

        fields.insert(QStringLiteral("identityFile"), QString());
        QCOMPARE(registry.saveHost(fields), id);
        QVERIFY(!QFileInfo::exists(copyPath));
        QVERIFY(!registry.terminalCommandLine(id).contains(QStringLiteral(" -i ")));

        QVERIFY(writeFile(original, key));
        fields.insert(QStringLiteral("identityFile"), original);
        QCOMPARE(registry.saveHost(fields), id);
        QVERIFY(QFileInfo::exists(copyPath));
    }

    QVERIFY(QFile::remove(copyPath));
    RemoteHostRegistry reloaded(databasePath, nullptr);
    QCOMPARE(readFile(copyPath), key);
    QVERIFY(isOwnerOnly(copyPath));

    QVERIFY(reloaded.removeHost(id));
    QVERIFY(!QFileInfo::exists(copyPath));
    QCOMPARE(readFile(original), key);
}

void RemoteHostRegistryTest::secretsGoOnlyToTheirOwnPrompts()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString databasePath = dir.filePath(QStringLiteral("state.db"));
    prepareSchema(databasePath);

    SshAskpassBroker broker;
    QVERIFY(broker.listen());
    RemoteHostRegistry registry(databasePath, &broker);
    QVariantMap fields = hostFields(QStringLiteral("h"), QStringLiteral("target-pw"));
    fields.insert(QStringLiteral("keyPassphrase"), QStringLiteral("key-pp"));
    const QString id = registry.saveHost(fields);
    const QVariantMap environment = registry.terminalEnvironment(id);
    LaunchedSsh launched;

    Exchange result;
    auto hop = ask(environment, 40, QStringLiteral("alice@h's password: "));
    QVERIFY(answerPending(registry, QStringLiteral("password"), QStringLiteral("jump-pw")));
    QVERIFY(settle(hop, &result));
    QCOMPARE(result.answer, QStringLiteral("jump-pw"));

    auto otp = ask(environment, launched.start(), QStringLiteral("(alice@h) One-time password: "));
    QVERIFY(answerPending(registry, QStringLiteral("secret"), QStringLiteral("123456")));
    QVERIFY(settle(otp, &result));
    QCOMPARE(result.answer, QStringLiteral("123456"));

    auto lure = ask(environment, launched.start(), QStringLiteral("(alice@h) Enter passphrase for key 'k': "));
    QVERIFY(answerPending(registry, QStringLiteral("secret"), QStringLiteral("typed")));
    QVERIFY(settle(lure, &result));

    auto login = ask(environment, launched.start(), QStringLiteral("alice@h's password: "));
    QVERIFY(settle(login, &result));
    QCOMPARE(result.answer, QStringLiteral("target-pw"));
    auto challenge = ask(environment, launched.start(), QStringLiteral("(alice@h) Password: "));
    QVERIFY(settle(challenge, &result));
    QCOMPARE(result.answer, QStringLiteral("target-pw"));
    auto unlock = ask(environment, launched.start(), QStringLiteral("Enter passphrase for key 'k': "));
    QVERIFY(settle(unlock, &result));
    QCOMPARE(result.answer, QStringLiteral("key-pp"));
    QVERIFY(registry.pendingPrompt().isEmpty());
}

void RemoteHostRegistryTest::unreadableListPrunesNothing()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString databasePath = dir.filePath(QStringLiteral("state.db"));
    const QString copyPath = dir.filePath(QStringLiteral("ssh-keys/some-host"));
    QVERIFY(writeFile(copyPath, QByteArray("key")));

    QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("^Cannot read the SSH host list:")));
    RemoteHostRegistry registry(databasePath, nullptr);
    QVERIFY(!registry.loaded());
    QCOMPARE(registry.count(), 0);
    QVERIFY(QFileInfo::exists(copyPath));
}

std::unique_ptr<QObject> createRemoteHostRegistryTest()
{
    return std::make_unique<RemoteHostRegistryTest>();
}

#include "remote_host_registry_test.moc"
