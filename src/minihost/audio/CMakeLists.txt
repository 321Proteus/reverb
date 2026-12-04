target_sources(reverb-minihost PRIVATE
    audio.hpp
    clip.cpp
    clip.hpp
    clock.cpp
    stream.cpp
    wav.cpp
)

# Per-OS audio device
if (WIN32)
    target_sources(reverb-minihost PRIVATE device_win.cpp)
    target_link_libraries(reverb-minihost PRIVATE ole32)
elseif (APPLE)
    target_sources(reverb-minihost PRIVATE device_mac.cpp)
    target_link_libraries(reverb-minihost PRIVATE
        "-framework AudioToolbox"
        "-framework CoreAudio"
    )
else()
    # libasound is loaded at run time (targets without it use the clock
    target_sources(reverb-minihost PRIVATE device_alsa.cpp)
endif()
