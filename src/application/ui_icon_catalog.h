#pragma once

#include "application/icon_motion.h"

#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>

class UiIconCatalog final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool ready READ ready CONSTANT FINAL)

public:
    explicit UiIconCatalog(QObject *parent = nullptr);

    bool ready() const;
    QStringList names() const;

    Q_INVOKABLE QString path(const QString &name) const;
    Q_INVOKABLE bool filled(const QString &name) const;
    Q_INVOKABLE bool animated(const QString &name) const;
    const IconMotionSpec *motion(const QString &name) const;

private:
    struct ParsedIcon {
        QString path;
        bool filled = false;
        QHash<QString, QString> ids;
    };

    bool load();
    static ParsedIcon parseSvg(const QString &filePath);

    bool m_ready = false;
    QHash<QString, QString> m_paths;
    QHash<QString, bool> m_filled;
    QHash<QString, IconMotionSpec> m_motions;
};
