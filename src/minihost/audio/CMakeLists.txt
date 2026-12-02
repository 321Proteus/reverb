target_sources(reverb-minihost PRIVATE
    audio.hpp
    clock.cpp
    stream.cpp
)

# TODO: Per-OS audio device
target_sources(reverb-minihost PRIVATE device_none.cpp)
