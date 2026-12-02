target_sources(reverb PRIVATE
    classes.cpp
    factory.cpp
    factory.hpp
    finders.hpp
    iids.inc
    label.cpp
    scan.cpp
    types.h
    vst3.hpp
)

rv_embed_types(vst3)

target_sources(reverb-minihost PRIVATE
    host.cpp
    host_abi.hpp
    host_objects.cpp
    host_objects.hpp
    host_view.cpp
    host_view.hpp 
    host_message.cpp
    host_message.hpp
)
