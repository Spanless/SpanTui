#include "test_suite_runner.h"

#include <QCoreApplication>

#include <memory>

namespace spantui::test {
std::unique_ptr<QObject> createTextBufferTest();
std::unique_ptr<QObject> createEditorControllerTest();
std::unique_ptr<QObject> createDocumentManagerTest();
std::unique_ptr<QObject> createMarkdownNetworkPolicyTest();
} // namespace spantui::test

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    auto textBuffer = spantui::test::createTextBufferTest();
    auto editorController = spantui::test::createEditorControllerTest();
    auto documentManager = spantui::test::createDocumentManagerTest();
    auto markdownNetworkPolicy = spantui::test::createMarkdownNetworkPolicyTest();
    return spantui::test::runSuites(argc, argv,
                                    {
                                        {"TextBufferTest", textBuffer.get()},
                                        {"EditorControllerTest", editorController.get()},
                                        {"DocumentManagerTest", documentManager.get()},
                                        {"MarkdownNetworkPolicyTest", markdownNetworkPolicy.get()},
                                    });
}
