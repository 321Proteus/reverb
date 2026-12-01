target_sources(reverb PRIVATE
    graph_view.cpp
    graph_view.hpp
    panel.cpp
    panel.hpp
    progress.cpp
    progress.hpp
    report.cpp
    report.hpp
    signal_view.cpp
    signal_view.hpp
    tree.cpp
    tree.hpp
)

# The panel icon, as RV_LOGO_SVG in logo_svg_embed.h
rv_embed_header(
    ${CMAKE_SOURCE_DIR}/assets/logo.svg
    RV_LOGO_SVG
    ${RV_GENERATED_DIR}/logo_svg_embed.h
)
