cmake_minimum_required(VERSION 3.22)

project(SpanTui VERSION 0.1.3 LANGUAGES C CXX)

# Windows (MinGW) and macOS (Apple Silicon); every module keeps one
# implementation per platform behind a neutral header.
if(APPLE)
    enable_language(OBJCXX)
elseif(NOT WIN32)
    message(FATAL_ERROR "SpanTui builds on Windows and macOS only.")
endif()

option(SPANTUI_DISABLE_SCCACHE "Disable sccache even when found on PATH" OFF)
find_program(SPANTUI_SCCACHE_EXECUTABLE NAMES sccache)
if(SPANTUI_SCCACHE_EXECUTABLE AND NOT SPANTUI_DISABLE_SCCACHE)
    if("$ENV{SPANTUI_SCCACHE}" STREQUAL "external")
        set(CMAKE_C_COMPILER_LAUNCHER "${SPANTUI_SCCACHE_EXECUTABLE}")
        set(CMAKE_CXX_COMPILER_LAUNCHER "${SPANTUI_SCCACHE_EXECUTABLE}")
        if(APPLE)
            set(CMAKE_OBJCXX_COMPILER_LAUNCHER "${SPANTUI_SCCACHE_EXECUTABLE}")
        endif()
        message(STATUS "Compiler cache: ${SPANTUI_SCCACHE_EXECUTABLE} (external)")
    else()
        # sccache unpacks the originating checkout's cached -MF depfile verbatim on
        # cross-worktree hits, which would make Ninja record headers from another
        # checkout in .ninja_deps. Wrap sccache in a tiny native launcher that
        # rewrites foreign source/build prefixes back to this checkout before Ninja
        # ingests the depfile.
        set(_spantui_launcher_src "${CMAKE_CURRENT_SOURCE_DIR}/tools/sccache_launcher.cpp")
        set(_spantui_launcher_hdr "${CMAKE_CURRENT_SOURCE_DIR}/tools/sccache_launcher_core.h")
        set(_spantui_launcher_bin
            "${CMAKE_BINARY_DIR}/CMakeFiles/spantui-sccache-launcher${CMAKE_EXECUTABLE_SUFFIX}")
        set(_spantui_launcher_rebuild FALSE)
        if(NOT EXISTS "${_spantui_launcher_bin}")
            set(_spantui_launcher_rebuild TRUE)
        elseif("${_spantui_launcher_src}" IS_NEWER_THAN "${_spantui_launcher_bin}"
               OR "${_spantui_launcher_hdr}" IS_NEWER_THAN "${_spantui_launcher_bin}")
            set(_spantui_launcher_rebuild TRUE)
        endif()
        if(_spantui_launcher_rebuild)
            file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/CMakeFiles")
            set(_spantui_launcher_cmd "${CMAKE_CXX_COMPILER}" -std=c++17 -O2)
            if(MINGW)
                list(APPEND _spantui_launcher_cmd -static-libgcc -static-libstdc++)
            endif()
            list(APPEND _spantui_launcher_cmd "${_spantui_launcher_src}" -o "${_spantui_launcher_bin}")
            if(WIN32)
                list(APPEND _spantui_launcher_cmd -lshell32)
            endif()
            execute_process(
                COMMAND ${_spantui_launcher_cmd}
                RESULT_VARIABLE _spantui_launcher_rc
                ERROR_VARIABLE _spantui_launcher_err
            )
            if(NOT _spantui_launcher_rc EQUAL 0)
                message(FATAL_ERROR "Failed to build spantui-sccache-launcher: ${_spantui_launcher_err}")
            endif()
        endif()

        if(NOT "$ENV{SCCACHE_DIR}" STREQUAL "")
            file(TO_CMAKE_PATH "$ENV{SCCACHE_DIR}" _spantui_sccache_dir)
            set(_spantui_basedirs_file "${_spantui_sccache_dir}/spantui-basedirs.txt")
            set(_spantui_basedirs_content "")
            if(EXISTS "${_spantui_basedirs_file}")
                file(READ "${_spantui_basedirs_file}" _spantui_basedirs_content)
            endif()
            string(REPLACE "\r\n" "\n" _spantui_basedirs_lines "${_spantui_basedirs_content}")
            string(REPLACE "\n" ";" _spantui_basedirs_list "${_spantui_basedirs_lines}")
            set(_spantui_append_lines "")
            foreach(_spantui_entry "S ${CMAKE_SOURCE_DIR}" "B ${CMAKE_BINARY_DIR}")
                list(FIND _spantui_basedirs_list "${_spantui_entry}" _spantui_found)
                if(_spantui_found EQUAL -1)
                    string(APPEND _spantui_append_lines "${_spantui_entry}\n")
                endif()
            endforeach()
            if(NOT "${_spantui_append_lines}" STREQUAL "")
                file(MAKE_DIRECTORY "${_spantui_sccache_dir}")
                file(APPEND "${_spantui_basedirs_file}" "${_spantui_append_lines}")
            endif()
        endif()

        set(_spantui_launcher_list
            "${_spantui_launcher_bin}"
            "--source-dir=${CMAKE_SOURCE_DIR}"
            "--binary-dir=${CMAKE_BINARY_DIR}"
            "--"
            "${SPANTUI_SCCACHE_EXECUTABLE}"
        )
        set(CMAKE_C_COMPILER_LAUNCHER "${_spantui_launcher_list}")
        set(CMAKE_CXX_COMPILER_LAUNCHER "${_spantui_launcher_list}")
        if(APPLE)
            set(CMAKE_OBJCXX_COMPILER_LAUNCHER "${_spantui_launcher_list}")
        endif()
        message(STATUS "Compiler cache: ${SPANTUI_SCCACHE_EXECUTABLE} (depfile-rewriting launcher)")
    endif()
else()
    message(STATUS "Compiler cache: none (sccache not on PATH)")
endif()

# Linker the compiler driver runs (-fuse-ld=<value>, e.g. lld); empty keeps the
# toolchain default. The build scripts pass it from SPANTUI_LINKER.
set(SPANTUI_LINKER "" CACHE STRING "Linker for -fuse-ld (empty: the toolchain default)")
if(SPANTUI_LINKER)
    add_link_options("-fuse-ld=${SPANTUI_LINKER}")
    message(STATUS "Linker: ${SPANTUI_LINKER}")
endif()

# Debug info mode: ON (full -g), MINIMAL (-g1 line tables), or OFF (-g0).
set(SPANTUI_DEBUG_INFO "ON" CACHE STRING "Debug info level: ON, MINIMAL (-g1), or OFF (-g0)")
string(TOUPPER "${SPANTUI_DEBUG_INFO}" _spantui_debug_info_upper)
if(_spantui_debug_info_upper STREQUAL "OFF" OR _spantui_debug_info_upper STREQUAL "0" OR _spantui_debug_info_upper STREQUAL "FALSE")
    add_compile_options(-g0)
    message(STATUS "Debug info: off (-g0)")
elseif(_spantui_debug_info_upper STREQUAL "MINIMAL" OR _spantui_debug_info_upper STREQUAL "G1")
    add_compile_options(-g1)
    message(STATUS "Debug info: minimal (-g1)")
endif()

# OFF passes NO_CACHEGEN to qt_add_qml_module, skipping 136 QML->C++ builds for
# rapid local Debug iteration; Release, package, and CI enforce ON.
option(SPANTUI_QML_CACHEGEN "Precompile QML files to C++ via qmlcachegen" ON)

# ON instruments every target with gcov counters (MinGW --coverage) for
# `dev test --coverage`, which builds it in its own tree (build.md). Counters
# update atomically: worker threads racing on them yield negative hit counts.
option(SPANTUI_COVERAGE "Instrument all targets with gcov line/branch counters" OFF)
if(SPANTUI_COVERAGE)
    add_compile_options(--coverage -fprofile-update=atomic)
    add_link_options(--coverage -fprofile-update=atomic)
    message(STATUS "Coverage instrumentation: on")
endif()

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

# GuiPrivate/QuickPrivate are used on purpose and the Qt version is pinned
# (tools/toolchain-versions.json); the per-configure warning says nothing new.
set(QT_NO_PRIVATE_MODULE_WARNING ON)
# Optional for Qt Gui and unused here; looking for it only prints
# "Could NOT find WrapVulkanHeaders".
set(CMAKE_DISABLE_FIND_PACKAGE_WrapVulkanHeaders TRUE)

find_package(Qt6 REQUIRED COMPONENTS Core Concurrent Gui GuiPrivate Network Qml Quick QuickPrivate QuickControls2 ShaderTools Sql Svg Test LinguistTools)

qt_policy(SET QTP0001 NEW)
qt_policy(SET QTP0004 NEW)

option(SPANTUI_INSTALLED_IMAGE "Build the installed product image instead of the local development image" OFF)

# Temporary basename split so local start and package outputs do not collide as
# the same process image name (SpanTui-test vs SpanTui-pre). CMake target stays SpanTui.
# Default to the local-dev image; package-worker overrides to SpanTui-pre.
set(SPANTUI_OUTPUT_NAME "SpanTui-test" CACHE STRING "Output basename for the SpanTui executable")

add_subdirectory(src)

set_source_files_properties(qml/Theme.qml qml/PixelGrid.qml qml/ScrollPolicy.qml
    qml/components/base/PopupLayerStack.qml
    PROPERTIES QT_QML_SINGLETON_TYPE TRUE)

set(TS_FILES
    translations/SpanTui_zh_CN.ts
)

if(WIN32)
    # The ICO is generated from assets/brand/spantui.svg before every dependent
    # build; identical bytes leave the file untouched.
    set(SPANTUI_BRAND_SVG "${CMAKE_CURRENT_SOURCE_DIR}/assets/brand/spantui.svg")
    set(SPANTUI_BRAND_ICO "${CMAKE_CURRENT_SOURCE_DIR}/assets/brand/spantui.ico")
    set(SPANTUI_APP_MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/assets/brand/spantui.manifest")
    set(SPANTUI_DEV_APP_MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/assets/brand/spantui_dev.manifest")
    add_executable(spantui_brand_icon_generator tools/brand_icon_generator.cpp)
    target_link_libraries(spantui_brand_icon_generator PRIVATE Qt6::Core Qt6::Gui Qt6::Svg)
    set_target_properties(spantui_brand_icon_generator PROPERTIES WIN32_EXECUTABLE FALSE)
    add_custom_command(
        OUTPUT "${SPANTUI_BRAND_ICO}"
        COMMAND $<TARGET_FILE:spantui_brand_icon_generator>
                "${SPANTUI_BRAND_SVG}" "${SPANTUI_BRAND_ICO}"
        DEPENDS spantui_brand_icon_generator "${SPANTUI_BRAND_SVG}"
        COMMENT "Generating multi-size Windows icon from assets/brand/spantui.svg"
        VERBATIM)
    add_custom_target(spantui_brand_icon DEPENDS "${SPANTUI_BRAND_ICO}")
    # Script entrypoints invoke this target in a separate build phase before the
    # application build. It checks SVG content even when a copied file preserved an
    # older timestamp; the following build can then see any changed ICO immediately.
    add_custom_target(spantui_brand_icon_refresh
        COMMAND $<TARGET_FILE:spantui_brand_icon_generator>
                "${SPANTUI_BRAND_SVG}" "${SPANTUI_BRAND_ICO}"
        DEPENDS spantui_brand_icon_generator
        COMMENT "Refreshing Windows icon from SVG content"
        VERBATIM)
endif()

qt_add_executable(SpanTui
    src/main.cpp
    src/application/runtime/internal_launch_options.cpp
    src/application/runtime/internal_launch_options.h
    src/application/runtime/qml_types.h
    src/application/runtime/terminal_application.cpp
    src/application/runtime/terminal_application.h
    src/application/runtime/workspace_application.cpp
    src/application/runtime/workspace_application.h
    src/application/runtime/workspace_runtime.cpp
    src/application/runtime/workspace_runtime.h
    src/application/runtime/workspace_visual_harness.cpp
    src/application/runtime/workspace_visual_harness.h
)
set_target_properties(SpanTui PROPERTIES OUTPUT_NAME "${SPANTUI_OUTPUT_NAME}")
# The generated QML type registration includes qml_types.h by its bare name.
target_include_directories(SpanTui PRIVATE src/application/runtime)
if(WIN32)
    set_target_properties(SpanTui PROPERTIES
        # Windows GUI app: without this the PE subsystem is CONSOLE and a
        # black terminal window appears next to the Qt window on every launch.
        WIN32_EXECUTABLE TRUE
    )
    add_dependencies(SpanTui spantui_brand_icon)
    # WIN32_EXECUTABLE needs Qt's WinMain shim. Setting the property after
    # qt_add_executable does not always pull it in via the finalizer alone.
    target_link_libraries(SpanTui PRIVATE Qt6::EntryPointPrivate)
else()
    # An application bundle: the Dock, menu bar and keyboard focus belong to
    # bundles. Unsigned; nothing is notarized (docs/dev.md).
    set_target_properties(SpanTui PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_BUNDLE_NAME "${SPANTUI_OUTPUT_NAME}"
        MACOSX_BUNDLE_GUI_IDENTIFIER "local.spantui.${SPANTUI_OUTPUT_NAME}"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    )
endif()

# Stamp next to the built binary so portable installs can detect newer local builds.
add_custom_command(TARGET SpanTui POST_BUILD
    COMMAND ${CMAKE_COMMAND}
            -DOUT=$<TARGET_FILE_DIR:SpanTui>/spantui-build.json
            -DVERSION=${PROJECT_VERSION}
            -DEXE=$<TARGET_FILE_NAME:SpanTui>
            -P "${CMAKE_SOURCE_DIR}/tools/write_build_stamp.cmake"
    COMMENT "Writing spantui-build.json next to SpanTui"
    VERBATIM)

if(WIN32)
    # windres does not reliably list the ICO in its depfile, hence OBJECT_DEPENDS.
    # The manifests never bind the process to the sparse package: a packaged
    # process makes the taskbar use package visuals instead of the PE icon.
    if(SPANTUI_INSTALLED_IMAGE)
        set(SPANTUI_APP_RESOURCE assets/brand/spantui.rc)
        set(SPANTUI_SELECTED_APP_MANIFEST "${SPANTUI_APP_MANIFEST}")
    else()
        set(SPANTUI_APP_RESOURCE assets/brand/spantui_dev.rc)
        set(SPANTUI_SELECTED_APP_MANIFEST "${SPANTUI_DEV_APP_MANIFEST}")
    endif()
    set_property(SOURCE ${SPANTUI_APP_RESOURCE} APPEND PROPERTY
        OBJECT_DEPENDS "${SPANTUI_BRAND_ICO};${SPANTUI_SELECTED_APP_MANIFEST}")
    target_sources(SpanTui PRIVATE ${SPANTUI_APP_RESOURCE})

    add_library(SpanTui-shell-extension SHARED
        src/platform/windows/shell_extension.cpp
        src/platform/windows/shell_extension_contract.h
        src/platform/windows/spantui_shell_extension.def
    )
    target_include_directories(SpanTui-shell-extension PRIVATE src)
    target_compile_definitions(SpanTui-shell-extension PRIVATE
        UNICODE
        _UNICODE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
    )
    target_link_libraries(SpanTui-shell-extension PRIVATE ole32 shell32 uuid)
    set_target_properties(SpanTui-shell-extension PROPERTIES
        PREFIX ""
        OUTPUT_NAME "SpanTui-shell-extension"
    )
    add_dependencies(SpanTui SpanTui-shell-extension)
endif()

set(_spantui_qml_cachegen_arg "")
if(NOT SPANTUI_QML_CACHEGEN)
    set(_spantui_qml_cachegen_arg NO_CACHEGEN)
    message(STATUS "QML cachegen: off (fast local QML iteration)")
endif()

qt_add_qml_module(SpanTui
    URI SpanTui
    VERSION 1.0
    ${_spantui_qml_cachegen_arg}
    # C++ types derive from QQuickItem and take QFont: without QtQuick the
    # QML compiler cannot resolve them and interprets those bindings.
    DEPENDENCIES QtQuick
    QML_FILES
        qml/Theme.qml
        qml/PixelGrid.qml
        qml/ScrollPolicy.qml
        qml/Main.qml
        qml/TerminalPanel.qml
        qml/BoundaryGallery.qml
        qml/PaneHeaderGallery.qml
        qml/Settings.qml
        qml/components/base/PopupEnter.qml
        qml/components/base/PopupExit.qml
        qml/components/base/PopupLayerStack.qml
        qml/components/base/PopupToggleGuard.qml
        qml/components/common/ActionList.qml
        qml/components/common/AnchorPanel.qml
        qml/components/common/AnchorPopup.qml
        qml/components/common/AppComboBox.qml
        qml/components/common/AppContextMenu.qml
        qml/components/common/AppDialog.qml
        qml/components/common/AppPopup.qml
        qml/components/common/AppSwitch.qml
        qml/components/common/ChromeButton.qml
        qml/components/common/CodeViewport.qml
        qml/components/common/ComboOptionRow.qml
        qml/components/common/ComboPopupList.qml
        qml/components/common/ConfirmDialog.qml
        qml/components/common/CrispSurface.qml
        qml/components/common/DesktopFlickable.qml
        qml/components/common/DesktopListView.qml
        qml/components/common/DesktopScrollView.qml
        qml/components/common/DesktopWheelHandler.qml
        qml/components/common/DiffStat.qml
        qml/components/common/EmptyState.qml
        qml/components/common/FadeText.qml
        qml/components/common/FileIcon.qml
        qml/components/common/FilterBar.qml
        qml/components/common/FindBar.qml
        qml/components/common/FontPicker.qml
        qml/components/common/FontSettingsGroup.qml
        qml/components/common/FontWeightPicker.qml
        qml/components/common/GridCol.qml
        qml/components/common/GridRow.qml
        qml/components/common/HelpTooltip.qml
        qml/components/common/HoverTip.qml
        qml/components/common/Icon.qml
        qml/components/common/InlineBanner.qml
        qml/components/common/ListItem.qml
        qml/components/common/LoadingSpinner.qml
        qml/components/common/MonoText.qml
        qml/components/common/NameDialog.qml
        qml/components/common/NavRow.qml
        qml/components/common/OverflowProgressBar.qml
        qml/components/common/PaneHeader.qml
        qml/components/common/PaneLoading.qml
        qml/components/common/PixelLine.qml
        qml/components/common/PopupSurface.qml
        qml/components/common/ProgramIcon.qml
        qml/components/common/RenderText.qml
        qml/components/common/RenderTextEdit.qml
        qml/components/common/ResizeHandle.qml
        qml/components/common/SectionLabel.qml
        qml/components/common/SegmentedControl.qml
        qml/components/common/SettingRow.qml
        qml/components/common/SlimScrollBar.qml
        qml/components/common/StatusIcon.qml
        qml/components/common/Stepper.qml
        qml/components/common/TerminalText.qml
        qml/components/common/Tip.qml
        qml/components/common/TreeChevron.qml
        qml/components/common/TreeExpandHost.qml
        qml/components/common/TreeGroupHeader.qml
        qml/components/common/TreeListView.qml
        qml/components/common/UiField.qml
        qml/components/common/UiText.qml
        qml/components/common/WindowControls.qml
        qml/components/business/editor/CodePreview.qml
        qml/components/business/editor/DiffPreview.qml
        qml/components/business/editor/EditorSearchBar.qml
        qml/components/business/editor/EditorStatusBar.qml
        qml/components/business/files/FileTreePane.qml
        qml/components/business/git/BranchPopup.qml
        qml/components/business/git/CommitHoverCard.qml
        qml/components/business/git/DiffDirRow.qml
        qml/components/business/git/DiffFileRow.qml
        qml/components/business/git/GitCommitDiffList.qml
        qml/components/business/git/GitFileTreeRow.qml
        qml/components/business/git/GitStatusMark.qml
        qml/components/business/git/GitLogView.qml
        qml/components/business/git/GitPane.qml
        qml/components/business/git/GitRefBadge.qml
        qml/components/business/git/GitRefsTree.qml
        qml/components/business/git/RefsSectionHeader.qml
        qml/components/business/messages/MessageCard.qml
        qml/components/business/messages/MessageCenterPopup.qml
        qml/components/business/messages/MessageToastStack.qml
        qml/components/business/messages/TaskProgressPopup.qml
        qml/components/business/preview/MarkdownPreview.qml
        qml/components/business/preview/PreviewPane.qml
        qml/components/business/remote/RemoteFilePane.qml
        qml/components/business/remote/RemoteHostDialog.qml
        qml/components/business/remote/SshPromptDialog.qml
        qml/components/business/settings/ColorPickerPopup.qml
        qml/components/business/settings/ColorSchemeEditor.qml
        qml/components/business/settings/DeveloperSettingsSection.qml
        qml/components/business/settings/EnvironmentSettingsSection.qml
        qml/components/business/settings/GeneralSettingsSection.qml
        qml/components/business/settings/InterfaceSettingsSection.qml
        qml/components/business/settings/RemoteSettingsSection.qml
        qml/components/business/settings/SettingsSection.qml
        qml/components/business/settings/ShortcutRecorder.qml
        qml/components/business/settings/ShortcutSettingsSection.qml
        qml/components/business/settings/TerminalColorSchemeSettings.qml
        qml/components/business/settings/TerminalSettingsSection.qml
        qml/components/business/terminal/ResourceStrip.qml
        qml/components/business/terminal/TerminalCloseDialog.qml
        qml/components/business/terminal/TerminalPane.qml
        qml/components/business/terminal/TerminalSurface.qml
        qml/components/business/update/UpdateProgressDialog.qml
        qml/components/business/workspace/ContentContainer.qml
        qml/components/business/workspace/EditorHeaderRow.qml
        qml/components/business/workspace/RightDock.qml
        qml/components/business/workspace/Sidebar.qml
        qml/components/business/workspace/SidebarToggles.qml
        qml/components/business/workspace/TerminalHeaderRow.qml
        qml/components/business/app/AppCommands.qml
        qml/components/business/app/AppShortcuts.qml
        qml/components/business/app/MacMenuBar.qml
        qml/components/business/workspace/CanvasDragGhost.qml
        qml/components/business/workspace/CanvasDropTarget.qml
        qml/components/business/workspace/CanvasSeamController.qml
        qml/components/business/workspace/CanvasSeamHandle.qml
        qml/components/business/workspace/TileDragController.qml
        qml/components/business/workspace/WorkspaceCanvas.qml
        qml/components/business/workspace/ZoneTileDelegate.qml
        qml/components/business/workspace/WorkspaceTab.qml
        qml/components/business/workspace/WorktreeDialog.qml
        qml/components/business/workspace/WorktreeRootDialog.qml
)

add_custom_command(TARGET SpanTui POST_BUILD
    COMMAND ${CMAKE_COMMAND}
            -DQML_MODULE_DIR=${CMAKE_CURRENT_BINARY_DIR}/SpanTui/qml
            -DSOURCE_QML_DIR=${CMAKE_CURRENT_SOURCE_DIR}/qml
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tools/prune_stale_qml_module.cmake"
    COMMENT "Prune QML module copies that no longer exist in source"
    VERBATIM
)

# Bundled Span Mono (terminal/editor), Span Sans (UI) and Span Symbols (Nerd
# icon fallback) faces, registered by main.cpp. Rebuilt by
# `python dev.py vendor fonts`. Tests that need the faces embed the same
# resource rather than reading the checkout by an absolute path.
file(GLOB SPAN_FONT_FILES CONFIGURE_DEPENDS
    assets/fonts/Span*.ttf assets/fonts/SpanFonts-LICENSE-*.txt)
function(spantui_add_font_resources target)
    qt_add_resources(${target} "spantui_fonts"
        PREFIX "/fonts"
        BASE "${CMAKE_SOURCE_DIR}/assets/fonts"
        FILES ${SPAN_FONT_FILES}
    )
endfunction()
spantui_add_font_resources(SpanTui)

qt_add_resources(SpanTui "spantui_brand"
    PREFIX "/"
    FILES
        assets/brand/spantui.ico
        assets/brand/spantui.svg
)

# Chrome stroke icons — one SVG per iconName (plus <name>.motion.json for
# animated ones), extracted by UiIconCatalog.
# file-icons.json maps file/folder names onto those stems for the explorer tree.
file(GLOB_RECURSE UI_ICON_FILES CONFIGURE_DEPENDS
    assets/icons/*.svg assets/icons/*.motion.json)
# Compiled icon resources travel with the code that loads them
# (UiIconCatalog, FileIconTheme), not with the executable.
add_library(SpanUiIcons STATIC)
qt_add_resources(SpanUiIcons ui_icons
    PREFIX "/icons"
    BASE assets/icons
    FILES assets/icons/file-icons.json ${UI_ICON_FILES}
)
target_link_libraries(SpanUiIcons PUBLIC Qt6::Core)
target_link_libraries(SpanWorkspace PUBLIC SpanUiIcons)

qt_add_translations(SpanTui
    TS_FILES ${TS_FILES}
    RESOURCE_PREFIX "/i18n"
)

target_link_libraries(SpanTui
    PRIVATE
        SpanApplication
        # Direct links give qmltyperegistrar the Qt Gui/Quick metatypes
        # (QFont, QQuickItem) the foreign types in qml_types.h refer to.
        Qt6::Gui
        Qt6::Quick
        Qt6::QuickControls2
)

target_compile_definitions(SpanTui PRIVATE SPANTUI_VERSION="${PROJECT_VERSION}")

# Analytic rounded surfaces compiled into portable Qt Shader Baker packages.
qt_add_shaders(SpanTui "spantui_boundary_shaders"
    BATCHABLE
    PREFIX "/shaders"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/shaders"
    FILES
        shaders/crisp_surface.vert
        shaders/crisp_surface.frag
)

add_custom_target(spantui_update_translations
    COMMAND "$<TARGET_FILE:Qt6::lupdate>"
            "${CMAKE_SOURCE_DIR}/qml" "${CMAKE_SOURCE_DIR}/src"
            -recursive -locations none -no-obsolete
            -ts "${CMAKE_SOURCE_DIR}/translations/SpanTui_zh_CN.ts"
    COMMENT "Updating the committed translation catalog"
    VERBATIM
)

enable_testing()

get_target_property(SPANTUI_QT_CORE_LOCATION Qt6::Core IMPORTED_LOCATION_RELEASE)
if(NOT SPANTUI_QT_CORE_LOCATION)
    get_target_property(SPANTUI_QT_CORE_LOCATION Qt6::Core IMPORTED_LOCATION)
endif()
get_filename_component(SPANTUI_QT_BIN_DIR "${SPANTUI_QT_CORE_LOCATION}" DIRECTORY)
get_filename_component(SPANTUI_CXX_BIN_DIR "${CMAKE_CXX_COMPILER}" DIRECTORY)
# Without a console QtTest logs to OutputDebugString, leaving
# --output-on-failure empty.
#
# TEMP/TMP/APPDATA/LOCALAPPDATA point into .dev/tmp/tests/<name>/, one per
# test: CTest runs in parallel and fixed file names there would collide.
set(SPANTUI_DEV_DIR "${CMAKE_SOURCE_DIR}/.dev")
set(SPANTUI_TEST_ENVIRONMENT_MODIFICATION
    "PATH=path_list_prepend:${SPANTUI_QT_BIN_DIR}"
    "PATH=path_list_prepend:${SPANTUI_CXX_BIN_DIR}"
    "QT_FORCE_STDERR_LOGGING=set:1"
    # Git exports these to hooks (GIT_DIR points into .git/worktrees/<name>
    # in a linked worktree); a test's git child must find its own fixture
    # repository, not the checkout that ran the hook.
    "GIT_DIR=unset:"
    "GIT_WORK_TREE=unset:"
    "GIT_INDEX_FILE=unset:"
    "GIT_COMMON_DIR=unset:"
    "GIT_OBJECT_DIRECTORY=unset:"
    "GIT_ALTERNATE_OBJECT_DIRECTORIES=unset:"
    "GIT_PREFIX=unset:"
)
set(SPANTUI_OFFSCREEN_ENVIRONMENT_MODIFICATION "QT_QPA_PLATFORM=set:offscreen")
if(WIN32)
    # On Windows the offscreen font database scans only QT_QPA_FONTDIR
    # (default <Qt>/lib/fonts, absent there); on macOS it asks Core Text.
    file(TO_CMAKE_PATH "$ENV{SystemRoot}/Fonts" SPANTUI_SYSTEM_FONT_DIR)
    list(APPEND SPANTUI_OFFSCREEN_ENVIRONMENT_MODIFICATION "QT_QPA_FONTDIR=set:${SPANTUI_SYSTEM_FONT_DIR}")
endif()

# The scratch directory of test `name`; its TEMP/TMP is the temp/ child.
set(SPANTUI_TEST_SCRATCH_DIR "${SPANTUI_DEV_DIR}/tmp/tests")

# The TEMP/TMP directory of test `name`, in native form.
function(spantui_test_temp_dir name out)
    file(TO_NATIVE_PATH "${SPANTUI_TEST_SCRATCH_DIR}/${name}/temp" _dir)
    set(${out} "${_dir}" PARENT_SCOPE)
endfunction()

# Gives test `name` the shared environment plus its own temp and data
# folders: TEMP, TMP, APPDATA and LOCALAPPDATA on Windows; TMPDIR and the
# Library/Application Support under a scratch HOME on macOS. OFFSCREEN adds
# the offscreen platform; EXTRA appends entries.
function(spantui_set_test_environment name)
    cmake_parse_arguments(ARG "OFFSCREEN" "" "EXTRA" ${ARGN})
    spantui_test_temp_dir(${name} _temp)
    if(WIN32)
        file(TO_NATIVE_PATH "${SPANTUI_TEST_SCRATCH_DIR}/${name}/appdata" _appdata)
        file(TO_NATIVE_PATH "${SPANTUI_TEST_SCRATCH_DIR}/${name}/localappdata" _localappdata)
        file(MAKE_DIRECTORY "${_temp}" "${_appdata}" "${_localappdata}")
        set(_env ${SPANTUI_TEST_ENVIRONMENT_MODIFICATION}
            "TEMP=set:${_temp}"
            "TMP=set:${_temp}"
            "APPDATA=set:${_appdata}"
            "LOCALAPPDATA=set:${_localappdata}")
    else()
        # Git and ssh read their configuration from HOME too; the scratch
        # HOME keeps the developer's out of the tests.
        set(_home "${SPANTUI_TEST_SCRATCH_DIR}/${name}/home")
        file(MAKE_DIRECTORY "${_temp}" "${_home}/Library/Application Support")
        set(_env ${SPANTUI_TEST_ENVIRONMENT_MODIFICATION}
            "TMPDIR=set:${_temp}"
            "HOME=set:${_home}")
    endif()
    if(ARG_OFFSCREEN)
        list(APPEND _env ${SPANTUI_OFFSCREEN_ENVIRONMENT_MODIFICATION})
    endif()
    list(APPEND _env ${ARG_EXTRA})
    set_tests_properties(${name} PROPERTIES ENVIRONMENT_MODIFICATION "${_env}")
endfunction()

# qmlimportscanner runs per Qml executable at configure time to link static
# plugins; with a shared Qt it links nothing yet dominates a reconfigure.
function(spantui_skip_qml_import_scan target)
    set_target_properties(${target} PROPERTIES QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
endfunction()

# Unit tests link the domain library that owns the code under test; the
# library's own link edges bring in everything below it.
function(spantui_add_library_test target source)
    cmake_parse_arguments(ARG "OFFSCREEN" "" "LIBS;SOURCES" ${ARGN})
    qt_add_executable(${target} ${source} ${ARG_SOURCES})
    spantui_skip_qml_import_scan(${target})
    target_include_directories(${target} PRIVATE "${CMAKE_SOURCE_DIR}/tests/support")
    target_link_libraries(${target} PRIVATE ${ARG_LIBS} Qt6::Test)
    add_test(NAME ${target} COMMAND ${target})
    if(ARG_OFFSCREEN)
        spantui_set_test_environment(${target} OFFSCREEN)
    else()
        spantui_set_test_environment(${target})
    endif()
endfunction()

# The composition root's only test: the Debug visual harness starts the
# workspace offscreen with isolated data, opens a real terminal, saves one
# frame and quits. Its .dev/tmp directory keeps git from climbing into this
# checkout.
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    file(TO_NATIVE_PATH "${SPANTUI_DEV_DIR}" SPANTUI_TEST_DEV_DIR)
    spantui_test_temp_dir(workspace_startup_smoke _smoke_temp)
    add_test(NAME workspace_startup_smoke
        COMMAND SpanTui
                --data-dir "${_smoke_temp}/data"
                "--workspace-shot=${_smoke_temp}/workspace-smoke.png"
                "--workspace-shot-project=${_smoke_temp}/project"
                --workspace-shot-terminal
                --workspace-shot-ui-audit
                --workspace-shot-delay-ms=500
                "--resource-report=${_smoke_temp}/workspace-smoke-resources.jsonl"
                --trace-viewport)
    set_tests_properties(workspace_startup_smoke PROPERTIES TIMEOUT 60)
    spantui_set_test_environment(workspace_startup_smoke OFFSCREEN
        EXTRA "GIT_CEILING_DIRECTORIES=set:${SPANTUI_TEST_DEV_DIR}")
endif()

# CTest runs product tests only; static checks run in `python dev.py check`.
spantui_add_library_test(core_unit_tests
    tests/core/core_unit_tests_main.cpp
    LIBS SpanCore Qt6::Sql
    SOURCES
        tests/core/product_paths_test.cpp
        tests/core/workspace_database_migration_test.cpp)

spantui_add_library_test(documents_unit_tests
    tests/documents/documents_unit_tests_main.cpp
    OFFSCREEN
    LIBS SpanDocuments
    SOURCES
        tests/documents/text_buffer_test.cpp
        tests/documents/editor_controller_test.cpp
        tests/documents/document_manager_test.cpp
        tests/documents/code_viewport_test.cpp
        tests/markdown/markdown_network_policy_test.cpp)

spantui_add_library_test(workspace_unit_tests
    tests/workspace/workspace_unit_tests_main.cpp
    LIBS SpanWorkspace
    SOURCES
        tests/workspace/session_model_test.cpp
        tests/workspace/workspace_layout_test.cpp)

spantui_add_library_test(application_tests
    tests/application/application_tests_main.cpp
    OFFSCREEN
    LIBS SpanApplication
    SOURCES
        tests/application/settings_test.cpp
        tests/application/workspace_controller_test.cpp
        tests/application/project_workspace_registry_test.cpp
        tests/application/single_instance_router_test.cpp
        tests/application/launch_options_test.cpp
        tests/application/graphics_mode_service_test.cpp
        tests/application/shortcut_registry_test.cpp
        tests/update/update_service_test.cpp
        tests/application/resource_monitor_test.cpp
        tests/application/window_chrome_clamp_test.cpp
        tests/application/workspace_session_routing_test.cpp
        tests/application/message_center_test.cpp)

spantui_add_library_test(git_unit_test
    tests/git/git_unit_test.cpp LIBS SpanGit)
spantui_add_library_test(git_smoke_test
    tests/git/git_smoke_test.cpp LIBS SpanGit)

spantui_add_library_test(remote_unit_test
    tests/remote/remote_unit_main.cpp
    LIBS SpanRemote
    SOURCES
        tests/remote/ssh_command_test.cpp
        tests/remote/remote_shell_channel_test.cpp)

spantui_add_library_test(terminal_unit_test
    tests/terminal/terminal_unit_main.cpp
    LIBS SpanTerminal SpanGhosttyVt
    SOURCES
        tests/terminal/ghostty_engine_test.cpp
        tests/terminal/terminal_core_worker_test.cpp
        tests/terminal/terminal_input_routing_test.cpp
        tests/terminal/terminal_paste_test.cpp
        tests/terminal/terminal_manager_test.cpp)

spantui_add_library_test(terminal_session_test
    tests/terminal/terminal_session_test.cpp
    OFFSCREEN
    LIBS SpanTerminal)

if(WIN32)
    target_sources(workspace_unit_tests PRIVATE tests/workspace/file_tree_model_test.cpp)

    spantui_add_library_test(win_conpty_process_test
        tests/terminal/win_conpty_process_test.cpp LIBS SpanTerminal)
    spantui_add_library_test(remote_security_win_test
        tests/remote/remote_security_win_main.cpp
        LIBS SpanRemote Qt6::Sql
        SOURCES
            tests/remote/ssh_askpass_test.cpp
            tests/remote/remote_host_registry_test.cpp)
    spantui_add_library_test(process_containment_test
        tests/platform/process_containment_test.cpp LIBS SpanPlatform)

    add_executable(argv_echo_child tests/platform/argv_echo_child.cpp)
    target_link_libraries(argv_echo_child PRIVATE shell32)
    add_dependencies(process_containment_test argv_echo_child)
    add_dependencies(application_tests argv_echo_child)

    add_executable(pty_echo_child tests/terminal/pty_echo_child.cpp)
    target_compile_definitions(pty_echo_child PRIVATE _WIN32_WINNT=0x0A00 NTDDI_VERSION=0x0A000006)
    add_dependencies(terminal_session_test pty_echo_child)
    add_dependencies(win_conpty_process_test pty_echo_child)
else()
    spantui_add_library_test(mac_pty_process_test
        tests/terminal/mac_pty_process_test.cpp LIBS SpanTerminal)
    spantui_add_library_test(credential_protection_test
        tests/platform/credential_protection_test.cpp LIBS SpanPlatform)
endif()

# Core tests: see docs/dev.md.
set(SPANTUI_CORE_TESTS
    core_unit_tests
    documents_unit_tests
    workspace_unit_tests
    application_tests
    git_unit_test
    remote_unit_test
    terminal_unit_test
    terminal_session_test
    workspace_startup_smoke)
if(WIN32)
    list(APPEND SPANTUI_CORE_TESTS win_conpty_process_test)
else()
    list(APPEND SPANTUI_CORE_TESTS mac_pty_process_test)
endif()
foreach(_core_test IN LISTS SPANTUI_CORE_TESTS)
    if(TEST ${_core_test})
        set_tests_properties(${_core_test} PROPERTIES LABELS core)
    elseif(NOT _core_test STREQUAL "workspace_startup_smoke") # Debug trees only
        message(FATAL_ERROR "SPANTUI_CORE_TESTS names an unregistered test: ${_core_test}")
    endif()
endforeach()
