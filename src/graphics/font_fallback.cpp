#include "graphics/font_fallback.h"

#include <QCoreApplication>
#include <QFont>
#include <QFontDatabase>
#include <QHash>
#include <QList>
#include <QLocale>
#include <QMetaObject>
#include <QMutex>
#include <QMutexLocker>
#include <QObject>
#include <QRawFont>
#include <QReadLocker>
#include <QReadWriteLock>
#include <QSet>
#include <QThread>
#include <QWriteLocker>

#include <algorithm>
#include <array>
#include <memory>
#include <mutex>
#include <utility>

namespace span::graphics {

namespace {

constexpr auto kBundledMonoFamily = "Span Mono";
constexpr auto kBundledSymbolsFamily = "Span Symbols";
constexpr int kProbePixelSize = 16;
constexpr qsizetype kMaxScopedProbeFamilies = 36;
constexpr qsizetype kMaxPuaProbeFamilies = 36;
constexpr qsizetype kMaxLocalGlyphCache = 8192;

enum class CjkPriority { SimplifiedChinese, TraditionalChinese, Japanese, Korean };

bool containsInsensitive(const QStringList &list, const QString &value)
{
    return std::any_of(list.cbegin(), list.cend(), [&value](const QString &candidate) {
        return candidate.compare(value, Qt::CaseInsensitive) == 0;
    });
}

void appendUniqueInsensitive(QStringList &out, const QString &family)
{
    if (!family.isEmpty() && !containsInsensitive(out, family)) {
        out.push_back(family);
    }
}

QString matchInstalledFamily(const QStringList &installed, const QString &requested)
{
    const QString trimmed = requested.trimmed();
    if (trimmed.isEmpty()) return {};
    if (const QString exact = FontFallback::matchingFamily(installed, trimmed); !exact.isEmpty()) return exact;
    const auto prefix = std::find_if(installed.cbegin(), installed.cend(), [&trimmed](const QString &family) {
        return family.startsWith(trimmed, Qt::CaseInsensitive);
    });
    return prefix == installed.cend() ? QString() : *prefix;
}

CjkPriority cjkPriorityForLocale(const QString &localeTag)
{
    const QString tag = localeTag.trimmed().toLower();
    if (tag.startsWith(QLatin1String("ja"))) return CjkPriority::Japanese;
    if (tag.startsWith(QLatin1String("ko"))) return CjkPriority::Korean;
    if (tag.contains(QLatin1String("hant")) || tag.contains(QLatin1String("tw")) || tag.contains(QLatin1String("hk"))
        || tag.contains(QLatin1String("mo"))) {
        return CjkPriority::TraditionalChinese;
    }
    if (tag.startsWith(QLatin1String("zh"))) return CjkPriority::SimplifiedChinese;

    const QLocale system = QLocale::system();
    if (system.language() == QLocale::Japanese) return CjkPriority::Japanese;
    if (system.language() == QLocale::Korean) return CjkPriority::Korean;
    if (system.script() == QLocale::TraditionalHanScript || system.territory() == QLocale::Taiwan
        || system.territory() == QLocale::HongKong || system.territory() == QLocale::Macau) {
        return CjkPriority::TraditionalChinese;
    }
    return CjkPriority::SimplifiedChinese;
}

void appendCjkChain(QStringList &out, CjkPriority priority, bool preferMono)
{
    static const QStringList kScMono{QStringLiteral("Microsoft YaHei Mono"), QStringLiteral("Microsoft YaHei UI"),
                                     QStringLiteral("Microsoft YaHei"),      QStringLiteral("PingFang SC"),
                                     QStringLiteral("Noto Sans CJK SC"),     QStringLiteral("Noto Sans SC")};
    static const QStringList kScUi{QStringLiteral("Microsoft YaHei UI"), QStringLiteral("Microsoft YaHei"),
                                   QStringLiteral("PingFang SC"), QStringLiteral("Noto Sans CJK SC"),
                                   QStringLiteral("Noto Sans SC")};
    static const QStringList kTc{QStringLiteral("Microsoft JhengHei UI"), QStringLiteral("Microsoft JhengHei"),
                                 QStringLiteral("PingFang TC"), QStringLiteral("Noto Sans CJK TC"),
                                 QStringLiteral("Noto Sans TC")};
    static const QStringList kJa{QStringLiteral("Yu Gothic UI"), QStringLiteral("Meiryo UI"),
                                 QStringLiteral("Hiragino Sans"), QStringLiteral("Noto Sans CJK JP"),
                                 QStringLiteral("Noto Sans JP")};
    static const QStringList kKo{QStringLiteral("Malgun Gothic"), QStringLiteral("Apple SD Gothic Neo"),
                                 QStringLiteral("Noto Sans CJK KR"), QStringLiteral("Noto Sans KR")};

    const QStringList &sc = preferMono ? kScMono : kScUi;
    switch (priority) {
    case CjkPriority::TraditionalChinese: out << kTc << sc << kJa << kKo; break;
    case CjkPriority::Japanese: out << kJa << sc << kTc << kKo; break;
    case CjkPriority::Korean: out << kKo << sc << kJa << kTc; break;
    case CjkPriority::SimplifiedChinese: out << sc << kJa << kKo << kTc; break;
    }
}

bool isColorEmojiFamily(const QString &family)
{
    return family.compare(QLatin1String("Segoe UI Emoji"), Qt::CaseInsensitive) == 0
        || family.compare(QLatin1String("Apple Color Emoji"), Qt::CaseInsensitive) == 0
        || family.compare(QLatin1String("Noto Color Emoji"), Qt::CaseInsensitive) == 0;
}

bool hasNfToken(const QString &family)
{
    qsizetype pos = 0;
    while ((pos = family.indexOf(QLatin1String("NF"), pos, Qt::CaseInsensitive)) >= 0) {
        const qsizetype after = pos + 2;
        const bool startBoundary = (pos == 0 || !family.at(pos - 1).isLetterOrNumber());
        const bool endSuffix = (after == family.size())
            || (after + 1 == family.size()
                && (family.at(after) == QLatin1Char('M') || family.at(after) == QLatin1Char('m')
                    || family.at(after) == QLatin1Char('P') || family.at(after) == QLatin1Char('p')));
        const bool endBoundary = (after >= family.size() || !family.at(after).isLetterOrNumber()
                                  || ((family.at(after) == QLatin1Char('M') || family.at(after) == QLatin1Char('m')
                                       || family.at(after) == QLatin1Char('P') || family.at(after) == QLatin1Char('p'))
                                      && (after + 1 >= family.size() || !family.at(after + 1).isLetterOrNumber())));
        if (endSuffix || (startBoundary && endBoundary)) return true;
        pos = after;
    }
    return false;
}

bool isNerdOrIconFamily(const QString &family)
{
    return family.contains(QLatin1String("Nerd"), Qt::CaseInsensitive) || hasNfToken(family)
        || family.contains(QLatin1String("Symbol"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("Icon"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("Fluent"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("MDL2"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("Powerline"), Qt::CaseInsensitive);
}

bool isMonoLikeFamily(const QString &family)
{
    return family.contains(QLatin1String("Mono"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("Code"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("Console"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("Terminal"), Qt::CaseInsensitive);
}

bool isCjkExtFamily(const QString &family)
{
    return family.contains(QLatin1String("ExtB"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("ExtG"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("ExtC"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("ExtD"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("ExtE"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("ExtF"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("HanaMin"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("BabelStone"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("Plangothic"), Qt::CaseInsensitive);
}

bool isCjkBroadFamily(const QString &family)
{
    return family.contains(QLatin1String("CJK"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("SimSun"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("MingLiU"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("PingFang"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("Yu Gothic"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("Malgun"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("YaHei"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("JhengHei"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("Hiragino"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("Meiryo"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("Source Han"), Qt::CaseInsensitive);
}

bool isSymbolBroadFamily(const QString &family)
{
    return isNerdOrIconFamily(family) || family.contains(QLatin1String("Math"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("Emoji"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("Noto"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("DejaVu"), Qt::CaseInsensitive)
        || family.contains(QLatin1String("STIX"), Qt::CaseInsensitive);
}

struct FontInventory {
    QStringList installed;
    QStringList scalable;
    QSet<QString> scalableLower;
    QSet<QString> fixedPitchLower;
    std::array<QStringList, QFontDatabase::WritingSystemsCount> scalableByWritingSystem;
    QStringList puaFamilies;
    QStringList cjkPriorityFamilies;
    QStringList symbolPriorityFamilies;
};

FontInventory buildFontInventory(const QStringList &families)
{
    FontInventory inv;
    inv.installed = families;
    inv.scalable.reserve(families.size());
    for (const QString &family : families) {
        const QString lower = family.toLower();
        if (QFontDatabase::isFixedPitch(family)) {
            inv.fixedPitchLower.insert(lower);
        }
        if (FontFallback::isLegacyBitmapFamily(family)) continue;
        if (QFontDatabase::isSmoothlyScalable(family) || isColorEmojiFamily(family)) {
            inv.scalable.push_back(family);
            inv.scalableLower.insert(lower);
        }
    }

    for (int ws = 0; ws < int(QFontDatabase::WritingSystemsCount); ++ws) {
        const QStringList wsFamilies = QFontDatabase::families(static_cast<QFontDatabase::WritingSystem>(ws));
        QStringList filtered;
        filtered.reserve(wsFamilies.size());
        for (const QString &family : wsFamilies) {
            if (inv.scalableLower.contains(family.toLower())) {
                filtered.push_back(family);
            }
        }
        inv.scalableByWritingSystem[size_t(ws)] = std::move(filtered);
    }

    appendUniqueInsensitive(inv.puaFamilies,
                            FontFallback::matchingFamily(inv.scalable, QString::fromLatin1(kBundledSymbolsFamily)));
    static const QStringList kIconSeeds{
        QStringLiteral("Segoe Fluent Icons"),
        QStringLiteral("Segoe MDL2 Assets"),
        QStringLiteral("Segoe UI Symbol"),
        QStringLiteral("Apple Symbols"),
    };
    for (const QString &seed : kIconSeeds) {
        appendUniqueInsensitive(inv.puaFamilies, FontFallback::matchingFamily(inv.scalable, seed));
    }
    for (const QString &family : std::as_const(inv.scalable)) {
        if (isNerdOrIconFamily(family)) appendUniqueInsensitive(inv.puaFamilies, family);
    }
    for (const QString &family : std::as_const(inv.scalable)) {
        if (isMonoLikeFamily(family) || family.contains(QLatin1String("Noto"), Qt::CaseInsensitive)) {
            appendUniqueInsensitive(inv.puaFamilies, family);
        }
    }

    static const QStringList kCjkExtSeeds{
        QStringLiteral("SimSun-ExtB"),        QStringLiteral("SimSun-ExtG"),    QStringLiteral("MingLiU-ExtB"),
        QStringLiteral("MingLiU_HKSCS-ExtB"), QStringLiteral("PMingLiU-ExtB"),  QStringLiteral("HanaMinB"),
        QStringLiteral("HanaMinA"),           QStringLiteral("BabelStone Han"), QStringLiteral("Plangothic P1"),
        QStringLiteral("Plangothic P2"),
    };
    for (const QString &seed : kCjkExtSeeds) {
        appendUniqueInsensitive(inv.cjkPriorityFamilies, FontFallback::matchingFamily(inv.scalable, seed));
    }
    for (const QString &family : std::as_const(inv.scalable)) {
        if (isCjkExtFamily(family)) appendUniqueInsensitive(inv.cjkPriorityFamilies, family);
    }
    for (const QString &family : std::as_const(inv.scalable)) {
        if (isCjkBroadFamily(family) || family.contains(QLatin1String("Noto"), Qt::CaseInsensitive)) {
            appendUniqueInsensitive(inv.cjkPriorityFamilies, family);
        }
    }

    static const QStringList kSymbolSeeds{
        QStringLiteral("Span Symbols"),      QStringLiteral("Segoe UI Symbol"),   QStringLiteral("Segoe Fluent Icons"),
        QStringLiteral("Segoe MDL2 Assets"), QStringLiteral("Cambria Math"),      QStringLiteral("Segoe UI Historic"),
        QStringLiteral("Apple Symbols"),     QStringLiteral("STIX Two Math"),     QStringLiteral("STIXGeneral"),
        QStringLiteral("DejaVu Sans"),       QStringLiteral("Noto Sans Symbols"), QStringLiteral("Noto Sans Symbols 2"),
        QStringLiteral("Noto Sans Math"),    QStringLiteral("Symbola"),           QStringLiteral("Lucida Sans Unicode"),
    };
    for (const QString &seed : kSymbolSeeds) {
        appendUniqueInsensitive(inv.symbolPriorityFamilies, FontFallback::matchingFamily(inv.scalable, seed));
    }
    for (const QString &family : std::as_const(inv.scalable)) {
        if (isSymbolBroadFamily(family)) appendUniqueInsensitive(inv.symbolPriorityFamilies, family);
    }
    return inv;
}

// Snapshot QFontDatabase once under a mutex so worker threads never call QFontDatabase unsynchronized.
std::shared_ptr<const FontInventory> fontInventory()
{
    static QMutex mutex;
    static std::shared_ptr<const FontInventory> cached = std::make_shared<const FontInventory>();
    static bool ready = false;
    QMutexLocker lock(&mutex);
    if (!ready) {
        const QStringList families = QFontDatabase::families();
        if (!families.isEmpty()) {
            cached = std::make_shared<const FontInventory>(buildFontInventory(families));
            ready = true;
        }
    }
    return cached;
}

bool isPuaCodePoint(uint codePoint) noexcept
{
    return (codePoint >= 0xE000u && codePoint <= 0xF8FFu) || (codePoint >= 0xF0000u && codePoint <= 0xFFFFDu)
        || (codePoint >= 0x100000u && codePoint <= 0x10FFFDu);
}

bool isIgnorableCodePoint(uint codePoint) noexcept
{
    return QChar::category(codePoint) == QChar::Other_Format || (codePoint >= 0xFE00u && codePoint <= 0xFE0Fu)
        || (codePoint >= 0xE0100u && codePoint <= 0xE01EFu);
}

bool isMarkCodePoint(uint codePoint) noexcept
{
    const QChar::Category category = QChar::category(codePoint);
    return category == QChar::Mark_NonSpacing || category == QChar::Mark_SpacingCombining
        || category == QChar::Mark_Enclosing;
}

bool isUnicodeNoncharacter(uint codePoint) noexcept
{
    return codePoint > 0x10FFFFu || (codePoint & 0xFFFEu) == 0xFFFEu || (codePoint >= 0xFDD0u && codePoint <= 0xFDEFu);
}

QFontDatabase::WritingSystem writingSystemForCodePoint(uint codePoint) noexcept
{
    switch (QChar::script(codePoint)) {
    case QChar::Script_Latin: return QFontDatabase::Latin;
    case QChar::Script_Greek: return QFontDatabase::Greek;
    case QChar::Script_Cyrillic: return QFontDatabase::Cyrillic;
    case QChar::Script_Armenian: return QFontDatabase::Armenian;
    case QChar::Script_Hebrew: return QFontDatabase::Hebrew;
    case QChar::Script_Arabic: return QFontDatabase::Arabic;
    case QChar::Script_Syriac: return QFontDatabase::Syriac;
    case QChar::Script_Thaana: return QFontDatabase::Thaana;
    case QChar::Script_Devanagari: return QFontDatabase::Devanagari;
    case QChar::Script_Bengali: return QFontDatabase::Bengali;
    case QChar::Script_Gurmukhi: return QFontDatabase::Gurmukhi;
    case QChar::Script_Gujarati: return QFontDatabase::Gujarati;
    case QChar::Script_Oriya: return QFontDatabase::Oriya;
    case QChar::Script_Tamil: return QFontDatabase::Tamil;
    case QChar::Script_Telugu: return QFontDatabase::Telugu;
    case QChar::Script_Kannada: return QFontDatabase::Kannada;
    case QChar::Script_Malayalam: return QFontDatabase::Malayalam;
    case QChar::Script_Sinhala: return QFontDatabase::Sinhala;
    case QChar::Script_Thai: return QFontDatabase::Thai;
    case QChar::Script_Lao: return QFontDatabase::Lao;
    case QChar::Script_Tibetan: return QFontDatabase::Tibetan;
    case QChar::Script_Myanmar: return QFontDatabase::Myanmar;
    case QChar::Script_Georgian: return QFontDatabase::Georgian;
    case QChar::Script_Khmer: return QFontDatabase::Khmer;
    case QChar::Script_Han:
    case QChar::Script_Bopomofo: return QFontDatabase::SimplifiedChinese;
    case QChar::Script_Hiragana:
    case QChar::Script_Katakana: return QFontDatabase::Japanese;
    case QChar::Script_Hangul: return QFontDatabase::Korean;
    case QChar::Script_Ogham: return QFontDatabase::Ogham;
    case QChar::Script_Runic: return QFontDatabase::Runic;
    case QChar::Script_Nko: return QFontDatabase::Nko;
    case QChar::Script_Common:
    case QChar::Script_Inherited:
    case QChar::Script_Braille: return QFontDatabase::Symbol;
    default: return QFontDatabase::Any;
    }
}

QStringList scopedFamiliesForWritingSystem(QFontDatabase::WritingSystem writingSystem,
                                           const QStringList &priorityFamilies)
{
    const int index = int(writingSystem);
    if (index < 0 || index >= int(QFontDatabase::WritingSystemsCount)) return {};
    static QMutex mutex;
    static std::array<bool, QFontDatabase::WritingSystemsCount> cachedFlags{};
    static std::array<QStringList, QFontDatabase::WritingSystemsCount> cachedLists;
    {
        QMutexLocker lock(&mutex);
        if (cachedFlags[size_t(index)]) return cachedLists[size_t(index)];
    }

    const std::shared_ptr<const FontInventory> inventory = fontInventory();
    QStringList result;
    const auto tryAppend = [&](const QString &family) {
        if (result.size() >= kMaxScopedProbeFamilies || family.isEmpty()) return;
        if (containsInsensitive(priorityFamilies, family) || containsInsensitive(result, family)) return;
        result.push_back(family);
    };

    if (writingSystem == QFontDatabase::Symbol || writingSystem == QFontDatabase::Any) {
        for (const QString &family : inventory->symbolPriorityFamilies) {
            tryAppend(family);
        }
    }
    if (writingSystem == QFontDatabase::SimplifiedChinese || writingSystem == QFontDatabase::TraditionalChinese
        || writingSystem == QFontDatabase::Japanese || writingSystem == QFontDatabase::Korean) {
        for (const QString &family : inventory->cjkPriorityFamilies) {
            tryAppend(family);
        }
    }

    const auto appendSystem = [&](QFontDatabase::WritingSystem ws) {
        if (result.size() >= kMaxScopedProbeFamilies) return;
        const int wsIdx = int(ws);
        if (wsIdx < 0 || wsIdx >= int(QFontDatabase::WritingSystemsCount)) return;
        for (const QString &family : inventory->scalableByWritingSystem[size_t(wsIdx)]) {
            if (result.size() >= kMaxScopedProbeFamilies) break;
            tryAppend(family);
        }
    };

    appendSystem(writingSystem);
    if (writingSystem == QFontDatabase::SimplifiedChinese) {
        appendSystem(QFontDatabase::TraditionalChinese);
        appendSystem(QFontDatabase::Japanese);
        appendSystem(QFontDatabase::Korean);
    }

    QMutexLocker lock(&mutex);
    if (!cachedFlags[size_t(index)]) {
        cachedLists[size_t(index)] = result;
        cachedFlags[size_t(index)] = true;
    }
    return cachedLists[size_t(index)];
}

struct SharedGlyphCache {
    QReadWriteLock lock;
    QHash<uint, bool> known;
};

SharedGlyphCache &sharedGlyphCache()
{
    static SharedGlyphCache shared;
    return shared;
}

struct ThreadGlyphProbe;

struct ProbeRegistry {
    std::mutex mutex;
    QList<ThreadGlyphProbe *> probes;
    bool postRoutineRegistered = false;
};

std::shared_ptr<ProbeRegistry> probeRegistry()
{
    static auto registry = std::make_shared<ProbeRegistry>();
    return registry;
}

thread_local ThreadGlyphProbe *t_activeProbe = nullptr;

void cleanupGlyphProbes();

// Thread-local QRawFont slots preserve QRawFont thread affinity on every worker thread.
struct ThreadGlyphProbe {
    std::shared_ptr<ProbeRegistry> registry;
    QThread *ownerThread = nullptr;
    QMetaObject::Connection threadFinishedConn;
    QHash<uint, bool> localKnown;
    QStringList priorityFamilies;
    QStringList puaProbeFamilies;
    std::array<QStringList, QFontDatabase::WritingSystemsCount> scopedFamilies;
    std::array<bool, QFontDatabase::WritingSystemsCount> scopedReady{};
    QHash<QString, QRawFont> rawFonts;
    bool priorityReady = false;

    ThreadGlyphProbe() : registry(probeRegistry()), ownerThread(QThread::currentThread())
    {
        t_activeProbe = this;
        {
            std::lock_guard<std::mutex> lock(registry->mutex);
            registry->probes.push_back(this);
            if (!registry->postRoutineRegistered && QCoreApplication::instance() && !QCoreApplication::closingDown()) {
                qAddPostRoutine(cleanupGlyphProbes);
                registry->postRoutineRegistered = true;
            }
        }
        // Clear QRawFonts on QThread::finished before QThreadStorage tears down QFontCache.
        if (ownerThread) {
            threadFinishedConn = QObject::connect(
                ownerThread, &QThread::finished, ownerThread,
                [this]() {
                    clearRawFonts();
                    threadFinishedConn = {};
                },
                static_cast<Qt::ConnectionType>(Qt::DirectConnection | Qt::SingleShotConnection));
        }
    }

    ~ThreadGlyphProbe()
    {
        if (t_activeProbe == this) t_activeProbe = nullptr;
        if (threadFinishedConn) {
            QObject::disconnect(threadFinishedConn);
            threadFinishedConn = {};
        }
        if (registry) {
            std::lock_guard<std::mutex> lock(registry->mutex);
            registry->probes.removeOne(this);
        }
    }

    void clearRawFonts() { rawFonts.clear(); }

    bool fontSupports(const QString &family, uint codePoint)
    {
        if (QCoreApplication::closingDown()) return false;
        auto it = rawFonts.find(family);
        if (it == rawFonts.end()) {
            if (rawFonts.isEmpty() && registry && QCoreApplication::instance()) {
                std::lock_guard<std::mutex> lock(registry->mutex);
                if (!registry->postRoutineRegistered && !QCoreApplication::closingDown()) {
                    qAddPostRoutine(cleanupGlyphProbes);
                    registry->postRoutineRegistered = true;
                }
            }
            QFont request(family);
            request.setStyleStrategy(QFont::NoFontMerging);
            request.setPixelSize(kProbePixelSize);
            it = rawFonts.insert(family, QRawFont::fromFont(request));
        }
        return it->isValid() && it->supportsCharacter(codePoint);
    }

    void rememberLocal(uint codePoint, bool supported)
    {
        if (localKnown.size() >= kMaxLocalGlyphCache) localKnown.clear();
        localKnown.insert(codePoint, supported);
    }

    void ensurePriorityFamilies()
    {
        if (priorityReady) return;
        const std::shared_ptr<const FontInventory> inventory = fontInventory();
        const auto appendScalable = [&](const QStringList &candidates) {
            for (const QString &family : candidates) {
                if (inventory->scalableLower.contains(family.toLower())) {
                    appendUniqueInsensitive(priorityFamilies, family);
                }
            }
        };
        appendScalable(FontFallback::resolveFamilies(FontFallback::Role::Ui, {}));
        appendScalable(FontFallback::resolveFamilies(FontFallback::Role::Monospace, {}));
        const qsizetype puaCount = std::min(kMaxPuaProbeFamilies, inventory->puaFamilies.size());
        puaProbeFamilies.reserve(puaCount);
        for (qsizetype i = 0; i < puaCount; ++i) {
            puaProbeFamilies.push_back(inventory->puaFamilies.at(i));
        }
        priorityReady = true;
    }

    bool hasGlyph(uint codePoint)
    {
        if (const auto local = localKnown.constFind(codePoint); local != localKnown.cend()) return *local;
        if (isUnicodeNoncharacter(codePoint)) {
            rememberLocal(codePoint, false);
            return false;
        }
        if (QCoreApplication::closingDown()) return false;

        SharedGlyphCache &cache = sharedGlyphCache();
        {
            QReadLocker read(&cache.lock);
            if (const auto found = cache.known.constFind(codePoint); found != cache.known.cend()) {
                rememberLocal(codePoint, *found);
                return *found;
            }
        }

        ensurePriorityFamilies();

        bool found = false;
        const bool pua = isPuaCodePoint(codePoint);
        if (pua) {
            for (const QString &family : std::as_const(puaProbeFamilies)) {
                if (fontSupports(family, codePoint)) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                for (const QString &family : std::as_const(priorityFamilies)) {
                    if (fontSupports(family, codePoint)) {
                        found = true;
                        break;
                    }
                }
            }
        } else {
            for (const QString &family : std::as_const(priorityFamilies)) {
                if (fontSupports(family, codePoint)) {
                    found = true;
                    break;
                }
            }
        }

        if (!found) {
            const QFontDatabase::WritingSystem ws = pua ? QFontDatabase::Symbol : writingSystemForCodePoint(codePoint);
            const size_t wsIndex = size_t(ws);
            if (!scopedReady[wsIndex]) {
                scopedFamilies[wsIndex] = scopedFamiliesForWritingSystem(ws, priorityFamilies);
                scopedReady[wsIndex] = true;
            }
            for (const QString &family : std::as_const(scopedFamilies[wsIndex])) {
                if (fontSupports(family, codePoint)) {
                    found = true;
                    break;
                }
            }
        }

        if (!QCoreApplication::closingDown()) {
            {
                QWriteLocker write(&cache.lock);
                cache.known.insert(codePoint, found);
            }
            rememberLocal(codePoint, found);
        }
        return found;
    }
};

void cleanupGlyphProbes()
{
    const std::shared_ptr<ProbeRegistry> registry = probeRegistry();
    QThread *const current = QThread::currentThread();
    QList<ThreadGlyphProbe *> toClear;
    {
        std::lock_guard<std::mutex> lock(registry->mutex);
        registry->postRoutineRegistered = false;
        for (ThreadGlyphProbe *probe : std::as_const(registry->probes)) {
            if (probe->ownerThread == current) {
                toClear.push_back(probe);
            }
        }
    }
    for (ThreadGlyphProbe *probe : std::as_const(toClear)) {
        probe->clearRawFonts();
        if (probe->threadFinishedConn) {
            QObject::disconnect(probe->threadFinishedConn);
            probe->threadFinishedConn = {};
        }
    }
}

ThreadGlyphProbe &glyphProbe()
{
    thread_local ThreadGlyphProbe local;
    return local;
}

struct FallbackCacheKey {
    int role = 0;
    QStringList requested;
    int priority = 0;

    bool operator==(const FallbackCacheKey &other) const
    {
        return role == other.role && requested == other.requested && priority == other.priority;
    }

    friend size_t qHash(const FallbackCacheKey &key, size_t seed = 0)
    {
        return qHashMulti(seed, key.role, key.requested, key.priority);
    }
};

} // namespace

QStringList FontFallback::installedFamilies()
{
    return fontInventory()->installed;
}

bool FontFallback::isLegacyBitmapFamily(const QString &family)
{
    static const QStringList kLegacyFamilies{
        QStringLiteral("MS Sans Serif"), QStringLiteral("MS Serif"), QStringLiteral("Fixedsys"),
        QStringLiteral("Small Fonts"), QStringLiteral("System"),
        // DirectWrite cannot instantiate Windows LOGFONT bitmap aliases; probing warns per raster size.
        QStringLiteral("Roman"), QStringLiteral("Swiss"), QStringLiteral("Modern"), QStringLiteral("Script"),
        QStringLiteral("Decorative"), QStringLiteral("Terminal"),
        // macOS GB18030 Bitmap lacks outlines/'hhea' table, causing Qt layout warnings.
        QStringLiteral("GB18030 Bitmap")};
    return containsInsensitive(kLegacyFamilies, family);
}

QString FontFallback::matchingFamily(const QStringList &families, const QString &requested)
{
    const auto match = std::find_if(families.cbegin(), families.cend(), [&requested](const QString &candidate) {
        return candidate.compare(requested, Qt::CaseInsensitive) == 0;
    });
    return match == families.cend() ? QString() : *match;
}

QStringList FontFallback::availableFamilies(bool fixedPitchOnly)
{
    const std::shared_ptr<const FontInventory> inventory = fontInventory();
    QStringList families = inventory->installed;
    families.erase(std::remove_if(families.begin(), families.end(),
                                  [](const QString &family) {
                                      return isLegacyBitmapFamily(family)
                                          || family.compare(QLatin1String(kBundledSymbolsFamily), Qt::CaseInsensitive)
                                          == 0;
                                  }),
                   families.end());
    if (fixedPitchOnly) {
        const auto notFixedPitch = [&inventory](const QString &family) {
            return !inventory->fixedPitchLower.contains(family.toLower());
        };
        families.erase(std::remove_if(families.begin(), families.end(), notFixedPitch), families.end());
    }
    std::sort(families.begin(), families.end(),
              [](const QString &left, const QString &right) { return left.compare(right, Qt::CaseInsensitive) < 0; });
    return families;
}

QStringList FontFallback::resolveFamilies(Role role, const QStringList &requested, const QString &localeTag)
{
    const CjkPriority priority = cjkPriorityForLocale(localeTag);
    const FallbackCacheKey cacheKey{int(role), requested, int(priority)};
    static QMutex cacheMutex;
    static QHash<FallbackCacheKey, QStringList> cache;
    {
        QMutexLocker lock(&cacheMutex);
        if (const auto found = cache.constFind(cacheKey); found != cache.cend()) return *found;
    }

    const QStringList installed = installedFamilies();
    QStringList resolved;
    const auto appendUnique = [&resolved](const QString &family) {
        if (!family.isEmpty() && !containsInsensitive(resolved, family)) {
            resolved.push_back(family);
        }
    };

    for (const QString &family : requested) {
        appendUnique(matchInstalledFamily(installed, family));
    }

    QStringList platformTails;
    if (role == Role::Ui) {
        platformTails << QStringLiteral("Segoe UI Variable Text") << QStringLiteral("Segoe UI");
    } else if (role == Role::Monospace) {
        platformTails << QString::fromLatin1(kBundledMonoFamily) << QStringLiteral("Cascadia Mono")
                      << QStringLiteral("SF Mono") << QStringLiteral("Consolas") << QStringLiteral("Courier New");
    } else {
        platformTails << QString::fromLatin1(kBundledMonoFamily);
    }

    platformTails << QString::fromLatin1(kBundledSymbolsFamily) << QStringLiteral("Segoe UI Emoji")
                  << QStringLiteral("Apple Color Emoji") << QStringLiteral("Noto Color Emoji");

    appendCjkChain(platformTails, priority, role == Role::Monospace);

    // Complex scripts (Arabic, Hebrew, Devanagari/Indic, Thai) and broad Unicode fallback.
    platformTails << QStringLiteral("Segoe UI") << QStringLiteral("Nirmala UI") << QStringLiteral("Leelawadee UI")
                  << QStringLiteral("Geeza Pro") << QStringLiteral("Arial Hebrew")
                  << QStringLiteral("Kohinoor Devanagari") << QStringLiteral("Thonburi")
                  << QStringLiteral("Arial Unicode MS") << QStringLiteral("Arial");

    for (const QString &family : platformTails) {
        appendUnique(matchingFamily(installed, family));
    }
    if (resolved.isEmpty()) {
        appendUnique(QFont().defaultFamily());
    }

    QMutexLocker lock(&cacheMutex);
    cache.insert(cacheKey, resolved);
    return resolved;
}

QString FontFallback::sanitizeDrawableText(const QString &text)
{
    if (QCoreApplication::closingDown()) return text;
    const qsizetype size = text.size();
    const QChar *data = text.constData();
    QString result;
    bool changed = false;
    bool hasBase = false;
    ThreadGlyphProbe *probe = nullptr;

    for (qsizetype i = 0; i < size;) {
        const char16_t unit = data[i].unicode();
        if (unit < 0x80u) {
            if (changed) result.append(data[i]);
            hasBase = true;
            ++i;
            continue;
        }

        qsizetype step = 1;
        uint codePoint = unit;
        bool invalidSurrogate = false;
        if (QChar::isHighSurrogate(unit)) {
            if (i + 1 < size && QChar::isLowSurrogate(data[i + 1].unicode())) {
                codePoint = QChar::surrogateToUcs4(unit, data[i + 1].unicode());
                step = 2;
            } else {
                invalidSurrogate = true;
            }
        } else if (QChar::isLowSurrogate(unit)) {
            invalidSurrogate = true;
        }

        if (!invalidSurrogate) {
            const bool mark = isMarkCodePoint(codePoint);
            if (isIgnorableCodePoint(codePoint)) {
                if (changed) result.append(data + i, step);
                hasBase = hasBase || !mark;
                i += step;
                continue;
            }
            if (!probe) probe = &glyphProbe();
            if (probe->hasGlyph(codePoint)) {
                if (changed) result.append(data + i, step);
                hasBase = hasBase || !mark;
                i += step;
                continue;
            }
            if (!changed) {
                changed = true;
                result.reserve(size);
                result.append(data, i);
            }
            if (!(mark && hasBase)) {
                result.append(QChar::ReplacementCharacter);
                hasBase = true;
            }
            i += step;
            continue;
        }

        if (!changed) {
            changed = true;
            result.reserve(size);
            result.append(data, i);
        }
        result.append(QChar::ReplacementCharacter);
        hasBase = true;
        i += step;
    }
    return changed ? result : text;
}

void FontFallback::releaseThreadResources()
{
    if (t_activeProbe) t_activeProbe->clearRawFonts();
}

} // namespace span::graphics
