target_sources(reverb PRIVATE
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
    scan.cpp
    uris.hpp
)

add_subdirectory(turtle)
