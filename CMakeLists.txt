cmake_minimum_required(VERSION 3.22)
project(OnePressGather LANGUAGES CXX)

find_package(CabbirdSDK 1 CONFIG REQUIRED)
# Cabbird v1.5+ manual mapping requires the dynamic MSVC runtime (/MD).
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL$<$<CONFIG:Debug>:Debug>")
if(MSVC)
    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/utf-8>)
endif()

set(plugin_manifest "${CMAKE_CURRENT_SOURCE_DIR}/plugins/OnePressGather/manifest.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${plugin_manifest}")
file(READ "${plugin_manifest}" plugin_manifest_json)
foreach(field IN ITEMS id name author version)
    string(JSON PLUGIN_${field} GET "${plugin_manifest_json}" ${field})
    string(REPLACE "\\" "\\\\" PLUGIN_${field} "${PLUGIN_${field}}")
    string(REPLACE "\"" "\\\"" PLUGIN_${field} "${PLUGIN_${field}}")
endforeach()
configure_file(cmake/plugin_metadata.hpp.in generated/plugin_metadata.hpp @ONLY)

cabbird_add_plugin(OnePressGather
    SOURCES
        plugins/OnePressGather/plugin.cpp
    MANIFEST "${plugin_manifest}"
    PACKAGE_NAME OnePressGather
    OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/packages/OnePressGather")
target_compile_features(OnePressGather PRIVATE cxx_std_20)
target_include_directories(OnePressGather PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}/generated"
    "${CMAKE_CURRENT_SOURCE_DIR}/plugins/OnePressGather")
