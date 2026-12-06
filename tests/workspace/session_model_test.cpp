#include "workspace/session_model.h"

#include <QDir>
#include <QFileInfo>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

namespace {

QString canonical(const QString &path)
{
    return QFileInfo(path).canonicalFilePath();
}

QVariant role(const SessionModel &model, int row, SessionModel::Role role)
{
    return model.data(model.index(row), role);
}

} // namespace

class SessionModelTest final : public QObject {
    Q_OBJECT

private slots:
    void init();
    void addAssignsDefaultsAndActivates();
    void removingActiveSessionStaysInsideProject();
    void remembersFocusedSessionPerProject();
    void serializeLoadRoundTrip();
    void commandLineIsTransient();
    void remoteScopesStayOpaque();
    void projectLookupsMatchPathVariants();
    void doesNotNegativeCacheMissingProjectPath();

private:
    QTemporaryDir m_projectA;
    QTemporaryDir m_projectB;
};

void SessionModelTest::init()
{
    QVERIFY(m_projectA.isValid());
    QVERIFY(m_projectB.isValid());
}

void SessionModelTest::addAssignsDefaultsAndActivates()
{
    SessionModel model;
    QSignalSpy inserted(&model, &QAbstractItemModel::rowsInserted);
    QSignalSpy sessionsChanged(&model, &SessionModel::sessionsChanged);
    QSignalSpy activeChanged(&model, &SessionModel::activeSessionIdChanged);

    const QString first = model.addSession({}, m_projectA.path(), {});
    const QString second = model.addSession(QStringLiteral("build"), m_projectA.path(), {});
    QVERIFY(!first.isEmpty());
    QVERIFY(first != second);
    QCOMPARE(model.rowCount(), 2);
    QCOMPARE(inserted.count(), 2);
    QCOMPARE(sessionsChanged.count(), 2);
    QCOMPARE(activeChanged.count(), 2);
    QCOMPARE(model.activeSessionId(), second);
    QCOMPARE(model.activeIndex(), 1);
    QCOMPARE(model.sessionIdAt(0), first);
    QVERIFY(model.sessionIdAt(2).isEmpty());

    QCOMPARE(role(model, 0, SessionModel::NameRole).toString(), QStringLiteral("Terminal 1"));
    QCOMPARE(role(model, 1, SessionModel::NameRole).toString(), QStringLiteral("build"));
    QCOMPARE(role(model, 0, SessionModel::CwdRole).toString(), m_projectA.path());
    QCOMPARE(role(model, 0, SessionModel::ProjectPathRole).toString(), canonical(m_projectA.path()));
    QCOMPARE(role(model, 0, SessionModel::ActiveRole).toBool(), false);
    QCOMPARE(role(model, 1, SessionModel::ActiveRole).toBool(), true);
    QVERIFY(!model.data(model.index(2), SessionModel::IdRole).isValid());

    const QString home = model.addSession();
    const int row = model.indexForSessionId(home);
    QCOMPARE(role(model, row, SessionModel::CwdRole).toString(), QDir::homePath());
    QCOMPARE(role(model, row, SessionModel::ProjectPathRole).toString(), canonical(QDir::homePath()));
}

void SessionModelTest::removingActiveSessionStaysInsideProject()
{
    SessionModel model;
    const QString a1 = model.addSession({}, m_projectA.path());
    const QString b1 = model.addSession({}, m_projectB.path());
    const QString a2 = model.addSession({}, m_projectA.path());
    QCOMPARE(model.activeSessionId(), a2);

    QSignalSpy removed(&model, &QAbstractItemModel::rowsRemoved);
    QSignalSpy idChanged(&model, &SessionModel::activeSessionIdChanged);
    model.removeSessionById(a2);
    QCOMPARE(removed.count(), 1);
    QCOMPARE(model.count(), 2);
    QCOMPARE(model.activeSessionId(), a1);
    QCOMPARE(idChanged.count(), 1);
    QCOMPARE(role(model, model.activeIndex(), SessionModel::ActiveRole).toBool(), true);

    model.activateById(b1);
    model.removeSessionById(b1);
    QCOMPARE(model.activeIndex(), -1);
    QVERIFY(model.activeSessionId().isEmpty());
    QCOMPARE(model.count(), 1);

    model.removeSession(5);
    model.removeSessionById(QStringLiteral("missing"));
    QCOMPARE(model.count(), 1);
}

void SessionModelTest::remembersFocusedSessionPerProject()
{
    SessionModel model;
    model.addSession({}, m_projectA.path());
    const QString a2 = model.addSession({}, m_projectA.path());
    const QString b1 = model.addSession({}, m_projectB.path());

    model.activateById(a2);
    model.activateById(b1);
    QCOMPARE(model.activeIndexForProject(m_projectA.path()), model.indexForSessionId(a2));
    QCOMPARE(model.activeIndexForProject(m_projectB.path()), model.indexForSessionId(b1));
    QCOMPARE(model.activeIndexForProject(QStringLiteral("C:/span-no-such-project")), -1);
    QCOMPARE(model.activeIndexForProject(QString()), -1);

    model.removeSessionById(a2);
    QCOMPARE(model.activeSessionId(), b1);
    QCOMPARE(model.activeIndexForProject(m_projectA.path()), 0);
}

void SessionModelTest::serializeLoadRoundTrip()
{
    SessionModel model;
    const QString a1 = model.addSession(QStringLiteral("server"), m_projectA.path());
    const QString a2 = model.addSession({}, m_projectA.path());
    const QString b1 = model.addSession({}, m_projectB.path());
    model.activateById(a2);
    model.activateById(b1);

    const QVector<SessionRecord> stored = model.records();
    QCOMPARE(stored.size(), 3);
    QCOMPARE(stored.at(0).active, false);
    QCOMPARE(stored.at(2).active, true);
    QCOMPARE(stored.at(0).projectActive, false);
    QCOMPARE(stored.at(1).projectActive, true);
    QCOMPARE(stored.at(2).projectActive, true);

    SessionModel restored;
    QSignalSpy reset(&restored, &QAbstractItemModel::modelReset);
    QSignalSpy sessionsChanged(&restored, &SessionModel::sessionsChanged);
    restored.load(stored);
    QCOMPARE(reset.count(), 1);
    QCOMPARE(sessionsChanged.count(), 1);
    QCOMPARE(restored.count(), 3);
    QCOMPARE(restored.sessionIdAt(0), a1);
    QCOMPARE(restored.sessionIdAt(1), a2);
    QCOMPARE(restored.sessionIdAt(2), b1);
    QCOMPARE(restored.nameForSessionId(a1), QStringLiteral("server"));
    QCOMPARE(restored.activeSessionId(), b1);
    QCOMPARE(restored.activeIndexForProject(m_projectA.path()), 1);
    QVERIFY(restored.records() == stored);
}

void SessionModelTest::commandLineIsTransient()
{
    SessionModel model;
    const QString command = QStringLiteral("powershell.exe -NoExit -Command \"& 'C:\\work\\test.ps1'\"");
    const QString id = model.addCommandSession(QStringLiteral("Run test.ps1"), m_projectA.path(), m_projectA.path(),
                                               QStringLiteral("  ") + command + QStringLiteral("\n"));

    QVERIFY(!id.isEmpty());
    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(model.takeInitialCommandLine(id), command);
    QVERIFY(model.takeInitialCommandLine(id).isEmpty());
    QVERIFY(model.takeInitialCommandLine(QStringLiteral("missing")).isEmpty());
}

void SessionModelTest::remoteScopesStayOpaque()
{
    SessionModel model;
    const QString remote = model.addSession(QStringLiteral("web"), {}, QStringLiteral("remote:h1"));
    model.addSession({}, m_projectA.path());

    QCOMPARE(model.projectPathForSession(remote), QStringLiteral("remote:h1"));
    QCOMPARE(role(model, 0, SessionModel::CwdRole).toString(), QDir::homePath());
    const QVariantList sessions = model.sessionsForRemoteHost(QStringLiteral("h1"));
    QCOMPARE(sessions.size(), 1);
    QCOMPARE(sessions.at(0).toMap().value(QStringLiteral("sessionId")).toString(), remote);
    QVERIFY(model.sessionsForRemoteHost(QStringLiteral("h2")).isEmpty());
    QVERIFY(model.sessionsForRemoteHost(QString()).isEmpty());

    SessionModel restored;
    SessionRecord remoteOnly;
    remoteOnly.projectPath = QStringLiteral("remote:h1");
    restored.load({remoteOnly});
    QCOMPARE(restored.projectPathForSession(restored.sessionIdAt(0)), QStringLiteral("remote:h1"));
    QCOMPARE(role(restored, 0, SessionModel::CwdRole).toString(), QDir::homePath());
}

void SessionModelTest::projectLookupsMatchPathVariants()
{
    SessionModel model;
    const QString a1 = model.addSession(QStringLiteral("alpha"), m_projectA.path());
    model.addSession(QStringLiteral("beta"), m_projectB.path());

    const QString canonicalA = canonical(m_projectA.path());
    const QString nativeA = QDir::toNativeSeparators(m_projectA.path());
    const QString dottedA = m_projectA.path() + QStringLiteral("/.");

    QCOMPARE(model.countForProject(canonicalA), 1);
    QCOMPARE(model.countForProject(nativeA), 1);
    QCOMPARE(model.countForProject(dottedA), 1);
    QCOMPARE(model.activeIndexForProject(nativeA), 0);
    QCOMPARE(model.activeIndexForProject(dottedA), 0);

    const QVariantList fromDotted = model.sessionsForProject(dottedA);
    QCOMPARE(fromDotted.size(), 1);
    QCOMPARE(fromDotted.at(0).toMap().value(QStringLiteral("sessionId")).toString(), a1);

    const QString latePath = m_projectA.path() + QStringLiteral("/late-project");
    QCOMPARE(model.countForProject(latePath), 0);
    QVERIFY(model.sessionsForProject(latePath).isEmpty());

    QVERIFY(QDir().mkpath(latePath));
    const QString lateSession = model.addSession(QStringLiteral("late"), latePath);
    QCOMPARE(model.countForProject(latePath), 1);
    QCOMPARE(model.countForProject(canonical(latePath)), 1);
    const QVariantList lateSessions = model.sessionsForProject(latePath);
    QCOMPARE(lateSessions.size(), 1);
    QCOMPARE(lateSessions.at(0).toMap().value(QStringLiteral("sessionId")).toString(), lateSession);
}

void SessionModelTest::doesNotNegativeCacheMissingProjectPath()
{
    SessionModel model;
    model.addSession(QStringLiteral("base"), m_projectA.path());

    const QString realLate = m_projectA.path() + QStringLiteral("/MixedCase-Late");
    const QString variantLate = m_projectA.path() + QStringLiteral("/mixedcase-late");
    QCOMPARE(model.countForProject(variantLate), 0);
    QCOMPARE(model.activeIndexForProject(variantLate), -1);
    QVERIFY(model.sessionsForProject(variantLate).isEmpty());

    QVERIFY(QDir().mkpath(realLate));
    const QString lateSession = model.addSession(QStringLiteral("late"), realLate);
    QCOMPARE(model.countForProject(realLate), 1);
    if (canonical(variantLate) == canonical(realLate)) {
        QCOMPARE(model.countForProject(variantLate), 1);
        QCOMPARE(model.activeIndexForProject(variantLate), model.indexForSessionId(lateSession));
        const QVariantList found = model.sessionsForProject(variantLate);
        QCOMPARE(found.size(), 1);
        QCOMPARE(found.at(0).toMap().value(QStringLiteral("sessionId")).toString(), lateSession);
    }
}

namespace spantui::test {
std::unique_ptr<QObject> createSessionModelTest()
{
    return std::make_unique<SessionModelTest>();
}
} // namespace spantui::test

#include "session_model_test.moc"
