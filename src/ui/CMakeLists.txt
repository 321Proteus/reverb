target_sources(reverb PRIVATE
    # The IDA views
    views/panel.cpp
    views/panel.hpp
    views/report.cpp
    views/report.hpp
    views/signal_view.cpp
    views/signal_view.hpp

    # The components used by the views
    widgets/graph_view.cpp
    widgets/graph_view.hpp
    widgets/progress.cpp
    widgets/progress.hpp
    widgets/tree.cpp
    widgets/tree.hpp

    # Opens the controller
    controller/controller.cpp
    controller/controller.hpp
)

# The panel icon, as RV_LOGO_SVG in logo_svg_embed.h
rv_embed_header(
    ${CMAKE_SOURCE_DIR}/assets/logo.svg
    RV_LOGO_SVG
    ${RV_GENERATED_DIR}/logo_svg_embed.h
)

add_subdirectory(controller/qt)