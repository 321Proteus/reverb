target_sources(reverb PRIVATE
    fn_table.cpp
    fn_table.hpp
    format.hpp
    registry.cpp
)

add_subdirectory(vst2)
add_subdirectory(vst3)
add_subdirectory(clap)
add_subdirectory(lv2)

target_sources(reverb-minihost PRIVATE
host.hpp
host_registry.cpp
)
