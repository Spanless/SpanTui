#include "test_suite_runner.h"

#include <QCoreApplication>

#include <memory>

namespace spantui::test {
std::unique_ptr<QObject> createSessionModelTest();
std::unique_ptr<QObject> createWorkspaceLayoutTest();
#ifdef Q_OS_WIN
std::unique_ptr<QObject> createFileTreeModelTest();
#endif
} // namespace spantui::test

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    auto sessionModel = spantui::test::createSessionModelTest();
    auto workspaceLayout = spantui::test::createWorkspaceLayoutTest();
#ifdef Q_OS_WIN
    auto fileTree = spantui::test::createFileTreeModelTest();
    return spantui::test::runSuites(argc, argv,
                                    {
                                        {"SessionModelTest", sessionModel.get()},
                                        {"WorkspaceLayoutTest", workspaceLayout.get()},
                                        {"FileTreeModelTest", fileTree.get()},
                                    });
#else
    return spantui::test::runSuites(argc, argv,
                                    {
                                        {"SessionModelTest", sessionModel.get()},
                                        {"WorkspaceLayoutTest", workspaceLayout.get()},
                                    });
#endif
}
