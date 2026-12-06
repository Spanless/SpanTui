add_library(SpanGraphics STATIC
    distance_field_rasterizer.cpp
    distance_field_rasterizer.h
    font_fallback.cpp
    font_fallback.h
    glyph_atlas.cpp
    glyph_atlas.h
    glyph_material.cpp
    glyph_material.h
    glyph_run_cache.cpp
    glyph_run_cache.h
    glyph_vertex.h
    scene_graph_mesh.cpp
    scene_graph_mesh.h
    triangle_raster.h
    unicode_text.cpp
    unicode_text.h
)

target_link_libraries(SpanGraphics
    PUBLIC SpanCore Qt6::Core Qt6::Gui Qt6::Quick
    PRIVATE Qt6::GuiPrivate
)

qt_add_shaders(SpanGraphics "spangraphics_shaders"
    BATCHABLE
    PREFIX "/shaders/graphics"
    BASE "${CMAKE_SOURCE_DIR}/shaders"
    FILES
        ${CMAKE_SOURCE_DIR}/shaders/glyph_quad.vert
        ${CMAKE_SOURCE_DIR}/shaders/glyph_quad.frag
)
# Subpixel text requires dual-source blending (Direct3D only).
qt_add_shaders(SpanGraphics "spangraphics_subpixel_shaders"
    NOGLSL
    NOMSL
    PREFIX "/shaders/graphics"
    BASE "${CMAKE_SOURCE_DIR}/shaders"
    FILES
        ${CMAKE_SOURCE_DIR}/shaders/glyph_quad_subpixel.frag
)
