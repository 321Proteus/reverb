target_sources(reverb-minihost PRIVATE
    audio.hpp
    clock.cpp
    stream.cpp
)

# Per-OS audio device
if (APPLE)
    target_sources(reverb-minihost PRIVATE device_mac.cpp)
    target_link_libraries(reverb-minihost PRIVATE
        "-framework AudioToolbox"
        "-framework CoreAudio"
    )
else()
    # TODO: Windows and Linux
    target_sources(reverb-minihost PRIVATE device_none.cpp)
endif()
