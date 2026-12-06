#include "documents/markdown_document_renderer.h"
#include "documents/markdown_gfm_adapter.h"
#include "documents/markdown_network_policy.h"
#include "documents/markdown_remote_image_loader.h"

#include <QBuffer>
#include <QHash>
#include <QImage>
#include <QImageReader>
#include <QLatin1StringView>
#include <QPointer>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextImageFormat>
#include <QTimer>

#include <memory>

namespace {

QByteArray makeTestPng(int width, int height)
{
    QImage image(width, height, QImage::Format_ARGB32);
    image.fill(Qt::blue);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return bytes;
}

qreal imageWidthForUrl(const QTextDocument &document, const QString &url)
{
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (!fragment.isValid() || !fragment.charFormat().isImageFormat()) continue;
            const QTextImageFormat format = fragment.charFormat().toImageFormat();
            if (format.name() == url) return format.width();
        }
    }
    return -1.0;
}

Qt::Alignment blockAlignmentForImage(const QTextDocument &document, const QString &url)
{
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (!fragment.isValid() || !fragment.charFormat().isImageFormat()) continue;
            if (fragment.charFormat().toImageFormat().name() == url) return block.blockFormat().alignment();
        }
    }
    return Qt::Alignment();
}

void waitEventLoopTick(QObject *context)
{
    bool ticked = false;
    QTimer::singleShot(0, context, [&ticked]() { ticked = true; });
    QVERIFY(QTest::qWaitFor([&]() { return ticked; }, 2000));
}

class LocalImageServer final : public QObject {
public:
    explicit LocalImageServer(QObject *parent = nullptr) : QObject(parent), m_server(this)
    {
        connect(&m_server, &QTcpServer::newConnection, this, [this]() {
            while (QTcpSocket *socket = m_server.nextPendingConnection()) {
                auto buffer = std::make_shared<QByteArray>();
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, this, [this, socket, buffer]() {
                    buffer->append(socket->readAll());
                    const qsizetype headerEnd = buffer->indexOf("\r\n\r\n");
                    if (headerEnd < 0) return;
                    const qsizetype lineEnd = buffer->indexOf("\r\n");
                    const QList<QByteArray> parts = buffer->left(lineEnd).split(' ');
                    const QByteArray path = parts.size() >= 2 ? parts.at(1) : QByteArray("/");
                    if (path == "/hang.png" || path == "/hang-fail.png") {
                        if (path == "/hang.png") ++m_hangRequests;
                        m_heldSocket = socket;
                        return;
                    }
                    const QByteArray body = m_routes.value(path);
                    QByteArray response = "HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(body.size())
                        + "\r\nConnection: close\r\n\r\n";
                    response.append(body);
                    socket->write(response);
                    socket->disconnectFromHost();
                });
            }
        });
    }

    bool listen() { return m_server.listen(QHostAddress::LocalHost, 0); }
    quint16 port() const { return m_server.serverPort(); }
    void addRoute(const QByteArray &path, const QByteArray &body) { m_routes.insert(path, body); }
    QTcpSocket *heldSocket() const { return m_heldSocket.data(); }
    int hangRequests() const { return m_hangRequests; }

    void releaseHeldSocket(const QByteArray &body)
    {
        if (!m_heldSocket) return;
        QByteArray response =
            "HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n";
        response.append(body);
        m_heldSocket->write(response);
        m_heldSocket->disconnectFromHost();
    }

private:
    QTcpServer m_server;
    QHash<QByteArray, QByteArray> m_routes;
    QPointer<QTcpSocket> m_heldSocket;
    int m_hangRequests = 0;
};

MarkdownRemoteImageLoader::NetworkPolicy loopbackTestPolicy()
{
    return {
        [](const QUrl &url) {
            return (url.scheme() == QLatin1StringView("http") || url.scheme() == QLatin1StringView("https"))
                && url.host() == QLatin1StringView("127.0.0.1");
        },
        [](const QHostAddress &address) { return address == QHostAddress::LocalHost; },
    };
}

} // namespace

class MarkdownNetworkPolicyTest final : public QObject {
    Q_OBJECT

private slots:
    void rejectsUnsafeUrls_data();
    void rejectsUnsafeUrls();
    void acceptsPublicUrls_data();
    void acceptsPublicUrls();
    void classifiesResolvedAddresses_data();
    void classifiesResolvedAddresses();
    void adaptsGfmHtmlAndCodeSpans();
    void adaptsIndentedHtmlAndBlocksDangerousTagsAndUrls();
    void rendererSkipsDuplicateDecorationsAndNoImageResize();
    void loadsRemoteImagesAsyncAndHonorsCancellation();
};

void MarkdownNetworkPolicyTest::rejectsUnsafeUrls_data()
{
    QTest::addColumn<QUrl>("url");
    const auto row = [](const char *name, const char *url) {
        QTest::newRow(name) << QUrl(QString::fromLatin1(url));
    };
    row("loopback", "http://127.0.0.1/a.png");
    row("loopback-v6", "http://[::1]/a.png");
    row("unspecified", "http://0.0.0.0/a.png");
    row("private-v4", "https://10.0.0.1/a.png");
    row("cloud-metadata", "http://169.254.169.254/latest/meta-data");
    row("mapped-private-v4", "http://[::ffff:10.0.0.1]/a.png");
    row("mapped-private-192", "http://[::ffff:192.168.1.1]/a.png");
    row("mapped-carrier-grade", "http://[::ffff:100.64.0.1]/a.png");
    row("unique-local-v6", "http://[fd00::1]/a.png");
    row("unique-local-fc00", "http://[fc00::1]/a.png");
    row("link-local-v6", "http://[fe80::1]/a.png");
    row("localhost", "https://localhost/a.png");
    row("localhost-uppercase", "https://LOCALHOST/a.png");
    row("localhost-trailing-dot", "https://localhost./a.png");
    row("localhost-subdomain", "https://api.localhost/a.png");
    row("local-suffix", "https://host.local/a.png");
    row("local-suffix-trailing-dot", "https://printer.local./a.png");
    row("internal-suffix", "https://svc.internal/a.png");
    row("credentials", "https://user@example.test/a.png");
    row("credentials-with-password", "https://user:secret@example.test/a.png");
    row("file", "file:///tmp/a.png");
    row("downgraded-scheme", "ftp://example.test/a.png");
    row("data-uri", "data:image/png;base64,AAAA");
    row("no-host", "https:///a.png");
    row("relative", "images/a.png");
}

void MarkdownNetworkPolicyTest::rejectsUnsafeUrls()
{
    QFETCH(QUrl, url);
    QVERIFY(!MarkdownNetworkPolicy::isUrlAllowed(url));
}

void MarkdownNetworkPolicyTest::acceptsPublicUrls_data()
{
    QTest::addColumn<QUrl>("url");
    const auto row = [](const char *name, const char *url) {
        QTest::newRow(name) << QUrl(QString::fromLatin1(url));
    };
    row("public-host", "https://example.test/a.png");
    row("public-host-port", "https://example.test:8443/a.png");
    row("local-is-only-a-suffix", "https://notlocal.test/a.png");
    row("public-v4-http", "http://8.8.8.8/a.png");
    row("public-v4-https", "https://8.8.8.8/a.png");
    row("public-v6", "https://[2606:4700::1111]/a.png");
}

void MarkdownNetworkPolicyTest::acceptsPublicUrls()
{
    QFETCH(QUrl, url);
    QVERIFY(MarkdownNetworkPolicy::isUrlAllowed(url));
}

void MarkdownNetworkPolicyTest::classifiesResolvedAddresses_data()
{
    QTest::addColumn<QString>("address");
    QTest::addColumn<bool>("isPublic");
    const auto row = [](const char *address, bool isPublic) {
        QTest::newRow(address) << QString::fromLatin1(address) << isPublic;
    };
    row("127.0.0.1", false);
    row("127.255.255.254", false);
    row("0.0.0.0", false);
    row("0.1.2.3", false);
    row("10.255.255.255", false);
    row("169.254.169.254", false);
    row("255.255.255.255", false);
    row("100.63.255.255", true);
    row("100.64.0.0", false);
    row("100.127.255.255", false);
    row("100.128.0.0", true);
    row("172.15.255.255", true);
    row("172.16.0.0", false);
    row("172.31.255.255", false);
    row("172.32.0.0", true);
    row("192.167.255.255", true);
    row("192.168.0.0", false);
    row("192.168.255.255", false);
    row("192.169.0.0", true);
    row("198.17.255.255", true);
    row("198.18.0.0", false);
    row("198.19.255.255", false);
    row("198.20.0.0", true);
    row("240.0.0.1", false);
    row("8.8.8.8", true);
    row("::1", false);
    row("::", false);
    row("::127.0.0.1", false);
    row("::ffff:0:127.0.0.1", false);
    row("64:ff9b::10.0.0.1", false);
    row("64:ff9b:1::10.0.0.1", false);
    row("100::1", false);
    row("2001::1", false);
    row("2001:db8::1", false);
    row("2002:7f00:1::1", false);
    row("2001:4860:4860::8888", true);
    row("fe80::1", false);
    row("febf::1", false);
    row("fc00::1", false);
    row("fdff:ffff::1", false);
    row("2606:4700::1111", true);
    row("::ffff:127.0.0.1", false);
    row("::ffff:169.254.169.254", false);
    row("::ffff:172.16.0.1", false);
    row("::ffff:8.8.8.8", true);
}

void MarkdownNetworkPolicyTest::classifiesResolvedAddresses()
{
    QFETCH(QString, address);
    QFETCH(bool, isPublic);
    const QHostAddress host(address);
    QVERIFY2(!host.isNull(), qPrintable(address));
    QCOMPARE(MarkdownNetworkPolicy::isPublicAddress(host), isPublic);
}

void MarkdownNetworkPolicyTest::adaptsGfmHtmlAndCodeSpans()
{
    const MarkdownGfmAdapter::Result plain =
        MarkdownGfmAdapter::adapt(QStringLiteral("# Heading\n\n> [!IMPORTANT]\n> Note\r\n\n"), true);
    QVERIFY(plain.centeredBlocks.isEmpty());
    QVERIFY(plain.imageWidths.isEmpty());
    QCOMPARE(plain.markdown, QStringLiteral("# Heading\n\n> **Important**\n> Note"));

    const MarkdownGfmAdapter::Result quotedAttrs = MarkdownGfmAdapter::adapt(
        QStringLiteral(R"(<img alt="width=999" width=320 src='https://example.test/a.png'>)"), true);
    QVERIFY(quotedAttrs.centeredBlocks.isEmpty());
    QCOMPARE(quotedAttrs.imageWidths.value(QStringLiteral("https://example.test/a.png")), 320.0);
    QCOMPARE(quotedAttrs.markdown, QStringLiteral("![width=999](<https://example.test/a.png>)"));

    const MarkdownGfmAdapter::Result centered = MarkdownGfmAdapter::adapt(
        QStringLiteral(
            "<div align=\"center\">\n<img src=\"https://example.test/logo.png\" width=\"240\" alt=\"Logo\">\n</div>"),
        true);
    QVERIFY(!centered.centeredBlocks.isEmpty());
    QVERIFY(!centered.markdown.contains(QStringLiteral("SPANTUI_CENTER_")));
    QCOMPARE(centered.imageWidths.value(QStringLiteral("https://example.test/logo.png")), 240.0);

    const QString pictureSource = QStringLiteral(
        "<picture>\n"
        "    <source media=\"(prefers-color-scheme: dark)\" srcset=\"https://example.test/dark.png 2x\">\n"
        "    <source media=\"(prefers-color-scheme: light)\" srcset=\"https://example.test/light.png\">\n"
        "    <img src=\"https://example.test/fallback.png\" width=\"180\" alt=\"Hero\">\n"
        "</picture>");
    const MarkdownGfmAdapter::Result darkPicture = MarkdownGfmAdapter::adapt(pictureSource, true);
    const MarkdownGfmAdapter::Result lightPicture = MarkdownGfmAdapter::adapt(pictureSource, false);
    QCOMPARE(darkPicture.markdown, QStringLiteral("![Hero](<https://example.test/dark.png>)"));
    QCOMPARE(darkPicture.imageWidths.value(QStringLiteral("https://example.test/dark.png")), 180.0);
    QCOMPARE(lightPicture.markdown, QStringLiteral("![Hero](<https://example.test/light.png>)"));
    QCOMPARE(lightPicture.imageWidths.value(QStringLiteral("https://example.test/light.png")), 180.0);

    const MarkdownGfmAdapter::Result sanitized = MarkdownGfmAdapter::adapt(
        QStringLiteral("Before<script>alert(1)</script><style>body{}</style><iframe src=\"x\">y</iframe>After"), true);
    QCOMPARE(sanitized.markdown, QStringLiteral("BeforeAfter"));

    QString backticks = QStringLiteral("x ");
    for (int i = 0; i < 200; ++i) backticks += QString(i + 3, QLatin1Char('`')) + QLatin1Char(' ');
    backticks +=
        QStringLiteral("`<img src=\"https://example.test/code.png\">` <img src=\"https://example.test/ok.png\">");
    const MarkdownGfmAdapter::Result backtickResult = MarkdownGfmAdapter::adapt(backticks, true);
    QVERIFY(backtickResult.markdown.contains(QStringLiteral("`<img src=\"https://example.test/code.png\">`")));
    QVERIFY(backtickResult.markdown.contains(QStringLiteral("![](<https://example.test/ok.png>)")));
}

void MarkdownNetworkPolicyTest::adaptsIndentedHtmlAndBlocksDangerousTagsAndUrls()
{
    const QString indentedCenter =
        QStringLiteral("<div align=\"center\">\n"
                       "    <img src=\"https://example.test/logo_(1).png\" width=\"240px\" alt=\"Logo\">\n"
                       "    <h1>Hello</h1>\n"
                       "</div>");
    const MarkdownGfmAdapter::Result centered = MarkdownGfmAdapter::adapt(indentedCenter, true);
    QCOMPARE(centered.imageWidths.value(QStringLiteral("https://example.test/logo_(1).png")), 240.0);
    QVERIFY(centered.markdown.contains(QStringLiteral("![Logo](<https://example.test/logo_(1).png>)")));
    QVERIFY(centered.markdown.contains(QStringLiteral("# Hello")));
    QVERIFY(!centered.centeredBlocks.isEmpty());

    const MarkdownGfmAdapter::Result alertCode =
        MarkdownGfmAdapter::adapt(QStringLiteral("```md\n> [!IMPORTANT]\n```\n\n> [!IMPORTANT]\n> Real"), true);
    QVERIFY(alertCode.markdown.contains(QStringLiteral("```md\n> [!IMPORTANT]\n```")));
    QVERIFY(alertCode.markdown.contains(QStringLiteral("\n\n> **Important**\n> Real")));

    const MarkdownGfmAdapter::Result dangerous =
        MarkdownGfmAdapter::adapt(QStringLiteral("A<embed src=\"x\"><iframe src=\"y\" /><script>tail"
                                                 "<a href=\"javascript:alert(1)\">js</a>"
                                                 "<a href=\"file:///etc/passwd\">f</a>"
                                                 "<img src=\"data:image/svg+xml,abc\" alt=\"d\">"
                                                 "<code>`tick`</code><code> padded </code>"),
                                  true);
    QVERIFY(!dangerous.markdown.contains(QStringLiteral("<embed")));
    QVERIFY(!dangerous.markdown.contains(QStringLiteral("<iframe")));
    QVERIFY(!dangerous.markdown.contains(QStringLiteral("<script")));
    QVERIFY(!dangerous.markdown.contains(QStringLiteral("javascript:")));
    QVERIFY(!dangerous.markdown.contains(QStringLiteral("file:///")));
    QVERIFY(!dangerous.markdown.contains(QStringLiteral("data:")));
    QVERIFY(dangerous.markdown.contains(QStringLiteral("`` `tick` ``")));
    QVERIFY(dangerous.markdown.contains(QStringLiteral("`  padded  `")));

    const MarkdownGfmAdapter::Result encodedBypass =
        MarkdownGfmAdapter::adapt(QStringLiteral("<a href=\"javascript&#58;alert(1)\">e1</a>"
                                                 "<a href=\"javascript&#x3a;alert(1)\">e2</a>"
                                                 "<a href=\"file&colon;///etc/passwd\">e3</a>"
                                                 "<a href=\"java&Tab;script:alert(1)\">e4</a>"
                                                 "<a href=\"java&NewLine;script:alert(1)\">e5</a>"
                                                 "<a href=\"/&#47;evil.test/x\">e6</a>"
                                                 "<img src=\"file&#58;///etc/passwd\" alt=\"e7\">"
                                                 "<a href=\"https://example.test/escape\\\">e8</a>"
                                                 "<img src=\"https://example.test/escape\\\" alt=\"e9\">"
                                                 "<a href=\"https://example.test/q?a=1&b=2\">ok1</a>"
                                                 "<a href=\"https://example.test/q?a=1&amp;b=2\">ok2</a>"
                                                 "<img src=\"https://example.test/w.png\" width=\"inf\" alt=\"w\">"),
                                  true);
    QVERIFY(!encodedBypass.markdown.contains(QStringLiteral("javascript")));
    QVERIFY(!encodedBypass.markdown.contains(QStringLiteral("file")));
    QVERIFY(!encodedBypass.markdown.contains(QStringLiteral("evil.test")));
    QVERIFY(!encodedBypass.markdown.contains(QStringLiteral("escape")));
    QVERIFY(encodedBypass.markdown.contains(QStringLiteral("[ok1](<https://example.test/q?a=1&b=2>)")));
    QVERIFY(encodedBypass.markdown.contains(QStringLiteral("[ok2](<https://example.test/q?a=1&amp;b=2>)")));
    QVERIFY(encodedBypass.markdown.contains(QStringLiteral("![w](<https://example.test/w.png>)")));
    QVERIFY(!encodedBypass.imageWidths.contains(QStringLiteral("https://example.test/w.png")));
}

void MarkdownNetworkPolicyTest::rendererSkipsDuplicateDecorationsAndNoImageResize()
{
    QTextDocument document;
    MarkdownDocumentRenderer renderer;
    renderer.attachDocument(&document);
    QSignalSpy finishedSpy(&renderer, &MarkdownDocumentRenderer::renderingFinished);

    renderer.setSource(QStringLiteral("# Title\n\nPlain text without images."));
    QVERIFY(QTest::qWaitFor([&]() { return finishedSpy.count() == 1; }, 5000));

    QSignalSpy contentsSpy(&document, &QTextDocument::contentsChanged);
    waitEventLoopTick(&document);
    QCOMPARE(contentsSpy.count(), 0);

    renderer.setMaximumImageWidth(360);
    waitEventLoopTick(&document);
    QCOMPARE(contentsSpy.count(), 0);

    const QString picUrl = QStringLiteral("https://example.test/pic.png");
    renderer.setMaximumImageWidth(400);
    renderer.setSource(
        QStringLiteral("<div align=\"center\">\n<img src=\"%1\" width=\"200\" alt=\"Pic\">\n</div>").arg(picUrl));
    QVERIFY(QTest::qWaitFor([&]() { return finishedSpy.count() == 2; }, 5000));

    QCOMPARE(blockAlignmentForImage(document, picUrl), Qt::AlignHCenter);
    QCOMPARE(imageWidthForUrl(document, picUrl), 200.0);
    QCOMPARE(renderer.remoteImageCount(), 1);

    QSignalSpy afterImageRenderSpy(&document, &QTextDocument::contentsChanged);
    waitEventLoopTick(&document);
    QCOMPARE(afterImageRenderSpy.count(), 0);

    renderer.setMaximumImageWidth(120);
    QVERIFY(QTest::qWaitFor([&]() { return qFuzzyCompare(imageWidthForUrl(document, picUrl), 120.0); }, 2000));
}

void MarkdownNetworkPolicyTest::loadsRemoteImagesAsyncAndHonorsCancellation()
{
    LocalImageServer server;
    QVERIFY(server.listen());
    const QByteArray pngA = makeTestPng(24, 16);
    const QByteArray pngB = makeTestPng(32, 16);
    server.addRoute("/a.png", pngA);
    server.addRoute("/b.png", pngB);
    server.addRoute("/bad.png", "not-a-valid-image");

    const QUrl urlA(QStringLiteral("http://127.0.0.1:%1/a.png").arg(server.port()));
    const QUrl urlB(QStringLiteral("http://127.0.0.1:%1/b.png").arg(server.port()));
    const QUrl urlBad(QStringLiteral("http://127.0.0.1:%1/bad.png").arg(server.port()));

    QTextDocument document;
    MarkdownDocumentRenderer renderer;
    renderer.setNetworkPolicyForTesting(loopbackTestPolicy());
    renderer.setMaximumImageWidth(200);
    renderer.attachDocument(&document);

    QSignalSpy finishedSpy(&renderer, &MarkdownDocumentRenderer::renderingFinished);
    renderer.setSource(
        QStringLiteral("![a](%1)\n\n![b](%2)\n\n![bad](%3)").arg(urlA.toString(), urlB.toString(), urlBad.toString()));
    QVERIFY(QTest::qWaitFor([&]() { return finishedSpy.count() == 1; }, 5000));
    QCOMPARE(renderer.remoteImageCount(), 3);
    QVERIFY(!renderer.remoteImagesAllowed());
    QCOMPARE(renderer.pendingRemoteImageCount(), 0);
    // Unloaded remote images without explicit width must not stretch to maximumImageWidth.
    QVERIFY(imageWidthForUrl(document, urlA.toString()) <= 0.0);

    renderer.allowRemoteImages();
    QVERIFY(renderer.remoteImagesAllowed());
    QVERIFY(QTest::qWaitFor(
        [&]() {
            return renderer.pendingRemoteImageCount() == 0 && renderer.remoteImageTotal() == 3
                && qFuzzyCompare(imageWidthForUrl(document, urlA.toString()), 24.0)
                && qFuzzyCompare(imageWidthForUrl(document, urlB.toString()), 32.0);
        },
        5000));
    QCOMPARE(renderer.remoteImageFailedCount(), 1);
    QCOMPARE(document.resource(QTextDocument::ImageResource, urlA).value<QImage>().size(), QSize(24, 16));
    QCOMPARE(document.resource(QTextDocument::ImageResource, urlB).value<QImage>().size(), QSize(32, 16));

    MarkdownRemoteImageLoader loader;
    loader.setNetworkPolicyForTesting(loopbackTestPolicy());
    QSignalSpy readySpy(&loader, &MarkdownRemoteImageLoader::imageReady);
    QSignalSpy cancelledSpy(&loader, &MarkdownRemoteImageLoader::cancelled);
    const QUrl hangUrl(QStringLiteral("http://127.0.0.1:%1/hang.png").arg(server.port()));
    loader.request({hangUrl});
    QCOMPARE(loader.pendingCount(), 1);
    QVERIFY(QTest::qWaitFor([&]() { return server.heldSocket() != nullptr; }, 5000));

    loader.cancel();
    QCOMPARE(cancelledSpy.count(), 1);
    QCOMPARE(loader.pendingCount(), 0);
    server.releaseHeldSocket(pngA);
    QVERIFY(QTest::qWaitFor([&]() { return server.heldSocket() == nullptr; }, 5000));
    waitEventLoopTick(&loader);
    QCOMPARE(readySpy.count(), 0);

    // Removing and re-adding an in-flight URL must not trigger a duplicate download.
    const int hangBefore = server.hangRequests();
    loader.request({hangUrl});
    QVERIFY(QTest::qWaitFor([&]() { return server.heldSocket() != nullptr; }, 5000));
    loader.request({});
    QCOMPARE(loader.pendingCount(), 0);
    loader.request({hangUrl});
    QCOMPARE(loader.pendingCount(), 1);
    server.releaseHeldSocket(pngA);
    QVERIFY(QTest::qWaitFor([&]() { return readySpy.count() == 1; }, 5000));
    QCOMPARE(server.hangRequests(), hangBefore + 1);
    QVERIFY(QTest::qWaitFor([&]() { return server.heldSocket() == nullptr; }, 5000));

    // A removed in-flight URL that fails must not pollute failedCount().
    const QUrl hangFailUrl(QStringLiteral("http://127.0.0.1:%1/hang-fail.png").arg(server.port()));
    loader.request({hangFailUrl});
    QVERIFY(QTest::qWaitFor([&]() { return server.heldSocket() != nullptr; }, 5000));
    loader.request({});
    server.releaseHeldSocket("not-a-valid-image");
    QVERIFY(QTest::qWaitFor([&]() { return server.heldSocket() == nullptr; }, 5000));
    waitEventLoopTick(&loader);
    QCOMPARE(loader.failedCount(), 0);

    // SVG badges containing <text> decode on the GUI thread without worker-thread QFont races.
    const QByteArray svgPayload =
        QByteArrayLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"40\" height=\"20\">"
                          "<rect width=\"40\" height=\"20\" fill=\"#2563eb\"/>"
                          "<text x=\"4\" y=\"15\" font-size=\"12\" fill=\"#ffffff\">ok</text></svg>");
    server.addRoute("/badge.svg", svgPayload);
    const QUrl svgUrl(QStringLiteral("http://127.0.0.1:%1/badge.svg").arg(server.port()));
    readySpy.clear();
    loader.request({svgUrl});
    QVERIFY(QTest::qWaitFor([&]() { return loader.pendingCount() == 0; }, 5000));
    if (QImageReader::supportedImageFormats().contains(QByteArrayLiteral("svg"))) {
        QCOMPARE(readySpy.count(), 1);
        const QImage badge = readySpy.constFirst().at(1).value<QImage>();
        QCOMPARE(badge.size(), QSize(40, 20));
    } else {
        QCOMPARE(loader.failedCount(), 1);
    }
}

namespace spantui::test {
std::unique_ptr<QObject> createMarkdownNetworkPolicyTest()
{
    return std::make_unique<MarkdownNetworkPolicyTest>();
}
} // namespace spantui::test

#include "markdown_network_policy_test.moc"
