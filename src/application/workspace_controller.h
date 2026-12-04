#pragma once

#include "workspace/scope.h"
#include "workspace/workspace_layout.h"

#include <QObject>
#include <QPointer>
#include <QUrl>

class DocumentManager;
class GitWorktreeCommands;
class SessionModel;

namespace span::remote {
class RemoteHostContext;
class RemoteHostRegistry;
}
namespace span::terminal { class TerminalManager; }

namespace span::application {

class ProjectContext;
class ProjectWorkspaceRegistry;

class WorkspaceController final : public QObject {
    Q_OBJECT
    Q_MOC_INCLUDE("application/project_context.h")
    Q_MOC_INCLUDE("remote/remote_host_context.h")
    Q_PROPERTY(QString boundTerminalProjectPath READ boundTerminalProjectPath NOTIFY boundTerminalScopeChanged FINAL)
    Q_PROPERTY(QString boundRemoteHostId READ boundRemoteHostId NOTIFY boundTerminalScopeChanged FINAL)
    Q_PROPERTY(bool worktreeBusy READ worktreeBusy NOTIFY worktreeBusyChanged FINAL)

public:
    WorkspaceController(ProjectWorkspaceRegistry *projects, span::workspace::WorkspaceLayout *layout,
                        SessionModel *sessions, span::terminal::TerminalManager *terminals,
                        span::remote::RemoteHostRegistry *remotes = nullptr, QObject *parent = nullptr);

    QString boundTerminalProjectPath() const;
    QString boundRemoteHostId() const;
    bool worktreeBusy() const;
    void setWorktreeCommands(GitWorktreeCommands *commands);
    QStringList foregroundProjectPaths() const;

    QString showProjectManager();
    Q_INVOKABLE bool toggleSidePanel(const QString &zone);
    Q_INVOKABLE QString createProjectTile(const QString &kind,
                                          const QString &projectPath);
    Q_INVOKABLE QString createSession(const QString &projectPath,
                                      const QString &name = {},
                                      const QString &cwd = {},
                                      const QString &shellProfile = {});
    Q_INVOKABLE QString showSession(const QString &sessionId);
    Q_INVOKABLE bool focusTile(const QString &tileId);
    Q_INVOKABLE bool requestCloseTile(const QString &tileId);
    Q_INVOKABLE bool closeTerminalTile(const QString &tileId,
                                       bool terminateSession);
    Q_INVOKABLE bool removeSession(const QString &sessionId);
    Q_INVOKABLE bool removeProject(const QString &projectPath);

    Q_INVOKABLE QString worktreeNameProblem(const QString &name) const;
    Q_INVOKABLE QString worktreeLocationProblem(const QString &path) const;
    Q_INVOKABLE QString worktreeRootProblem(const QString &path) const;
    Q_INVOKABLE QString suggestedWorktreeRoot(const QString &projectPath) const;
    Q_INVOKABLE QString worktreeLocation(const QString &root, const QString &projectPath, const QString &name) const;
    Q_INVOKABLE QString worktreeFolderName(const QString &name) const;
    Q_INVOKABLE QString folderPathFromUrl(const QUrl &url) const;
    Q_INVOKABLE void requestWorktreeBases(const QString &projectPath);
    Q_INVOKABLE bool createWorktree(const QString &projectPath, const QString &name, const QString &base,
                                    const QString &location);
    Q_INVOKABLE bool deleteWorktree(const QString &projectPath, bool force = false);
    Q_INVOKABLE QString openProjectFolder(const QString &path, bool newTerminal = false);
    Q_INVOKABLE QString createRemoteSession(const QString &hostId);
    Q_INVOKABLE QString createSessionInBoundScope();
    Q_INVOKABLE bool removeRemoteHost(const QString &hostId);
    Q_INVOKABLE span::remote::RemoteHostContext *remoteContext(const QString &hostId) const;
    Q_INVOKABLE span::remote::RemoteHostContext *remoteContextForScope(const QString &scope) const;
    Q_INVOKABLE QString openFile(const QString &projectPath,
                                 const QString &filePath,
                                 int line = 1,
                                 int column = 1);
    // Never delegates to OS shell so Markdown links cannot execute binaries.
    Q_INVOKABLE QString openFileUrl(const QString &projectPath, const QUrl &fileUrl);
    Q_INVOKABLE QString openDiff(const QString &projectPath, const QString &scope, const QString &filePath,
                                 const QString &commitHash = {}, const QString &oldPath = {},
                                 const QString &status = {});
    Q_INVOKABLE span::application::ProjectContext *projectContext(const QString &projectPath) const;

signals:
    void errorOccurred(const QString &message);
    void boundTerminalScopeChanged();
    void worktreeBusyChanged();
    void worktreeBasesReady(const QString &projectPath, const QStringList &branches, const QString &current);
    void worktreeDeleteFailed(const QString &projectPath, const QString &error);

private:
    void discardProjectWork(const QString &projectPath);
    bool hasProjectWork(const QString &projectPath) const;
    bool continueEditorClose();
    void syncBoundTerminalProject();
    void syncForegroundProjects();
    span::workspace::Scope knownScope(const QString &scopeKey) const;
    void setBoundScope(const span::workspace::Scope &scope);
    DocumentManager *existingDocumentsForTile(const span::workspace::WorkspaceLayout::Tile &tile) const;

    ProjectWorkspaceRegistry *m_projects = nullptr;
    span::workspace::WorkspaceLayout *m_layout = nullptr;
    SessionModel *m_sessions = nullptr;
    span::terminal::TerminalManager *m_terminals = nullptr;
    span::remote::RemoteHostRegistry *m_remotes = nullptr;
    QPointer<GitWorktreeCommands> m_worktreeCommands;
    QString m_pendingEditorTileId;
    QPointer<DocumentManager> m_pendingDocuments;
    span::workspace::Scope m_boundScope;
    QStringList m_foregroundProjects;
};

}
