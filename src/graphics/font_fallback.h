#pragma once

#include <QString>
#include <QStringList>

namespace span::graphics {

class FontFallback final {
public:
    enum class Role { Ui, Monospace, Terminal };

    static QStringList installedFamilies();
    static bool isLegacyBitmapFamily(const QString &family);
    static QStringList availableFamilies(bool fixedPitchOnly);
    static QString matchingFamily(const QStringList &families, const QString &requested);
    static QStringList resolveFamilies(Role role, const QStringList &requested, const QString &localeTag = {});
    static QString sanitizeDrawableText(const QString &text);
    static void releaseThreadResources();
};

} // namespace span::graphics
