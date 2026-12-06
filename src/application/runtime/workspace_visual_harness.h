#pragma once

#include <QString>

#include <memory>

class QGuiApplication;
class QLockFile;
class QQuickWindow;
class SessionModel;

namespace span::terminal {
class TerminalManager;
}

namespace span::workspace {
class WorkspaceLayout;
}

namespace span::application {
class AppearanceSettings;
class ProjectWorkspaceRegistry;
class SettingsStore;
class WorkspaceController;
}

namespace span::application::runtime {

struct InternalLaunchOptions;

struct WorkspaceVisualHarnessContext {
    AppearanceSettings *appearance = nullptr;
    span::workspace::WorkspaceLayout *layout = nullptr;
    QString expectedGraphicsNotice;
};

int runGalleryApplication(QGuiApplication &app, const InternalLaunchOptions &options);

class IsolatedRunData final {
public:
    static std::unique_ptr<IsolatedRunData> create(QString *errorMessage);
    ~IsolatedRunData();

    IsolatedRunData(const IsolatedRunData &) = delete;
    IsolatedRunData &operator=(const IsolatedRunData &) = delete;

    QString path() const { return m_path; }

private:
    IsolatedRunData(QString path, std::unique_ptr<QLockFile> owner);

    QString m_path;
    std::unique_ptr<QLockFile> m_owner;
};

std::unique_ptr<IsolatedRunData> isolateVisualHarnessPersistence(const InternalLaunchOptions &options,
                                                                 SettingsStore &store, QString *errorMessage = nullptr);

void applyVisualHarnessState(const InternalLaunchOptions &options, AppearanceSettings &appearance,
                             span::application::ProjectWorkspaceRegistry &projects,
                             span::application::WorkspaceController &workspaceController);

void createVisualHarnessTerminals(
    const InternalLaunchOptions &options,
    const SessionModel &sessionModel,
    span::terminal::TerminalManager &terminalManager);

void configureGalleryWindow(const InternalLaunchOptions &options, QQuickWindow *window);

void configureWorkspaceShotWindow(const InternalLaunchOptions &options, QQuickWindow *window,
                                  const WorkspaceVisualHarnessContext &context = {});
}
