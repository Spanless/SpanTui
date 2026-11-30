#include "application/gui_application.h"
#include "application/single_instance_router.h"
#include "test_suite_runner.h"

#include <QByteArrayView>
#include <QCoreApplication>
#include <QDebug>
#include <QStandardPaths>

#include <memory>

namespace spantui::test {
std::unique_ptr<QObject> createSettingsTest();
std::unique_ptr<QObject> createWorkspaceControllerTest();
std::unique_ptr<QObject> createProjectWorkspaceRegistryTest();
std::unique_ptr<QObject> createSingleInstanceRouterTest();
std::unique_ptr<QObject> createLaunchOptionsTest();
std::unique_ptr<QObject> createGraphicsModeServiceTest();
std::unique_ptr<QObject> createShortcutRegistryTest();
std::unique_ptr<QObject> createUpdateServiceTest();
std::unique_ptr<QObject> createResourceMonitorTest();
std::unique_ptr<QObject> createWindowChromeClampTest();
std::unique_ptr<QObject> createWorkspaceSessionRoutingTest();
std::unique_ptr<QObject> createMessageCenterTest();
} // namespace spantui::test

int main(int argc, char **argv)
{
    if (argc >= 2 && QByteArrayView(argv[1]) == "--single-instance-client") {
        QCoreApplication app(argc, argv);
        const QStringList args = app.arguments();
        if (args.size() != 4) return 64;
        span::application::SingleInstanceRouter router(nullptr, args.at(2));
        QString error;
        const auto result = router.startOrForward(args.at(3), &error);
        if (result == span::application::SingleInstanceRouter::StartResult::Forwarded) return 0;
        if (result == span::application::SingleInstanceRouter::StartResult::Rejected) {
            qCritical().noquote() << "Rejected:" << error;
            return 2;
        }
        qCritical().noquote() << "route result" << static_cast<int>(result) << error;
        return 1;
    }

    span::application::GuiApplication app(argc, argv);
    QStandardPaths::setTestModeEnabled(true);

    auto settings = spantui::test::createSettingsTest();
    auto controller = spantui::test::createWorkspaceControllerTest();
    auto projects = spantui::test::createProjectWorkspaceRegistryTest();
    auto singleInstance = spantui::test::createSingleInstanceRouterTest();
    auto launchOptions = spantui::test::createLaunchOptionsTest();
    auto graphicsMode = spantui::test::createGraphicsModeServiceTest();
    auto shortcuts = spantui::test::createShortcutRegistryTest();
    auto updateService = spantui::test::createUpdateServiceTest();
    auto resourceMonitor = spantui::test::createResourceMonitorTest();
    auto windowChromeClamp = spantui::test::createWindowChromeClampTest();
    auto sessionRouting = spantui::test::createWorkspaceSessionRoutingTest();
    auto messageCenter = spantui::test::createMessageCenterTest();

    return spantui::test::runSuites(argc, argv,
                                    {
                                        {"SettingsTest", settings.get()},
                                        {"WorkspaceControllerTest", controller.get()},
                                        {"ProjectWorkspaceRegistryTest", projects.get()},
                                        {"SingleInstanceRouterTest", singleInstance.get()},
                                        {"LaunchOptionsTest", launchOptions.get()},
                                        {"GraphicsModeServiceTest", graphicsMode.get()},
                                        {"ShortcutRegistryTest", shortcuts.get()},
                                        {"UpdateServiceTest", updateService.get()},
                                        {"ResourceMonitorTest", resourceMonitor.get()},
                                        {"WindowChromeClampTest", windowChromeClamp.get()},
                                        {"WorkspaceSessionRoutingTest", sessionRouting.get()},
                                        {"MessageCenterTest", messageCenter.get()},
                                    });
}
