#include "remote/remote_file_listing.h"

#include "remote/ssh_command.h"

#include <QByteArrayView>
#include <QDateTime>
#include <QLocale>

#include <array>

namespace span::remote {
namespace {
constexpr int kListingFieldCount = 7;
} // namespace

QString remoteHomeScript()
{
    return QStringLiteral("printf '%s' \"${HOME:-/}\"");
}

QString remoteListScript(const QString &directory)
{
    // Probe "." first so non-GNU find fails cleanly without needing dir read permission.
    return QStringLiteral(
               "cd %1 2>&1 || exit %2\n"
               "printf '%s\\0' \"$PWD\"\n"
               "LC_ALL=C find . -maxdepth 0 -printf '' 2>/dev/null || exit %3\n"
               "LC_ALL=C find . -mindepth 1 -maxdepth 1 "
               "-printf '%y\\t%Y\\t%s\\t%T@\\t%M\\t%u\\t%g\\t%P\\0' 2>&1 || exit %4")
        .arg(shellQuote(directory), QString::number(kListEnterFailedExitCode),
             QString::number(kListMissingFindExitCode), QString::number(kListReadFailedExitCode));
}

QString remoteMakeDirectoryScript(const QString &path)
{
    return QStringLiteral("mkdir %1 2>&1").arg(shellQuote(path));
}

QString remoteCreateFileScript(const QString &path)
{
    // Multi-arg arg() avoids re-substituting "%2" if path contains it.
    return QStringLiteral("if [ -e %1 ] || [ -L %1 ]; then exit %2; fi\n: > %1 2>&1")
        .arg(shellQuote(path), QString::number(kRemoteExistsExitCode));
}

QString remoteRenameScript(const QString &from, const QString &to)
{
    return QStringLiteral("if [ -e %1 ] || [ -L %1 ]; then exit %2; fi\nmv -- %3 %1 2>&1")
        .arg(shellQuote(to), QString::number(kRemoteExistsExitCode), shellQuote(from));
}

QString remoteRemoveScript(const QStringList &paths)
{
    QStringList quoted;
    for (const QString &path : paths) {
        quoted << shellQuote(path);
    }
    return QStringLiteral("rm -rf -- %1 2>&1").arg(quoted.join(QLatin1Char(' ')));
}

bool parseRemoteListing(const QByteArray &payload, RemoteListing *listing)
{
    // Directory record is NUL-terminated so shell errors starting with '/' won't parse as listings.
    const QByteArrayView all(payload);
    const qsizetype firstNul = all.indexOf('\0');
    if (firstNul <= 0 || all.front() != '/') {
        return false;
    }
    RemoteListing result;
    result.directory = QString::fromUtf8(all.first(firstNul));
    const QLocale locale;
    const QString dateFormat = QStringLiteral("yyyy-MM-dd HH:mm");
    for (qsizetype pos = firstNul + 1; pos < all.size();) {
        const qsizetype nul = all.indexOf('\0', pos);
        const qsizetype end = nul < 0 ? all.size() : nul;
        const QByteArrayView record = all.sliced(pos, end - pos);
        pos = nul < 0 ? all.size() : nul + 1;
        if (record.isEmpty()) {
            continue;
        }
        std::array<QByteArrayView, kListingFieldCount> fields;
        qsizetype from = 0;
        int fieldCount = 0;
        for (; fieldCount < kListingFieldCount; ++fieldCount) {
            const qsizetype tab = record.indexOf('\t', from);
            if (tab < 0) {
                break;
            }
            fields[fieldCount] = record.sliced(from, tab - from);
            from = tab + 1;
        }
        if (fieldCount != kListingFieldCount || from >= record.size()) {
            continue;
        }
        RemoteFileEntry entry;
        entry.name = QString::fromUtf8(record.sliced(from));
        entry.path = remoteChildPath(result.directory, entry.name);
        entry.isLink = fields[0] == QByteArrayView("l");
        entry.isDir = fields[0] == QByteArrayView("d") || (entry.isLink && fields[1] == QByteArrayView("d"));
        entry.size = fields[2].toLongLong();
        entry.modifiedSecs = qint64(fields[3].toDouble());
        entry.sizeText = entry.isDir ? QString() : locale.formattedDataSize(entry.size);
        entry.modifiedText = QDateTime::fromSecsSinceEpoch(entry.modifiedSecs).toString(dateFormat);
        entry.permissions = QString::fromLatin1(fields[4]);
        entry.owner = QString::fromUtf8(fields[5]);
        entry.group = QString::fromUtf8(fields[6]);
        result.entries.push_back(std::move(entry));
    }
    if (listing) {
        *listing = std::move(result);
    }
    return true;
}

QString remoteParentPath(const QString &path)
{
    const QString normalized = normalizeRemotePath(path);
    const qsizetype slash = normalized.lastIndexOf(QLatin1Char('/'));
    return slash <= 0 ? QStringLiteral("/") : normalized.left(slash);
}

QString remoteChildPath(const QString &directory, const QString &name)
{
    return directory.endsWith(QLatin1Char('/')) ? directory + name
                                                : directory + QLatin1Char('/') + name;
}

bool isValidRemoteName(const QString &name)
{
    return !name.isEmpty() && name != QLatin1String(".") && name != QLatin1String("..")
        && !name.contains(QLatin1Char('/')) && !name.contains(QChar(0));
}

bool isRemovableRemotePath(const QString &path)
{
    return path.startsWith(QLatin1Char('/')) && !path.contains(QChar(0))
        && normalizeRemotePath(path) == path && path != QLatin1String("/");
}

QString normalizeRemotePath(const QString &path)
{
    QStringList parts;
    const QStringList segments = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const QString &segment : segments) {
        if (segment == QLatin1String(".")) {
            continue;
        }
        if (segment == QLatin1String("..")) {
            if (!parts.isEmpty()) {
                parts.removeLast();
            }
            continue;
        }
        parts << segment;
    }
    return QLatin1Char('/') + parts.join(QLatin1Char('/'));
}

} // namespace span::remote
