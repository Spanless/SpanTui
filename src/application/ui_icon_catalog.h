#pragma once

#include "application/icon_motion.h"

#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>

#include <memory>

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

    struct PendingMotion {
        QString filePath;
        QHash<QString, QString> pathIds;
    };

    bool load();
    static ParsedIcon parseSvg(const QString &filePath, bool collectIds);

    bool m_ready = false;
    QHash<QString, QString> m_paths;
    QHash<QString, bool> m_filled;
    mutable QHash<QString, PendingMotion> m_pendingMotions;
    // Heap-allocate specs so lazy QHash growth never invalidates pointers held by IconMotion.
    mutable QHash<QString, std::shared_ptr<IconMotionSpec>> m_motions;
};
