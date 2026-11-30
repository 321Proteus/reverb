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

rv_host_sources(host.cpp host_abi.hpp)
