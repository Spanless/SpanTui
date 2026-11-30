#pragma once

#include "application/appearance_settings.h"
#include "application/clipboard.h"
#include "application/settings_store.h"
#include "application/terminal_settings.h"
#include "application/workspace_settings.h"

namespace span::application {

// Must outlive the QML engine.
struct Preferences final {
    Preferences() = default;
    Preferences(const Preferences &) = delete;
    Preferences &operator=(const Preferences &) = delete;

    bool open(SettingsStore::Mode mode);

    SettingsStore store;
    AppearanceSettings appearance{&store};
    TerminalSettings terminal{&store, &appearance};
    WorkspaceSettings workspace{&store};
    Clipboard clipboard;
};

}
