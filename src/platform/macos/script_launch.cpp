#include "platform/script_launch.h"

#include <QFileInfo>
#include <QHash>

namespace span::platform {
namespace {

const QString kFallbackShell = QStringLiteral("/bin/zsh");

// Reject whitespace in $SHELL since the command line is split on whitespace.
QString loginShell()
{
    const QString shell = qEnvironmentVariable("SHELL");
    const bool usable = QFileInfo(shell).isAbsolute() && QFileInfo(shell).isExecutable()
        && !shell.contains(QLatin1Char(' ')) && !shell.contains(QLatin1Char('\t'));
    return usable ? shell : kFallbackShell;
}

} // namespace

QString scriptCommandLine(const QString &path)
{
    static const QHash<QString, QString> interpreters{
        {QStringLiteral("sh"), QStringLiteral("/bin/sh")},
        {QStringLiteral("command"), QStringLiteral("/bin/sh")},
        {QStringLiteral("bash"), QStringLiteral("/bin/bash")},
        {QStringLiteral("zsh"), QStringLiteral("/bin/zsh")},
    };
    const QString interpreter = interpreters.value(QFileInfo(path).suffix().toLower());
    if (interpreter.isEmpty()) return {};
    if (path.contains(QLatin1Char('"')) || path.contains(QLatin1Char('\r')) || path.contains(QLatin1Char('\n')))
        return {};
    QString literal = path;
    literal.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
    const QString shell = loginShell();
    return QStringLiteral("%1 -l -c \"%2 '%3'; exec %1 -l\"").arg(shell, interpreter, literal);
}

} // namespace span::platform
