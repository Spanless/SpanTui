#include "application/ui_icon_catalog.h"

#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QXmlStreamReader>
#include <QtDebug>

#include <utility>

UiIconCatalog::UiIconCatalog(QObject *parent) : QObject(parent) {
    Q_INIT_RESOURCE(ui_icons);
    m_ready = load();
}

bool UiIconCatalog::ready() const {
    return m_ready;
}

QStringList UiIconCatalog::names() const {
    QStringList keys = m_paths.keys();
    keys.sort();
    return keys;
}

QString UiIconCatalog::path(const QString &name) const {
    if (!m_ready || name.isEmpty()) {
        return {};
    }
    const auto it = m_paths.constFind(name);
    if (it == m_paths.cend()) {
        qWarning("UiIconCatalog: unknown icon name: %s", qPrintable(name));
        return {};
    }
    return *it;
}

bool UiIconCatalog::filled(const QString &name) const {
    if (!m_ready || name.isEmpty()) {
        return false;
    }
    return m_filled.value(name, false);
}

bool UiIconCatalog::animated(const QString &name) const {
    return motion(name) != nullptr;
}

const IconMotionSpec *UiIconCatalog::motion(const QString &name) const
{
    if (!m_ready || name.isEmpty()) {
        return nullptr;
    }
    if (const auto cached = m_motions.constFind(name); cached != m_motions.cend()) {
        return cached->get();
    }
    const auto pending = m_pendingMotions.find(name);
    if (pending == m_pendingMotions.end()) {
        return nullptr;
    }
    const PendingMotion entry = std::move(pending.value());
    m_pendingMotions.erase(pending);

    QFile motionFile(entry.filePath);
    QJsonParseError jsonError;
    const QJsonDocument document = motionFile.open(QIODevice::ReadOnly)
        ? QJsonDocument::fromJson(motionFile.readAll(), &jsonError)
        : QJsonDocument();
    auto spec = std::make_shared<IconMotionSpec>();
    QString reason = jsonError.error != QJsonParseError::NoError ? jsonError.errorString() : QString();
    if (!document.isObject() || !IconMotionSpec::parse(document.object(), entry.pathIds, spec.get(), &reason)) {
        qWarning("UiIconCatalog: invalid motion %s: %s", qPrintable(entry.filePath), qPrintable(reason));
        return nullptr;
    }
    const IconMotionSpec *raw = spec.get();
    m_motions.insert(name, std::move(spec));
    return raw;
}

namespace {

constexpr QLatin1StringView kSvgSuffix{".svg"};
constexpr QLatin1StringView kMotionSuffix{".motion.json"};

bool looksFilled(const QStringView fill, const QStringView stroke)
{
    const bool hasFill = fill == QLatin1String("currentColor");
    const bool noStroke = stroke.isEmpty() || stroke == QLatin1String("none");
    return hasFill && noStroke;
}
}

UiIconCatalog::ParsedIcon UiIconCatalog::parseSvg(const QString &filePath, bool collectIds)
{
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }

    QXmlStreamReader xml(&file);
    QStringList parts;
    QHash<QString, QString> ids;
    bool filled = false;
    bool sawRoot = false;
    int defsDepth = 0;
    while (!xml.atEnd()) {
        const auto token = xml.readNext();
        if (token == QXmlStreamReader::EndElement && xml.name() == QLatin1String("defs")) {
            --defsDepth;
            continue;
        }
        if (token != QXmlStreamReader::StartElement) {
            continue;
        }
        if (!sawRoot) {
            sawRoot = true;
            if (xml.name() != QLatin1String("svg")) {
                return {};
            }
            filled = looksFilled(xml.attributes().value(QLatin1String("fill")),
                                 xml.attributes().value(QLatin1String("stroke")));
            continue;
        }
        if (xml.name() == QLatin1String("defs")) {
            ++defsDepth;
            continue;
        }
        if (xml.name() != QLatin1String("path")) {
            continue;
        }
        if (defsDepth > 0 && !collectIds) {
            continue;
        }
        const auto attrs = xml.attributes();
        const QString data = attrs.value(QLatin1String("d")).toString().trimmed();
        if (data.isEmpty()) {
            continue;
        }
        if (collectIds) {
            const QString id = attrs.value(QLatin1String("id")).toString();
            if (!id.isEmpty()) {
                ids.insert(id, data);
            }
        }
        // Static glyphs skip <defs>, which only holds motion-only paths.
        if (defsDepth > 0) {
            continue;
        }
        parts.append(data);
        if (attrs.hasAttribute(QLatin1String("fill")) || attrs.hasAttribute(QLatin1String("stroke"))) {
            filled = looksFilled(attrs.value(QLatin1String("fill")), attrs.value(QLatin1String("stroke")));
        }
    }
    if (xml.hasError() || !sawRoot || parts.isEmpty()) {
        return {};
    }
    return {parts.join(QLatin1Char(' ')), filled, std::move(ids)};
}

bool UiIconCatalog::load()
{
    m_paths.clear();
    m_filled.clear();
    m_pendingMotions.clear();
    m_motions.clear();
    const auto failClosed = [this] {
        m_paths.clear();
        m_filled.clear();
        m_pendingMotions.clear();
        m_motions.clear();
        return false;
    };

    QDirIterator iterator(QStringLiteral(":/icons"), QStringList{QStringLiteral("*.svg")}, QDir::Files,
                          QDirIterator::Subdirectories);
    if (!iterator.hasNext()) {
        qWarning("UiIconCatalog: no SVG files under :/icons");
        return false;
    }

    while (iterator.hasNext()) {
        const QString filePath = iterator.next();
        const QString name = QFileInfo(filePath).completeBaseName();
        if (name.isEmpty()) {
            qWarning("UiIconCatalog: empty icon name for %s", qPrintable(filePath));
            return failClosed();
        }
        if (m_paths.contains(name)) {
            qWarning("UiIconCatalog: duplicate icon name: %s", qPrintable(name));
            return failClosed();
        }

        const QString motionPath = filePath.chopped(kSvgSuffix.size()) + kMotionSuffix;
        const bool hasMotion = QFile::exists(motionPath);

        ParsedIcon parsed = parseSvg(filePath, hasMotion);
        if (parsed.path.isEmpty()) {
            qWarning("UiIconCatalog: missing path data: %s", qPrintable(filePath));
            return failClosed();
        }
        m_paths.insert(name, std::move(parsed.path));
        m_filled.insert(name, parsed.filled);
        if (hasMotion) {
            m_pendingMotions.insert(name, PendingMotion{motionPath, std::move(parsed.ids)});
        }
    }

    return !m_paths.isEmpty();
}
