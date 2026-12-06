#include "terminal/render/terminal_font_set.h"

#include "graphics/font_fallback.h"

#include <QFontDatabase>
#include <QFontMetricsF>
#include <QHash>

#include <algorithm>
#include <cmath>
#include <mutex>
#include <utility>

namespace span::terminal {

namespace {

using span::graphics::FontFallback;

constexpr auto kBundledTerminalFamily = "Span Mono";
constexpr int kProbePointSize = 14;
constexpr int kDefaultPixelSize = 13;

qreal snapUp(qreal value, qreal ratio)
{
    return std::ceil(value * ratio) / ratio;
}

bool hasFamily(const QStringList &families, const QString &family)
{
    return std::any_of(families.cbegin(), families.cend(), [&family](const QString &candidate) {
        return candidate.compare(family, Qt::CaseInsensitive) == 0;
    });
}

struct NativeFontFace {
    QString style;
    QFont::Weight weight = QFont::Normal;
};

struct FamilyFaceCatalog {
    QList<NativeFontFace> uprightFaces;
    QList<NativeFontFace> italicFaces;
    bool hasBoldFace = false;
};

FamilyFaceCatalog familyFaceCatalog(const QString &family)
{
    if (family.isEmpty()) return {};
    const QString key = family.toLower();
    static std::mutex cacheMutex;
    static QHash<QString, FamilyFaceCatalog> cache;
    {
        std::lock_guard<std::mutex> lock(cacheMutex);
        const auto found = cache.constFind(key);
        if (found != cache.cend()) return *found;
    }

    FamilyFaceCatalog catalog;
    for (const QString &style : QFontDatabase::styles(family)) {
        const QFont face = QFontDatabase::font(family, style, kProbePointSize);
        const QFont::Weight weight = face.weight();
        if (weight >= QFont::Bold) catalog.hasBoldFace = true;
        QList<NativeFontFace> &bucket = face.italic() ? catalog.italicFaces : catalog.uprightFaces;
        const bool duplicate = std::any_of(bucket.cbegin(), bucket.cend(),
                                           [weight](const NativeFontFace &item) { return item.weight == weight; });
        if (!duplicate) {
            bucket.push_back({style, weight});
        }
    }

    std::lock_guard<std::mutex> lock(cacheMutex);
    return *cache.insert(key, std::move(catalog));
}

bool hasRealBoldFace(const QString &family)
{
    return familyFaceCatalog(family).hasBoldFace;
}

NativeFontFace nearestNativeFace(const QString &family, QFont::Weight requested, bool requireBold = false,
                                 bool italic = false)
{
    const FamilyFaceCatalog catalog = familyFaceCatalog(family);
    const QList<NativeFontFace> &faces = italic ? catalog.italicFaces : catalog.uprightFaces;
    bool found = false;
    NativeFontFace nearest;
    int distance = 0;
    for (const NativeFontFace &face : faces) {
        if (requireBold && face.weight < QFont::Bold) continue;
        const int candidateDistance = qAbs(int(requested) - int(face.weight));
        if (!found || candidateDistance < distance) {
            nearest = face;
            distance = candidateDistance;
            found = true;
        }
    }
    return nearest;
}

struct FixedPitchResolution {
    QFont font;
    QString effectivePrimary;
    bool primaryAvailable = false;
    bool fallbackActive = false;
    bool boldFaceAvailable = false;
};

FixedPitchResolution resolvedFixedPitchFont(const QFont &requested)
{
    const QStringList installedFamilies = FontFallback::installedFamilies();
    QStringList requestedFamilies;
    for (const QString &family : requested.families()) {
        const QString trimmed = family.trimmed();
        if (!trimmed.isEmpty() && !hasFamily(requestedFamilies, trimmed)) {
            requestedFamilies.push_back(trimmed);
        }
    }

    const QString requestedPrimary = requestedFamilies.value(0);
    const QString installedPrimary = FontFallback::matchingFamily(installedFamilies, requestedPrimary);
    const bool primaryAvailable = !installedPrimary.isEmpty();
    QStringList installedFallbacks;
    for (int index = 1; index < requestedFamilies.size(); ++index) {
        const QString installed = FontFallback::matchingFamily(installedFamilies, requestedFamilies.at(index));
        if (!installed.isEmpty() && !hasFamily(installedFallbacks, installed)) {
            installedFallbacks.push_back(installed);
        }
    }

    QString effectivePrimary = primaryAvailable ? installedPrimary : QString();
    if (effectivePrimary.isEmpty()) {
        const auto fixedFallback =
            std::find_if(installedFallbacks.cbegin(), installedFallbacks.cend(),
                         [](const QString &family) { return QFontDatabase::isFixedPitch(family); });
        if (fixedFallback != installedFallbacks.cend()) {
            effectivePrimary = *fixedFallback;
        }
    }

    const QString bundledFamily =
        FontFallback::matchingFamily(installedFamilies, QString::fromLatin1(kBundledTerminalFamily));
    if (effectivePrimary.isEmpty() && !bundledFamily.isEmpty() && QFontDatabase::isFixedPitch(bundledFamily)) {
        effectivePrimary = bundledFamily;
    }
    if (effectivePrimary.isEmpty()) {
        effectivePrimary = TerminalFontSet::safeFixedFont().family();
    }

    QStringList orderedRequest;
    if (!effectivePrimary.isEmpty()) orderedRequest.push_back(effectivePrimary);
    for (const QString &fallback : installedFallbacks) orderedRequest.push_back(fallback);
    const QStringList resolvedFamilies = FontFallback::resolveFamilies(FontFallback::Role::Terminal, orderedRequest);

    const NativeFontFace nativeFace = nearestNativeFace(effectivePrimary, requested.weight());
    QFont resolved = requested;
    if (resolvedFamilies.isEmpty()) {
        resolved = TerminalFontSet::safeFixedFont();
    } else {
        if (!nativeFace.style.isEmpty()) {
            resolved = QFontDatabase::font(effectivePrimary, nativeFace.style, 14);
            resolved.setStyleName(nativeFace.style);
            resolved.setWeight(nativeFace.weight);
        }
        resolved.setFamilies(resolvedFamilies);
    }
    if (requested.pixelSize() > 0) {
        resolved.setPixelSize(requested.pixelSize());
    } else if (requested.pointSizeF() > 0) {
        resolved.setPointSizeF(requested.pointSizeF());
    }
    resolved.setStyle(requested.style());

    FixedPitchResolution result;
    result.font = std::move(resolved);
    result.effectivePrimary = effectivePrimary;
    result.primaryAvailable = primaryAvailable;
    result.fallbackActive =
        !requestedPrimary.isEmpty() && effectivePrimary.compare(requestedPrimary, Qt::CaseInsensitive) != 0;
    result.boldFaceAvailable = hasRealBoldFace(effectivePrimary);
    return result;
}

} // namespace

TerminalFontSet::TerminalFontSet()
{
    rebuildStyleFonts();
}

QStringList TerminalFontSet::availableFamilies(bool fixedPitchOnly)
{
    return FontFallback::availableFamilies(fixedPitchOnly);
}

QFont TerminalFontSet::safeFixedFont(int pixelSize)
{
    const QStringList installedFamilies = FontFallback::installedFamilies();
    const QStringList preferredFamilies{QString::fromLatin1(kBundledTerminalFamily),
                                        QStringLiteral("Cascadia Mono"),
                                        QStringLiteral("Cascadia Code"),
                                        QStringLiteral("JetBrains Mono"),
                                        QStringLiteral("Consolas"),
                                        QStringLiteral("Courier New")};

    QString family;
    for (const QString &preferred : preferredFamilies) {
        const QString matched = FontFallback::matchingFamily(installedFamilies, preferred);
        if (!matched.isEmpty() && QFontDatabase::isFixedPitch(matched)
            && !FontFallback::isLegacyBitmapFamily(matched)) {
            family = matched;
            break;
        }
    }
    if (family.isEmpty()) {
        for (const QString &candidate : installedFamilies) {
            if (QFontDatabase::isFixedPitch(candidate) && !FontFallback::isLegacyBitmapFamily(candidate)) {
                family = candidate;
                break;
            }
        }
    }

    QFont result;
    if (!family.isEmpty()) result.setFamily(family);
    result.setStyleHint(QFont::Monospace);
    result.setFixedPitch(true);
    if (pixelSize > 0) result.setPixelSize(pixelSize);
    return result;
}

QString TerminalFontSet::drawableText(const QString &text)
{
    return FontFallback::sanitizeDrawableText(text);
}

void TerminalFontSet::setFont(const QFont &font)
{
    if (m_requestedFont == font) return;
    m_requestedFont = font;
    FixedPitchResolution resolution = resolvedFixedPitchFont(font);
    QFont resolved = std::move(resolution.font);
    resolved.setStyleHint(QFont::Monospace);
    resolved.setFixedPitch(true);
    resolved.setKerning(false);
    resolved.setHintingPreference(QFont::PreferVerticalHinting);
    resolved.setFeature(QFont::Tag("liga"), 0);
    resolved.setFeature(QFont::Tag("clig"), 0);
    if (m_font == resolved && m_effectivePrimary == resolution.effectivePrimary
        && m_primaryAvailable == resolution.primaryAvailable && m_fallbackActive == resolution.fallbackActive
        && m_boldFaceAvailable == resolution.boldFaceAvailable) {
        return;
    }
    m_font = std::move(resolved);
    m_effectivePrimary = std::move(resolution.effectivePrimary);
    m_primaryAvailable = resolution.primaryAvailable;
    m_fallbackActive = resolution.fallbackActive;
    m_boldFaceAvailable = resolution.boldFaceAvailable;
    const QFont::Weight boldTarget = static_cast<QFont::Weight>(std::max(int(m_font.weight()), int(QFont::Bold)));
    const NativeFontFace boldFace =
        m_boldFaceAvailable ? nearestNativeFace(m_effectivePrimary, boldTarget, true, false) : NativeFontFace{};
    m_boldStyleName = boldFace.style;
    m_boldWeight = boldFace.weight;
    const NativeFontFace italicFace = nearestNativeFace(m_effectivePrimary, m_font.weight(), false, true);
    m_italicStyleName = italicFace.style;
    m_italicWeight = italicFace.weight;
    const NativeFontFace boldItalicFace =
        m_boldFaceAvailable ? nearestNativeFace(m_effectivePrimary, boldTarget, true, true) : NativeFontFace{};
    m_boldItalicStyleName = boldItalicFace.style;
    m_boldItalicWeight = boldItalicFace.weight;
    updateMetrics();
}

void TerminalFontSet::setDevicePixelRatio(qreal ratio)
{
    ratio = std::max<qreal>(1.0, ratio);
    if (qFuzzyCompare(m_devicePixelRatio, ratio)) return;
    m_devicePixelRatio = ratio;
    updateMetrics();
}

QFont TerminalFontSet::baseFont() const
{
    return m_font;
}

QFont TerminalFontSet::isolatedCopy(const QFont &font)
{
    // setStyleHint() forces full QFont detach without shared engine data; restoring hint keeps font equal.
    QFont copy(font);
    const QFont::StyleHint hint = copy.styleHint();
    const QFont::StyleStrategy strategy = copy.styleStrategy();
    copy.setStyleHint(hint == QFont::AnyStyle ? QFont::TypeWriter : QFont::AnyStyle, strategy);
    copy.setStyleHint(hint, strategy);
    return copy;
}

void TerminalFontSet::isolate()
{
    m_requestedFont = isolatedCopy(m_requestedFont);
    m_font = isolatedCopy(m_font);
    for (QFont &variant : m_styleFonts) {
        variant = isolatedCopy(variant);
    }
}

void TerminalFontSet::rebuildStyleFonts()
{
    for (int variant = 0; variant < kStyleVariantCount; ++variant) {
        const bool bold = (variant & 1) != 0;
        const bool italic = (variant & 2) != 0;
        QFont styled = m_font;
        if (italic) {
            if (bold && !m_boldItalicStyleName.isEmpty()) {
                styled.setStyleName(m_boldItalicStyleName);
                styled.setWeight(m_boldItalicWeight);
            } else if (bold && !m_boldStyleName.isEmpty()) {
                // Clear upright styleName so DirectWrite/CoreText can resolve bold italic.
                styled.setStyleName(QString());
                styled.setWeight(m_boldWeight);
            } else if (!m_italicStyleName.isEmpty()) {
                styled.setStyleName(m_italicStyleName);
                styled.setWeight(m_italicWeight);
            } else {
                styled.setStyleName(QString());
            }
        } else if (bold && !m_boldStyleName.isEmpty()) {
            // Only switch to native bold face; never synthesize bold or reset light/medium weight.
            styled.setStyleName(m_boldStyleName);
            styled.setWeight(m_boldWeight);
        }
        styled.setItalic(italic);
        // TerminalView paints underlines and strikethroughs directly as quads.
        styled.setUnderline(false);
        styled.setStrikeOut(false);
        m_styleFonts[size_t(variant)] = std::move(styled);
    }
}

const QFont &TerminalFontSet::styleFont(int variantIndex) const
{
    return m_styleFonts[size_t(std::clamp(variantIndex, 0, kStyleVariantCount - 1))];
}

QFont TerminalFontSet::fontForStyle(const CellStyle &style) const
{
    QFont styled = styleFont(styleVariantIndex(style));
    styled.setStrikeOut(style.strike());
    return styled;
}

qreal TerminalFontSet::cellWidth() const
{
    return m_cellWidth;
}

qreal TerminalFontSet::cellHeight() const
{
    return m_cellHeight;
}

qreal TerminalFontSet::baseline() const
{
    return m_baseline;
}

qreal TerminalFontSet::devicePixelRatio() const
{
    return m_devicePixelRatio;
}

bool TerminalFontSet::boldFaceAvailable() const
{
    return m_boldFaceAvailable;
}

void TerminalFontSet::updateMetrics()
{
    if (m_font.pixelSize() <= 0 && m_font.pointSizeF() <= 0) {
        m_font.setPixelSize(kDefaultPixelSize);
    }
    const QFontMetricsF metrics(m_font);
    const qreal advance =
        std::max(metrics.horizontalAdvance(QStringLiteral("M")), metrics.horizontalAdvance(QStringLiteral("0")));
    m_cellWidth = std::max<qreal>(1.0, snapUp(advance, m_devicePixelRatio));
    const qreal ascentPixels = std::ceil(std::max<qreal>(0.0, metrics.ascent()) * m_devicePixelRatio);
    const qreal descentPixels = std::ceil(std::max<qreal>(0.0, metrics.descent()) * m_devicePixelRatio);
    const qreal leadingPixels = std::ceil(std::max<qreal>(0.0, metrics.leading()) * m_devicePixelRatio);
    const qreal topLeadingPixels = std::floor(leadingPixels / 2.0);
    const qreal heightPixels = std::max<qreal>(1.0, ascentPixels + descentPixels + leadingPixels);
    m_cellHeight = heightPixels / m_devicePixelRatio;
    m_baseline = (topLeadingPixels + ascentPixels) / m_devicePixelRatio;
    rebuildStyleFonts();
}

} // namespace span::terminal
