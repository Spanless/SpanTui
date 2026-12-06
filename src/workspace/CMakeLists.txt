add_library(SpanWorkspace STATIC
    file_icon_theme.cpp
    file_icon_theme.h
    file_tree_model.cpp
    file_tree_model.h
    file_tree_storage.cpp
    layout_tree.cpp
    layout_tree.h
    scope.h
    session_model.cpp
    session_model.h
    workspace_constants.h
    workspace_layout.cpp
    workspace_layout.h
    workspace_layout_json.cpp
    workspace_layout_json.h
)
target_link_libraries(SpanWorkspace
    PUBLIC SpanCore SpanPlatform Qt6::Concurrent Qt6::Gui
)
qt_extract_metatypes(SpanWorkspace)
