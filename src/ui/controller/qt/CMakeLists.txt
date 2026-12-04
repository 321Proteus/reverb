find_package(Qt6 QUIET COMPONENTS Core Gui Widgets)

if (NOT Qt6_FOUND)
    message(STATUS "reverb-qt: Qt6 headers not found (set Qt6_DIR); the "
        "controller is skipped")
    return()
endif()

message(STATUS "reverb-qt: Qt ${Qt6_VERSION} headers from ${Qt6_DIR}")

add_library(reverb-qt SHARED
    rv_qt.h
    controller.cpp
    components.hpp
)

set_target_properties(reverb-qt PROPERTIES
    PREFIX ""
    OUTPUT_NAME reverb-qt

    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    POSITION_INDEPENDENT_CODE ON

    # Next to the plugin
    LIBRARY_OUTPUT_DIRECTORY $<TARGET_FILE_DIR:reverb>
    RUNTIME_OUTPUT_DIRECTORY $<TARGET_FILE_DIR:reverb>
)

if (APPLE)
    set_target_properties(reverb-qt PROPERTIES SUFFIX ".dylib")
endif()

# Qt headers and defititions
foreach (QT_LIB IN ITEMS Core Gui Widgets)
    target_include_directories(reverb-qt SYSTEM PRIVATE
        $<TARGET_PROPERTY:Qt6::${QT_LIB},INTERFACE_INCLUDE_DIRECTORIES>)
    target_compile_definitions(reverb-qt PRIVATE
        $<TARGET_PROPERTY:Qt6::${QT_LIB},INTERFACE_COMPILE_DEFINITIONS>)
endforeach()

target_compile_definitions(reverb-qt PRIVATE QT_NAMESPACE=QT)

if (APPLE)
    target_link_options(reverb-qt PRIVATE -undefined dynamic_lookup)
elseif (WIN32)
    set(RV_QT_LIBS "" CACHE PATH
        "IDA's Qt import libraries (Qt6Core.lib...), default: the SDK's")
    if (NOT RV_QT_LIBS)
        if (CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64|arm64|aarch64")
            set(RV_QT_LIBS ${IDASDK}/lib/arm64_win_qt)
        else()
            set(RV_QT_LIBS ${IDASDK}/lib/x64_win_qt)
        endif()
    endif()
    if (NOT EXISTS ${RV_QT_LIBS}/Qt6Core.lib)
        message(FATAL_ERROR "No Qt import libraries in ${RV_QT_LIBS} (the "
            "9.4.0 SDK has none). Pass -DRV_QT_LIBS= the lib/x64_win_qt "
            "directory of the v9.4.0-sdk.1 SDK, or leave "
            "Qt6_DIR unset to build without the controller.")
    endif()

    target_link_libraries(reverb-qt PRIVATE
        ${RV_QT_LIBS}/Qt6Core.lib
        ${RV_QT_LIBS}/Qt6Gui.lib
        ${RV_QT_LIBS}/Qt6Widgets.lib
    )
    target_compile_options(reverb-qt PRIVATE /Zc:__cplusplus /permissive-)
endif()
