#pragma once

#include <QHash>
#include <QSharedPointer>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QVector>

struct GitDiffLine {
    enum Kind : quint8 { Context, Add, Delete };
    QString text;
    int oldLine = 0;
    int newLine = 0;
    Kind kind = Context;
};

struct GitDiffBody {
    QVector<GitDiffLine> lines;
    int additions = 0;
    int deletions = 0;
    int totalLines = 0;
    bool truncated = false;
    bool tooLarge = false;
    QString error;
    bool binary = false;
    size_t digest = 0;
    qsizetype bytes = 0;

    void append(GitDiffLine::Kind kind, int oldLine, int newLine, QString text);
    QVariantMap toVariant() const;

private:
    mutable QVariantMap m_cachedVariant;
    mutable QString m_cachedError;
    mutable qsizetype m_cachedLineCount = -1;
    mutable int m_cachedAdditions = 0;
    mutable int m_cachedDeletions = 0;
    mutable int m_cachedTotalLines = 0;
    mutable size_t m_cachedDigest = 0;
    mutable bool m_cachedTruncated = false;
    mutable bool m_cachedTooLarge = false;
    mutable bool m_cachedBinary = false;
    mutable bool m_cachedVariantValid = false;
};
using GitDiffBodyPtr = QSharedPointer<const GitDiffBody>;

struct GitDiffFile {
    QVariantMap item;
    GitDiffBodyPtr body;
};

class GitDiffStore {
public:
    explicit GitDiffStore(qsizetype budgetBytes = qsizetype(32) * 1024 * 1024);

    void clear();
    GitDiffBodyPtr find(const QString &path);
    bool contains(const QString &path) const;
    bool insert(const QString &path, GitDiffBodyPtr body);
    void remove(const QString &path);
    QStringList paths() const;
    qsizetype bytes() const;
    int size() const;

private:
    void touch(const QString &path);
    void evictOverBudget();

    QHash<QString, GitDiffBodyPtr> m_bodies;
    QStringList m_order;
    qsizetype m_bytes = 0;
    qsizetype m_budget = 0;
};
