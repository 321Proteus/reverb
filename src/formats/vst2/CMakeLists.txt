target_sources(reverb PRIVATE
    aeffect.cpp
    aeffect.hpp
    entry.cpp
    opcode.cpp
    opcode.hpp
    scan.cpp
    vst2.hpp
)

rv_host_sources(host.cpp host_abi.hpp)
