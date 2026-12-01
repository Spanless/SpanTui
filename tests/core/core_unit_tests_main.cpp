#include "test_suite_runner.h"

#include <QCoreApplication>

#include <memory>

namespace spantui::test {
std::unique_ptr<QObject> createProductPathsTest();
std::unique_ptr<QObject> createWorkspaceDatabaseMigrationTest();
} // namespace spantui::test

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    auto productPaths = spantui::test::createProductPathsTest();
    auto dbMigration = spantui::test::createWorkspaceDatabaseMigrationTest();
    return spantui::test::runSuites(argc, argv,
                                    {
                                        {"ProductPathsTest", productPaths.get()},
                                        {"WorkspaceDatabaseMigrationTest", dbMigration.get()},
                                    });
}
