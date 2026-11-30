#pragma once

#include <QString>
#include <QStringList>

namespace span::platform::diagnostics {

enum class LaunchFailure {
    Start,
    Fatal,
};

// Call on the GUI thread after QCoreApplication exists so failure wording resolves.
void installLaunchLogging();

QStringList recentLaunchProblems();

void setLaunchFailureDialogsEnabled(bool enabled);

void reportLaunchFailure(LaunchFailure kind);

} // namespace span::platform::diagnostics
