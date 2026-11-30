#pragma once

#include "terminal/api/terminal_process.h"

#include <memory>

namespace span::terminal {

std::unique_ptr<TerminalProcess> createPlatformTerminalProcess();

// Call before the first session starts (Windows only; --conpty=system).
void setPreferSystemConsoleHost(bool prefer);

} // namespace span::terminal
