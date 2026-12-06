add_library(SpanDocuments STATIC
    code_viewport_item.cpp
    code_viewport_item.h
    code_viewport_scene_graph.cpp
    code_viewport_scene_graph.h
    document_manager.cpp
    document_manager.h
    document_monitoring.cpp
    document_persistence.cpp
    editor_controller.cpp
    editor_controller.h
    markdown_document_renderer.cpp
    markdown_document_renderer.h
    markdown_gfm_adapter.cpp
    markdown_gfm_adapter.h
    markdown_network_policy.cpp
    markdown_network_policy.h
    markdown_remote_image_loader.cpp
    markdown_remote_image_loader.h
    text_buffer.cpp
    text_buffer.h
)
target_link_libraries(SpanDocuments
    PUBLIC SpanCore SpanGraphics Qt6::Concurrent Qt6::Gui Qt6::Network Qt6::Quick Qt6::Sql
)
qt_extract_metatypes(SpanDocuments)
