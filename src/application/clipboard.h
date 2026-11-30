#pragma once

#include <QObject>

namespace span::application {

class Clipboard final : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;

    Q_INVOKABLE void copyText(const QString &text) const;
};

}
