#include "remote/remote_file_listing.h"
#include "remote/remote_file_model.h"
#include "remote/remote_shell_channel.h"

#include <QSet>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#include <memory>

using namespace span::remote;

class RemoteShellChannelTest final : public QObject {
    Q_OBJECT

private slots:
    void parserSkipsLoginNoiseAndSplitChunks();
    void parserIgnoresForeignNonce();
    void parserDrainsLargeFrameBuffer();
    void pathHelpersStayInsideTheTree();
    void fileModelRefusesUnsafeRequestsLocally();
    void listingParsesFindRecords();
};

namespace {

QByteArray frameFor(const QByteArray &nonce, quint64 id, const QByteArray &payload, int exitCode)
{
    const QByteArray tag = nonce + ':' + QByteArray::number(id);
    return '\x01' + tag + ":B\x02" + payload + '\x01' + tag + ":E:"
        + QByteArray::number(exitCode) + '\x02';
}

QVector<RemoteShellFrameParser::Frame> feedBytewise(RemoteShellFrameParser &parser, const QByteArray &stream)
{
    QVector<RemoteShellFrameParser::Frame> frames;
    for (const char byte : stream) frames += parser.feed(QByteArray(1, byte));
    return frames;
}

} // namespace

void RemoteShellChannelTest::parserSkipsLoginNoiseAndSplitChunks()
{
    RemoteShellFrameParser parser("abc");
    const QByteArray stream = "Welcome to host\r\nLast login: now\n"
        + frameFor("abc", 7, QByteArray("line1\nline\x02two\0end", 18), 3);
    const QVector<RemoteShellFrameParser::Frame> frames = feedBytewise(parser, stream);
    QCOMPARE(frames.size(), 1);
    QCOMPARE(frames.at(0).id, quint64(7));
    QCOMPARE(frames.at(0).exitCode, 3);
    QCOMPARE(frames.at(0).payload, QByteArray("line1\nline\x02two\0end", 18));
    QCOMPARE(parser.bufferedBytes(), 0);
}

void RemoteShellChannelTest::parserIgnoresForeignNonce()
{
    RemoteShellFrameParser parser("abc");
    QVERIFY(parser.feed(frameFor("xyz", 1, "spoofed", 0)).isEmpty());
    const auto frames = parser.feed(frameFor("abc", 2, "real", 0));
    QCOMPARE(frames.size(), 1);
    QCOMPARE(frames.at(0).payload, QByteArray("real"));
}

void RemoteShellChannelTest::parserDrainsLargeFrameBuffer()
{
    RemoteShellFrameParser parser("abc");
    const QByteArray large(300 * 1024, 'x');
    const auto frames = parser.feed(frameFor("abc", 1, large, 0));
    QCOMPARE(frames.size(), 1);
    QCOMPARE(frames.at(0).payload, large);
    QCOMPARE(parser.bufferedBytes(), 0);
    const auto next = parser.feed(frameFor("abc", 2, "ok", 0));
    QCOMPARE(next.size(), 1);
    QCOMPARE(next.at(0).payload, QByteArray("ok"));
    QCOMPARE(parser.bufferedBytes(), 0);
}

void RemoteShellChannelTest::pathHelpersStayInsideTheTree()
{
    QCOMPARE(normalizeRemotePath(QStringLiteral("//srv/./a/../b/")), QStringLiteral("/srv/b"));
    QCOMPARE(normalizeRemotePath(QStringLiteral("/../..")), QStringLiteral("/"));
    QCOMPARE(remoteParentPath(QStringLiteral("/srv/b")), QStringLiteral("/srv"));
    QCOMPARE(remoteParentPath(QStringLiteral("/srv")), QStringLiteral("/"));
    QCOMPARE(remoteChildPath(QStringLiteral("/"), QStringLiteral("etc")), QStringLiteral("/etc"));
    QVERIFY(isValidRemoteName(QStringLiteral("a b.txt")));
    QVERIFY(!isValidRemoteName(QStringLiteral("..")));
    QVERIFY(!isValidRemoteName(QStringLiteral("a/b")));
    QVERIFY(isRemovableRemotePath(QStringLiteral("/srv/data")));
    QVERIFY(!isRemovableRemotePath(QStringLiteral("/")));
    QVERIFY(!isRemovableRemotePath(QStringLiteral("srv")));
    QVERIFY(!isRemovableRemotePath(QStringLiteral("/srv/../")));
}

void RemoteShellChannelTest::fileModelRefusesUnsafeRequestsLocally()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    RemoteFileModel model;
    QCOMPARE(model.connectionState(), QStringLiteral("idle"));
    const QList<QByteArray> roles = model.roleNames().values();
    QVERIFY(QSet<QByteArray>(roles.cbegin(), roles.cend())
                .contains(QSet<QByteArray>{"name", "path", "isDir", "isLink", "sizeText", "modifiedText", "permissions",
                                           "owner"}));

    model.createFolder(QStringLiteral("a/b"));
    QVERIFY(model.errorMessage().contains(QStringLiteral("a/b")));
    model.createFile(QStringLiteral(".."));
    QVERIFY(model.errorMessage().contains(QStringLiteral("..")));
    model.rename(QStringLiteral("/"), QStringLiteral("root"));
    QVERIFY(model.errorMessage().contains(QStringLiteral("root")));
    model.rename(QStringLiteral("/srv/../etc"), QStringLiteral("passwd"));
    QVERIFY(model.errorMessage().contains(QStringLiteral("passwd")));
    model.clearError();
    model.remove({QStringLiteral("/home/alice/ok"), QStringLiteral("/")});
    QVERIFY(model.errorMessage().contains(QStringLiteral("Refusing to delete")));
    model.clearError();
    model.download({QStringLiteral("/srv/file")},
                   QUrl::fromLocalFile(root.filePath(QStringLiteral("missing"))));
    QVERIFY(!model.errorMessage().isEmpty());
    QSignalSpy sorted(&model, &RemoteFileModel::sortChanged);
    model.sortBy(QStringLiteral("owner"));
    QCOMPARE(sorted.count(), 0);
    QCOMPARE(model.connectionState(), QStringLiteral("idle"));
    QVERIFY(!model.loading());
}

void RemoteShellChannelTest::listingParsesFindRecords()
{
    QByteArray payload("/home/me");
    payload += '\0';
    payload += QByteArray("d\td\t4096\t1700000000.5\tdrwxr-xr-x\tme\tstaff\tsrc") + '\0';
    payload += QByteArray("l\td\t7\t1700000001.0\tlrwxrwxrwx\tme\tstaff\tlink") + '\0';
    payload += QByteArray("f\tf\t12\t1700000002.0\t-rw-r--r--\troot\troot\tname\twith tab") + '\0';
    payload += QByteArray("broken record") + '\0';

    RemoteListing listing;
    QVERIFY(parseRemoteListing(payload, &listing));
    QCOMPARE(listing.directory, QStringLiteral("/home/me"));
    QCOMPARE(listing.entries.size(), 3);
    QCOMPARE(listing.entries.at(0).path, QStringLiteral("/home/me/src"));
    QVERIFY(listing.entries.at(0).isDir);
    QVERIFY(listing.entries.at(0).sizeText.isEmpty());
    QVERIFY(!listing.entries.at(0).modifiedText.isEmpty());
    QVERIFY(listing.entries.at(1).isLink);
    QVERIFY(listing.entries.at(1).isDir);
    QCOMPARE(listing.entries.at(2).name, QStringLiteral("name\twith tab"));
    QCOMPARE(listing.entries.at(2).size, qint64(12));
    QCOMPARE(listing.entries.at(2).modifiedSecs, qint64(1700000002));
    QVERIFY(!listing.entries.at(2).sizeText.isEmpty());
    QVERIFY(!listing.entries.at(2).modifiedText.isEmpty());
    QCOMPARE(listing.entries.at(2).owner, QStringLiteral("root"));
}

std::unique_ptr<QObject> createRemoteShellChannelTest()
{
    return std::make_unique<RemoteShellChannelTest>();
}

#include "remote_shell_channel_test.moc"
