#pragma once

#include "terminal/api/shell_catalog.h"

#include <QAbstractListModel>
#include <QFuture>
#include <QFutureWatcher>
#include <QPointer>
#include <QString>
#include <QUrl>
#include <QVariantList>
#include <QVector>

namespace span::application {

class TerminalSettings;

class ShellProfileRegistry final : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(QString defaultProfileId READ defaultProfileId NOTIFY defaultProfileChanged FINAL)
    Q_PROPERTY(QVariantList launchProfiles READ launchProfiles NOTIFY profilesChanged FINAL)

public:
    enum Role {
        ProfileIdRole = Qt::UserRole + 1,
        NameRole,
        ExecutableRole,
        ArgumentsRole,
        DefaultArgumentsRole,
        CustomRole,
        DefaultRole,
        AvailableRole,
        IconRole,
    };

    explicit ShellProfileRegistry(TerminalSettings *settings, QObject *parent = nullptr);
    ~ShellProfileRegistry() override;

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    QString defaultProfileId() const;
    QVariantList launchProfiles() const;
    QString commandLine(const QString &profileId) const;

    Q_INVOKABLE void refresh();
    void refreshIfGitChanged();
    void retranslate();
    Q_INVOKABLE void setDefaultProfile(const QString &profileId);
    Q_INVOKABLE void setArguments(const QString &profileId, const QString &arguments);
    Q_INVOKABLE QString addCustomProfile(const QString &executable);
    Q_INVOKABLE QString addCustomProfileUrl(const QUrl &url);
    Q_INVOKABLE void removeCustomProfile(const QString &profileId);

signals:
    void defaultProfileChanged();
    void profilesChanged();

private:
    struct Profile {
        QString id;
        QString name;
        QString executable;
        QString icon;
        QString arguments;
        QString defaultArguments;
        bool custom = false;
        bool available = true;
    };

    struct DetectResult {
        QVector<terminal::ShellCandidate> shells;
        QString gitExecutable;
    };

    void startDetect(bool invalidateSearchPath);
    void applyDetected(quint64 generation, const DetectResult &result);
    void ensureDetected() const;
    void rebuild();
    QVariantMap stored() const;
    void store(const QVariantMap &value);
    template <typename Edit>
    void editCustom(const QString &profileId, Edit edit);
    const Profile *find(const QString &profileId) const;

    TerminalSettings *m_settings = nullptr;
    QVector<terminal::ShellCandidate> m_detected;
    QVector<Profile> m_profiles;
    QString m_defaultProfileId;
    quint64 m_detectGeneration = 0;
    bool m_detectedOnce = false;
    bool m_refreshedOnce = false;
    QString m_lastGitExecutable;
    mutable QFuture<DetectResult> m_detectJob;
    QPointer<QFutureWatcher<DetectResult>> m_detectWatcher;
};

}
