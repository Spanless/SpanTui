#include "test_suite_runner.h"

#include <QGuiApplication>

#include <memory>

namespace spantui::test {
std::unique_ptr<QObject> createTextBufferTest();
std::unique_ptr<QObject> createEditorControllerTest();
std::unique_ptr<QObject> createDocumentManagerTest();
std::unique_ptr<QObject> createMarkdownNetworkPolicyTest();
std::unique_ptr<QObject> createCodeViewportTest();
} // namespace spantui::test

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    auto textBuffer = spantui::test::createTextBufferTest();
    auto editorController = spantui::test::createEditorControllerTest();
    auto documentManager = spantui::test::createDocumentManagerTest();
    auto markdownNetworkPolicy = spantui::test::createMarkdownNetworkPolicyTest();
    auto codeViewport = spantui::test::createCodeViewportTest();
    return spantui::test::runSuites(argc, argv,
                                    {
                                        {"TextBufferTest", textBuffer.get()},
                                        {"EditorControllerTest", editorController.get()},
                                        {"DocumentManagerTest", documentManager.get()},
                                        {"MarkdownNetworkPolicyTest", markdownNetworkPolicy.get()},
                                        {"CodeViewportTest", codeViewport.get()},
                                    });
}
