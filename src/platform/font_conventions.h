#pragma once

#include <QString>

namespace span::platform {

struct SystemFontFamilies {
    QString ui;
    QString mono;
    QString cjk;
};
SystemFontFamilies systemFontFamilies();

bool prefersSystemFonts();

} // namespace span::platform
