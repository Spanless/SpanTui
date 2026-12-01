#pragma once

#include <QQuickImageProvider>

class ProgramIconProvider final : public QQuickImageProvider {
public:
    ProgramIconProvider();

    QImage requestImage(const QString &id, QSize *size, const QSize &requestedSize) override;
};
