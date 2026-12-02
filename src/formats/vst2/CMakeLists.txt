target_sources(reverb PRIVATE
    aeffect.cpp
    aeffect.hpp
    entry.cpp
    opcode.cpp
    opcode.hpp
    scan.cpp
    vst2.hpp
)

target_sources(reverb-minihost PRIVATE
    host.cpp
    host_abi.hpp
)