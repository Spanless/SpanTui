#include "platform/script_launch.h"

#include <QFileInfo>

namespace span::platform {
namespace {

constexpr char16_t kTypographicSingleQuoteFirst = 0x2018;
constexpr char16_t kTypographicSingleQuoteLast = 0x201b;
constexpr char16_t kTypographicDoubleQuoteFirst = 0x201c;
constexpr char16_t kTypographicDoubleQuoteLast = 0x201e;

bool isPowerShellSingleQuote(QChar ch) noexcept
{
    const char16_t code = ch.unicode();
    return ch == QLatin1Char('\'') || (code >= kTypographicSingleQuoteFirst && code <= kTypographicSingleQuoteLast);
}

bool isForbiddenScriptPathChar(QChar ch) noexcept
{
    const char16_t code = ch.unicode();
    return ch == QLatin1Char('"') || ch == QLatin1Char('\r') || ch == QLatin1Char('\n') || code == 0
        || (code >= kTypographicDoubleQuoteFirst && code <= kTypographicDoubleQuoteLast);
}

} // namespace

QString scriptCommandLine(const QString &path)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix != QLatin1String("bat") && suffix != QLatin1String("cmd") && suffix != QLatin1String("ps1")) return {};
    // PowerShell treats U+2018..U+201B as single-quote string delimiters; double all five.
    QString literal;
    literal.reserve(path.size());
    for (const QChar ch : path) {
        if (isForbiddenScriptPathChar(ch)) return {};
        literal.append(ch);
        if (isPowerShellSingleQuote(ch)) literal.append(ch);
    }
    return QStringLiteral("powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass "
                          "-NoExit -Command \"& '%1'\"")
        .arg(literal);
}

} // namespace span::platform
