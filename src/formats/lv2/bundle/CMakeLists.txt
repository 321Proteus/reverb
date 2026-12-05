set(RV_LV2_BUNDLE_SOURCES
    manifest.cpp
    manifest.hpp
    model.hpp
    uris.hpp
)
target_sources(reverb PRIVATE ${RV_LV2_BUNDLE_SOURCES})
target_sources(reverb-minihost PRIVATE ${RV_LV2_BUNDLE_SOURCES})
