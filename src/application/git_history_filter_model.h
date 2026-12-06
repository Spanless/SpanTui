#pragma once

#include "git/git_repository_service.h"

#include <QPointer>
#include <QSortFilterProxyModel>
#include <QString>
#include <QVariantMap>

// Not final: qml_types.h derives a QML registration wrapper from default-constructible foreign types.
class GitHistoryFilterModel : public QSortFilterProxyModel {
    Q_OBJECT
    Q_PROPERTY(GitItemModel *sourceHistory READ sourceHistory WRITE setSourceHistory NOTIFY sourceHistoryChanged FINAL)
    Q_PROPERTY(QString query READ query WRITE setQuery NOTIFY queryChanged FINAL)
    Q_PROPERTY(bool filtering READ filtering NOTIFY queryChanged FINAL)
    Q_PROPERTY(int count READ count NOTIFY countChanged FINAL)

public:
    explicit GitHistoryFilterModel(QObject *parent = nullptr);

    GitItemModel *sourceHistory() const { return m_sourceHistory; }
    void setSourceHistory(GitItemModel *model);

    QString query() const { return m_query; }
    void setQuery(const QString &query);
    bool filtering() const { return !m_normalizedQuery.isEmpty(); }
    int count() const { return rowCount(); }

    QHash<int, QByteArray> roleNames() const override;

    Q_INVOKABLE QVariantMap itemAt(int proxyRow) const;
    Q_INVOKABLE int rowOfHash(const QString &hash) const;
    Q_INVOKABLE int sourceRowOfHash(const QString &hash) const;
    Q_INVOKABLE int sourceRowForProxyRow(int proxyRow) const;
    Q_INVOKABLE int proxyRowForSourceRow(int sourceRow) const;

signals:
    void sourceHistoryChanged();
    void queryChanged();
    void countChanged();

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const override;

private:
    void syncCount();

    QPointer<GitItemModel> m_sourceHistory;
    QString m_query;
    QString m_normalizedQuery;
    int m_lastCount = 0;
};
