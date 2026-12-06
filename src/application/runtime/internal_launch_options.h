#pragma once

#include "application/application_constants.h"

#include <QSize>
#include <QString>
#include <QStringList>

#include <optional>

namespace span::application::runtime {

struct InternalLaunchOptions {
    QString resourceReportPath;
    bool headless = false;
    bool isolatedWorkspace = false;
    bool systemConPty = false;
    std::optional<bool> traceViewport;

    QString gallery;
    QString galleryShotPath;
    QString galleryTheme = kThemeDark;

    bool workspaceShot = false;
    QString workspaceShotPath;
    QString workspaceShotTheme = kThemeDark;
    QString workspaceShotPage = QStringLiteral("workspace");
    QString workspaceShotRightTool;
    int workspaceShotDelayMs = 1600;
    bool workspaceShotTerminal = false;
    bool workspaceUiAudit = false;
    QString workspaceShotProjectPath;
    QString workspaceShotFilePath;
    QSize workspaceShotViewport = QSize(1600, 900);

    bool isolatedVisualHarness() const
    {
        return !gallery.isEmpty() || workspaceShot || workspaceUiAudit || isolatedWorkspace;
    }
};

InternalLaunchOptions parseInternalLaunchOptions(const QStringList &arguments);

}
