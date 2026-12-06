#pragma once

#include <QObject>
#include <QHash>
#include <QPointer>
#include "documents/document_manager.h"
#include "git/git_repository_service.h"
#include "workspace/file_tree_model.h"

namespace span::application {

class ProjectContext final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString projectPath READ projectPath CONSTANT FINAL)
    Q_PROPERTY(FileTreeModel *fileTree READ fileTree CONSTANT FINAL)
    Q_PROPERTY(GitRepositoryService *gitRepository READ gitRepository CONSTANT FINAL)

public:
    ProjectContext(QString projectPath, QString databasePath,
                   QObject *parent = nullptr);

    QString projectPath() const;
    FileTreeModel *fileTree() const;
    GitRepositoryService *gitRepository() const;
    void setIdle(bool idle);
    void setForeground(bool foreground);
    void setGitEnabled(bool enabled);

    Q_INVOKABLE DocumentManager *editorDocuments(const QString &tileId);
    Q_INVOKABLE DocumentManager *existingEditorDocuments(const QString &tileId) const;
    Q_INVOKABLE void releaseEditor(const QString &tileId);
    QString editorTileForFile(const QString &canonicalPath) const;
    QString editorTileForDiff(const QString &scope, const QString &commitHash, const QString &filePath) const;
signals:
    void editorDocumentsCreated(DocumentManager *documents);

private:
    void syncGitStatuses();
    QString m_projectPath;
    QString m_databasePath;
    FileTreeModel *m_fileTree = nullptr;
    GitRepositoryService *m_gitRepository = nullptr;
    bool m_foreground = true;
    bool m_gitEnabled = false;
    QHash<QString, QPointer<DocumentManager>> m_editors;
};

}
