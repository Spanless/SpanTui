#include "test_suite_runner.h"

#include <QCoreApplication>

#include <memory>

std::unique_ptr<QObject> createGhosttyEngineTest();
std::unique_ptr<QObject> createTerminalCoreWorkerTest();
std::unique_ptr<QObject> createTerminalInputRoutingTest();
std::unique_ptr<QObject> createTerminalPasteTest();
std::unique_ptr<QObject> createTerminalManagerTest();

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    auto ghosttyEngine = createGhosttyEngineTest();
    auto coreWorker = createTerminalCoreWorkerTest();
    auto inputRouting = createTerminalInputRoutingTest();
    auto paste = createTerminalPasteTest();
    auto manager = createTerminalManagerTest();
    return spantui::test::runSuites(argc, argv,
                                    {
                                        {"GhosttyEngineTest", ghosttyEngine.get()},
                                        {"TerminalCoreWorkerTest", coreWorker.get()},
                                        {"TerminalInputRoutingTest", inputRouting.get()},
                                        {"TerminalPasteTest", paste.get()},
                                        {"TerminalManagerTest", manager.get()},
                                    });
}
