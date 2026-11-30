#pragma once

#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>

class FileIconTheme final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool ready READ ready CONSTANT FINAL)

public:
    explicit FileIconTheme(QObject *parent = nullptr);

    bool ready() const;

    void setKnownNames(const QStringList &names);

    Q_INVOKABLE QString iconName(const QString &name,
                                 bool isDir,
                                 bool expanded = false,
                                 bool isRoot = false) const;

private:
    bool load();
    QString resolveName(const QString &iconId, const QString &fallback) const;
    static QStringList extensionCandidates(const QString &lowerFileName);

    bool m_ready = false;
    QString m_fileIcon = QStringLiteral("file");
    QString m_folderIcon = QStringLiteral("folder");
    QString m_folderExpandedIcon = QStringLiteral("folder-open");
    QString m_rootFolderIcon = QStringLiteral("folder");
    QString m_rootFolderExpandedIcon = QStringLiteral("folder-open");

    QHash<QString, QString> m_fileExtensions;
    QHash<QString, QString> m_fileNames;
    QSet<QString> m_knownNames;
};
