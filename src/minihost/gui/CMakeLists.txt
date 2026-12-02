target_sources(reverb-minihost PRIVATE
    editor.cpp
    editor.hpp
    gui.hpp
    loop.cpp
    loop.hpp
)

# Per-OS window implementation
if (WIN32)
    target_sources(reverb-minihost PRIVATE window_win.cpp)
    target_link_libraries(reverb-minihost PRIVATE user32 gdi32)
elseif (APPLE)
    target_sources(reverb-minihost PRIVATE window_mac.mm)
    target_link_libraries(reverb-minihost PRIVATE "-framework Cocoa")
else()
    target_sources(reverb-minihost PRIVATE window_x11.cpp)
    # libX11 is loaded at runtime
endif()
