target_sources(reverb PRIVATE
    classes.cpp
    classes.hpp
    classinfo/cid.cpp
    classinfo/cid.hpp
    classinfo/collector.hpp
    classinfo/discover.cpp
    classinfo/discover.hpp
    classinfo/layout.cpp
    classinfo/layout.hpp
    classinfo/link.cpp
    classinfo/link.hpp
    classinfo/lower.cpp
    classinfo/lower.hpp
    classinfo/model.hpp
    classinfo/writer.cpp
    classinfo/writer.hpp
    finders.hpp
    iids.cpp
    iids.hpp
    iids.inc
    label.cpp
    object.cpp
    object.hpp
    scan.cpp
    vst3.hpp
)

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