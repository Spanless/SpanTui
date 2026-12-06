#include "application/gui_application.h"
#include "application/launch_options.h"
#include "application/message_center.h"
#include "core/core_constants.h"
#include "core/product_identity.h"
#include "core/product_paths.h"
#include "application/runtime/internal_launch_options.h"
#include "application/runtime/terminal_application.h"
#include "application/runtime/workspace_application.h"
#include "platform/diagnostics/launch_logging.h"
#include "platform/crash_handler.h"
#include "platform/graphics_adapter.h"
#include "platform/native_dialog.h"
#include "platform/process_containment.h"
#include "remote/ssh_askpass.h"
#include "terminal/core/terminal_viewport_trace.h"
#include "terminal/api/platform_terminal.h"

#include <QCoreApplication>
#include <QDir>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QIcon>
#include <QQuickStyle>

int main(int argc, char *argv[])
{
    // Answer SSH_ASKPASS before GUI, logging, or data-root setup.
    if (span::remote::isAskpassInvocation(argc)) {
        return span::remote::runAskpassClient(argc, argv);
    }

    span::platform::configureGraphicsEnvironment();
    span::application::GuiApplication app(argc, argv);
    QGuiApplication::setOrganizationName(QStringLiteral("Span"));
    QGuiApplication::setApplicationName(span::core::kProductName);
    QGuiApplication::setApplicationDisplayName(
        span::core::productImageName());
    QGuiApplication::setApplicationVersion(QStringLiteral(SPANTUI_VERSION));

    const QStringList arguments = QCoreApplication::arguments();
    const span::application::LaunchOptions launchOptions =
        span::application::parseLaunchOptions(arguments);
    const auto internalOptions =
        span::application::runtime::parseInternalLaunchOptions(
            arguments);
    const QString platform = QGuiApplication::platformName();
    const bool failureDialogs = !internalOptions.headless
        && !internalOptions.isolatedVisualHarness()
        && platform != QLatin1String("offscreen")
        && platform != QLatin1String("minimal");
    // Before any side effect: invalid arguments must not touch the data root.
    if (!launchOptions.valid()) {
        qCritical().noquote() << launchOptions.error;
        if (failureDialogs) {
            span::platform::dialogs::showError(
                QGuiApplication::applicationDisplayName(), launchOptions.error);
        }
        return 2;
    }
    span::core::ProductPaths::setRootOverride(launchOptions.dataDir);
    span::terminal::setPreferSystemConsoleHost(internalOptions.systemConPty);
    if (internalOptions.traceViewport) {
        span::terminal::TerminalViewportTrace::setEnabled(*internalOptions.traceViewport);
    }

    // Before crash handler and launch log create the root.
    const QString legacyRootWarning = span::core::ProductPaths::moveLegacyDefaultRoot();
    crash_handler::install(span::core::ProductPaths::crashLogDirectory());
    span::platform::diagnostics::installLaunchLogging();
    span::platform::diagnostics::setLaunchFailureDialogsEnabled(failureDialogs);
    span::application::MessageCenter messageCenter;
    messageCenter.attachToQtLogging();
    if (!legacyRootWarning.isEmpty()) {
        qWarning().noquote() << legacyRootWarning;
    }

    span::core::ProductPaths::installApplicationSettings();

    Q_INIT_RESOURCE(spantui_brand);
    Q_INIT_RESOURCE(spantui_fonts);
    Q_INIT_RESOURCE(ui_icons);
    QGuiApplication::setWindowIcon(
        QIcon(QStringLiteral(":/assets/brand/spantui.ico")));
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    const QDir bundledFonts(QStringLiteral(":/fonts"));
    for (const QString &face : bundledFonts.entryList({QStringLiteral("*.ttf")}, QDir::Files)) {
        const QString path = bundledFonts.filePath(face);
        if (QFontDatabase::addApplicationFont(path) < 0) {
            qWarning().noquote() << "Failed to register bundled font:" << path;
        }
    }

    span::platform::process::installApplicationContainment();

    const int exitCode = launchOptions.terminalMode
        ? span::application::runtime::runTerminalApplication(
              app, launchOptions, internalOptions.headless)
        : span::application::runtime::runWorkspaceApplication(
              app, launchOptions, internalOptions);
    if (exitCode != 0) {
        span::platform::diagnostics::reportLaunchFailure(
            span::platform::diagnostics::LaunchFailure::Start);
    }
    return exitCode;
}
