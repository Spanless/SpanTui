#include "test_suite_runner.h"

#include <QCoreApplication>

#include <memory>

std::unique_ptr<QObject> createSshCommandTest();
std::unique_ptr<QObject> createRemoteShellChannelTest();

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    auto sshCommand = createSshCommandTest();
    auto shellChannel = createRemoteShellChannelTest();
    return spantui::test::runSuites(argc, argv,
                                    {
                                        {"SshCommandTest", sshCommand.get()},
                                        {"RemoteShellChannelTest", shellChannel.get()},
                                    });
}
