#pragma once

#include <QString>

class QQuickWindow;

namespace span::platform {

struct GraphicsAdapter {
    QString name;
    bool software = false;
};

// Call before QGuiApplication exists to apply platform graphics defaults.
void configureGraphicsEnvironment();

// Valid only after the window has rendered.
GraphicsAdapter graphicsAdapter(QQuickWindow *window);

} // namespace span::platform
