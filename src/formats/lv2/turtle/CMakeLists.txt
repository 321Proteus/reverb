set(RV_TURTLE_SOURCES
    files.cpp
    files.hpp
    graph.cpp
    graph.hpp
    iri.cpp
    iri.hpp
    parser.cpp
    parser.hpp
    term.hpp
)
target_sources(reverb PRIVATE ${RV_TURTLE_SOURCES})
target_sources(reverb-minihost PRIVATE ${RV_TURTLE_SOURCES})
