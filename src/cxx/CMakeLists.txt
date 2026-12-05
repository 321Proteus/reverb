target_sources(reverb PRIVATE
    reconstruct.cpp
    reconstruct.hpp
    vtable.hpp
)

add_subdirectory(rtti)
add_subdirectory(vtable)
add_subdirectory(objects)
