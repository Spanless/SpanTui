#pragma once

#include <QString>

class QQuickWindow;

namespace span::platform {

struct GraphicsAdapter {
    QString name;
    bool software = false;
};

// Valid only after the window has rendered.
GraphicsAdapter graphicsAdapter(QQuickWindow *window);

} // namespace span::platform
