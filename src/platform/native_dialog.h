#pragma once

#include <QString>

namespace span::platform::dialogs {

void showError(const QString &title, const QString &text);

bool askError(const QString &title, const QString &text);

void revealFolder(const QString &directory);

} // namespace span::platform::dialogs
