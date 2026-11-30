#include "test_suite_runner.h"

#include <QCoreApplication>

#include <memory>

std::unique_ptr<QObject> createSshAskpassTest();
std::unique_ptr<QObject> createRemoteHostRegistryTest();

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    auto askpass = createSshAskpassTest();
    auto hostRegistry = createRemoteHostRegistryTest();
    return spantui::test::runSuites(argc, argv,
                                    {
                                        {"SshAskpassTest", askpass.get()},
                                        {"RemoteHostRegistryTest", hostRegistry.get()},
                                    });
}
