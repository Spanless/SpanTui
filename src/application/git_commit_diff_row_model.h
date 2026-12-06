#pragma once

#include "git/git_repository_service.h"

#include <QAbstractListModel>
#include <QHash>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QTimer>

#include <vector>

// Not final: qml_types.h derives a QML registration wrapper from default-constructible foreign types.
class GitCommitDiffRowModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(GitItemModel *sourceModel READ sourceModel WRITE setSourceModel NOTIFY sourceModelChanged FINAL)
    Q_PROPERTY(bool grouped READ grouped WRITE setGrouped NOTIFY groupedChanged FINAL)
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged FINAL)
    Q_PROPERTY(int count READ count NOTIFY countChanged FINAL)
    Q_PROPERTY(int fileCount READ fileCount NOTIFY summaryChanged FINAL)
    Q_PROPERTY(int totalAdditions READ totalAdditions NOTIFY summaryChanged FINAL)
    Q_PROPERTY(int totalDeletions READ totalDeletions NOTIFY summaryChanged FINAL)
    Q_PROPERTY(int statSingleChars READ statSingleChars NOTIFY summaryChanged FINAL)
    Q_PROPERTY(int statPairChars READ statPairChars NOTIFY summaryChanged FINAL)
    Q_PROPERTY(bool anyExpanded READ anyExpanded NOTIFY expansionChanged FINAL)

public:
    enum Role {
        IsHeaderRole = Qt::UserRole + 1,
        DirPathRole,
        FilePathRole,
        OldPathRole,
        GitStatusRole,
        AdditionsRole,
        DeletionsRole,
        BinaryRole,
        DirOpenRole,
        ExpandedRole,
    };

    explicit GitCommitDiffRowModel(QObject *parent = nullptr);

    GitItemModel *sourceModel() const { return m_sourceModel; }
    void setSourceModel(GitItemModel *model);

    bool grouped() const { return m_grouped; }
    void setGrouped(bool grouped);

    bool active() const { return m_active; }
    void setActive(bool active);

    int count() const { return int(m_rows.size()); }
    int fileCount() const { return m_fileCount; }
    int totalAdditions() const { return m_totalAdditions; }
    int totalDeletions() const { return m_totalDeletions; }
    int statSingleChars() const { return m_statSingleChars; }
    int statPairChars() const { return m_statPairChars; }
    bool anyExpanded() const { return !m_expandedPaths.isEmpty(); }

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    Q_INVOKABLE void togglePath(const QString &path);
    Q_INVOKABLE void toggleDir(const QString &dir);
    Q_INVOKABLE void setAllExpanded(bool expanded);
    Q_INVOKABLE void ensureFresh();
    Q_INVOKABLE bool isDirCollapsed(const QString &dir) const { return m_collapsedDirs.contains(dir); }
    Q_INVOKABLE bool isPathExpanded(const QString &path) const { return m_expandedPaths.contains(path); }

signals:
    void sourceModelChanged();
    void groupedChanged();
    void activeChanged();
    void countChanged();
    void summaryChanged();
    void expansionChanged();

private:
    struct Row {
        bool isHeader = false;
        QString dirPath;
        QString filePath;
        QString oldPath;
        QString gitStatus;
        int additions = 0;
        int deletions = 0;
        bool binary = false;
        bool dirOpen = true;
        bool expanded = false;

        bool sameIdentity(const Row &other) const
        {
            return isHeader == other.isHeader && dirPath == other.dirPath && filePath == other.filePath;
        }
        bool operator==(const Row &other) const
        {
            return isHeader == other.isHeader && dirPath == other.dirPath && filePath == other.filePath
                && oldPath == other.oldPath && gitStatus == other.gitStatus && additions == other.additions
                && deletions == other.deletions && binary == other.binary && dirOpen == other.dirOpen
                && expanded == other.expanded;
        }
    };

    void clearViewState();
    void scheduleRebuild();
    void resetStateAndRebuild();
    void rebuild();
    void syncCount();

    QPointer<GitItemModel> m_sourceModel;
    QTimer m_rebuildTimer;
    bool m_grouped = false;
    bool m_active = true;
    bool m_dirty = false;
    int m_lastCount = 0;
    int m_fileCount = 0;
    int m_totalAdditions = 0;
    int m_totalDeletions = 0;
    int m_statSingleChars = 0;
    int m_statPairChars = 0;

    std::vector<Row> m_rows;
    QHash<QString, std::vector<Row>> m_groupedFiles;
    QSet<QString> m_allFilePaths;
    QSet<QString> m_expandedPaths;
    QSet<QString> m_collapsedDirs;
};
