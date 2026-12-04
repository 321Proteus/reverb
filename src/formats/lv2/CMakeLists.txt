target_sources(reverb PRIVATE
    bundle.cpp
    bundle.hpp
    descriptor.cpp
    descriptor.hpp
    extensions.cpp
    extensions.hpp
    features.cpp
    features.hpp
    handles.cpp
    handles.hpp
    instance.cpp
    instance.hpp
    lv2.hpp
    ports.cpp
    ports.hpp
    scan.cpp
    uris.hpp
)

add_subdirectory(turtle)
