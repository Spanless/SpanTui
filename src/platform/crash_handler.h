#pragma once

#include <QtGlobal>

class QString;

namespace crash_handler {

void install(const QString &logDirectory);

void noteMessage(QtMsgType type, const QString &line);

void reportFatal(const char *reason);

QString latestCrashLogPath();

} // namespace crash_handler
