cmake_minimum_required(VERSION 3.20)

project(hlsdk_rewrite_abi_probe LANGUAGES CXX)

# This first probe intentionally targets the project's current Linux i386
# deployment. It does not build or replace the game server/client modules.
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR
        "The initial ABI probe must be configured for 32-bit pointers (-m32). "
        "This probe is pinned to the current Linux i386 game deployment.")
endif()

add_library(hlsdk_rewrite_abi_probe OBJECT
    abi/layout_probe.cpp
)

target_compile_features(hlsdk_rewrite_abi_probe PRIVATE cxx_std_17)

target_include_directories(hlsdk_rewrite_abi_probe PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

set_target_properties(hlsdk_rewrite_abi_probe PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_EXTENSIONS OFF
)
