target_sources(reverb PRIVATE
    classes.cpp
    factory.cpp
    factory.hpp
    finders.hpp
    iids.inc
    label.cpp
    scan.cpp
    vst3.hpp
)

rv_host_sources(host.cpp host_abi.hpp host_objects.cpp host_objects.hpp)
