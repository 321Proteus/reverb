target_sources(reverb PRIVATE
    clap.hpp
    descriptor.cpp
    descriptor.hpp
    exts.hpp
    exts.inc
    factory.cpp
    factory.hpp
    label.cpp
    label.hpp
    plugin.cpp
    plugin.hpp
    scan.cpp
)

target_sources(reverb-minihost PRIVATE
    host.cpp
    host_abi.hpp
)
