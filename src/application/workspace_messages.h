#pragma once

class DocumentManager;
class FileTreeModel;
class GitRepositoryService;
class QObject;

namespace span::remote {
class RemoteFileModel;
}

namespace span::application {

void connectFileTreeMessages(FileTreeModel *files, QObject *lifetime);
void connectGitMessages(GitRepositoryService *git, QObject *lifetime);
void connectDocumentMessages(DocumentManager *documents);
void connectRemoteFileMessages(span::remote::RemoteFileModel *files, QObject *lifetime);

}
