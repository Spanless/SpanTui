#include "platform/keyboard_conventions.h"

#include <QGuiApplication>
#include <QString>

namespace span::platform {

bool hasCommandKey()
{
    return true;
}

bool hasNativeMenuBar()
{
    return QGuiApplication::platformName().compare(QStringLiteral("cocoa"), Qt::CaseInsensitive) == 0;
}

} // namespace span::platform
