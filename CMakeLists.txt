cmake_minimum_required(VERSION 3.25)

if (NOT DEFINED IDASDK AND DEFINED ENV{IDASDK})
    set(IDASDK "$ENV{IDASDK}")
endif()
 
if (NOT DEFINED IDASDK)
    message(SEND_ERROR "IDASDK is not set (pass -DIDASDK=... or set the \
        environment variable). Please point it at your IDA SDK root directory.")
elseif (EXISTS "${IDASDK}/cmake/idasdk_init.cmake")
    # IDA SDK 9.4+ ships its own CMake layout
    include("${IDASDK}/cmake/idasdk_init.cmake")
elseif (EXISTS "${IDASDK}/ida-cmake/bootstrap.cmake")
    # Older SDKs: github.com/allthingsida/ida-cmake cloned into the SDK root
    include("${IDASDK}/ida-cmake/bootstrap.cmake")
else()
    message(SEND_ERROR "No CMake layout found in ${IDASDK}: expected \
        cmake/idasdk_init.cmake (SDK 9.4+) or ida-cmake/bootstrap.cmake.")
endif()

project(reverb CXX)

find_package(idasdk REQUIRED)

list(APPEND CMAKE_MODULE_PATH ${CMAKE_SOURCE_DIR}/cmake)
include(reverb)

# The plugin is a single target; each src/ subdirectory adds its own sources
ida_add_plugin(reverb SOURCES ${CMAKE_SOURCE_DIR}/src/main.cpp)
target_include_directories(reverb PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${RV_GENERATED_DIR}
)

set_target_properties(reverb PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
)

# A folder of its own in plugins/, as an hcli install makes it: the plugin,
# the minihost and the Qt module, with the ida-plugin.json IDA loads it by.
# $<1:...> keeps multi-config generators from adding a Release/ level.
get_target_property(RV_PLUGINS_DIR reverb LIBRARY_OUTPUT_DIRECTORY)
set_target_properties(reverb PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY $<1:${RV_PLUGINS_DIR}/reverb>
    RUNTIME_OUTPUT_DIRECTORY $<1:${RV_PLUGINS_DIR}/reverb>
)
add_custom_command(TARGET reverb POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${CMAKE_SOURCE_DIR}/ida-plugin.json $<TARGET_FILE_DIR:reverb>
    VERBATIM
)

option(RV_BUILD_MINIHOST "Build reverb-minihost" ON)
if (RV_BUILD_MINIHOST)
    add_subdirectory(src/minihost)
endif()

add_subdirectory(src)

rv_enable_warnings(reverb)

if (UNIX AND NOT APPLE)
    target_link_options(reverb PRIVATE -Wl,--no-undefined)
endif()
