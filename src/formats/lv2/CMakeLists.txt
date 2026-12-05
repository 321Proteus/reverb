target_sources(reverb PRIVATE
    lv2.hpp
    scan.cpp
)

add_subdirectory(turtle) # Turtle files, for REverb and the minihost
add_subdirectory(bundle) # what a bundle describes, for both too
add_subdirectory(label)  # labelling the binary, REverb only
add_subdirectory(host)   # hosting the plugin, the minihost only
