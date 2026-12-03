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


# Independent server-module entry-point smoke test. This target is loaded only
# by the local test host; it is never installed into a game directory.
add_library(hlsdk_rewrite_server_abi_probe MODULE
    abi/server_entrypoints.cpp
)
target_compile_features(hlsdk_rewrite_server_abi_probe PRIVATE cxx_std_17)
target_include_directories(hlsdk_rewrite_server_abi_probe PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
set_target_properties(hlsdk_rewrite_server_abi_probe PROPERTIES
    PREFIX ""
    OUTPUT_NAME "hlsdk_server_abi_probe"
    CXX_EXTENSIONS OFF
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

add_executable(hlsdk_rewrite_loader_smoke_test
    abi/loader_smoke_test.cpp
)
target_compile_features(hlsdk_rewrite_loader_smoke_test PRIVATE cxx_std_17)
target_include_directories(hlsdk_rewrite_loader_smoke_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
target_link_libraries(hlsdk_rewrite_loader_smoke_test PRIVATE ${CMAKE_DL_LIBS})

add_library(hlsdk_rewrite_shared_data_probe OBJECT
    abi/shared_data_layout_probe.cpp
)
target_compile_features(hlsdk_rewrite_shared_data_probe PRIVATE cxx_std_17)
target_include_directories(hlsdk_rewrite_shared_data_probe PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
set_target_properties(hlsdk_rewrite_shared_data_probe PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_EXTENSIONS OFF
)

add_executable(hlsdk_rewrite_shared_data_test
    abi/shared_data_layout_test.cpp
)
target_compile_features(hlsdk_rewrite_shared_data_test PRIVATE cxx_std_17)
target_include_directories(hlsdk_rewrite_shared_data_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
set_target_properties(hlsdk_rewrite_shared_data_test PROPERTIES
    CXX_EXTENSIONS OFF
)

include(CTest)
if(BUILD_TESTING)
    add_test(
        NAME hlsdk_rewrite_server_module_entrypoints
        COMMAND hlsdk_rewrite_loader_smoke_test
                $<TARGET_FILE:hlsdk_rewrite_server_abi_probe>
    )
endif()


# Narrow typed engine-service wrapper and synthetic-dispatch test.
add_executable(hlsdk_rewrite_engine_api_test
    abi/engine_api_test.cpp
)
target_compile_features(hlsdk_rewrite_engine_api_test PRIVATE cxx_std_17)
target_include_directories(hlsdk_rewrite_engine_api_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
set_target_properties(hlsdk_rewrite_engine_api_test PROPERTIES
    CXX_EXTENSIONS OFF
)

if(BUILD_TESTING)
    add_test(
        NAME hlsdk_rewrite_engine_api_dispatch
        COMMAND hlsdk_rewrite_engine_api_test
    )
    add_test(
        NAME hlsdk_rewrite_shared_data_layout
        COMMAND hlsdk_rewrite_shared_data_test
    )
endif()


# Engine-owned entity lifecycle service bridge and fake-engine dispatch tests.
add_executable(hlsdk_rewrite_entity_lifecycle_test
    abi/entity_lifecycle_test.cpp
)
target_compile_features(hlsdk_rewrite_entity_lifecycle_test PRIVATE cxx_std_17)
target_include_directories(hlsdk_rewrite_entity_lifecycle_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
set_target_properties(hlsdk_rewrite_entity_lifecycle_test PROPERTIES
    CXX_EXTENSIONS OFF
)

if(BUILD_TESTING)
    add_test(
        NAME hlsdk_rewrite_entity_lifecycle
        COMMAND hlsdk_rewrite_entity_lifecycle_test
    )
endif()


# Fixed-capacity private-object destructor registry. This test never allocates
# or releases the engine-owned private-data block itself.
add_executable(hlsdk_rewrite_private_object_registry_test
    abi/private_object_registry_test.cpp
)
target_compile_features(hlsdk_rewrite_private_object_registry_test PRIVATE cxx_std_17)
target_include_directories(hlsdk_rewrite_private_object_registry_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
set_target_properties(hlsdk_rewrite_private_object_registry_test PROPERTIES
    CXX_EXTENSIONS OFF
)

if(BUILD_TESTING)
    add_test(
        NAME hlsdk_rewrite_private_object_registry
        COMMAND hlsdk_rewrite_private_object_registry_test
    )
endif()


# Typed C++ entity-root construction in engine-owned private data.
add_executable(hlsdk_rewrite_entity_object_factory_test
    abi/entity_object_factory_test.cpp
)
target_compile_features(hlsdk_rewrite_entity_object_factory_test PRIVATE cxx_std_17)
target_include_directories(hlsdk_rewrite_entity_object_factory_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
set_target_properties(hlsdk_rewrite_entity_object_factory_test PROPERTIES
    CXX_EXTENSIONS OFF
)

if(BUILD_TESTING)
    add_test(
        NAME hlsdk_rewrite_entity_object_factory
        COMMAND hlsdk_rewrite_entity_object_factory_test
    )
endif()


# Fixed-capacity classname registry and construct/spawn dispatch tests.
add_executable(hlsdk_rewrite_entity_class_registry_test
    abi/entity_class_registry_test.cpp
)
target_compile_features(hlsdk_rewrite_entity_class_registry_test PRIVATE cxx_std_17)
target_include_directories(hlsdk_rewrite_entity_class_registry_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
set_target_properties(hlsdk_rewrite_entity_class_registry_test PROPERTIES
    CXX_EXTENSIONS OFF
)

if(BUILD_TESTING)
    add_test(
        NAME hlsdk_rewrite_entity_class_registry
        COMMAND hlsdk_rewrite_entity_class_registry_test
    )
endif()

# End-to-end classname dispatch backed by engine-owned private-data objects.
add_executable(hlsdk_rewrite_entity_factory_dispatch_test
    abi/entity_factory_dispatch_test.cpp
)
target_compile_features(hlsdk_rewrite_entity_factory_dispatch_test PRIVATE cxx_std_17)
target_include_directories(hlsdk_rewrite_entity_factory_dispatch_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
set_target_properties(hlsdk_rewrite_entity_factory_dispatch_test PROPERTIES
    CXX_EXTENSIONS OFF
)

if(BUILD_TESTING)
    add_test(
        NAME hlsdk_rewrite_entity_factory_dispatch
        COMMAND hlsdk_rewrite_entity_factory_dispatch_test
    )
endif()

# Module-owned entity runtime composition root and lifecycle integration test.
add_executable(hlsdk_rewrite_entity_runtime_test
    abi/entity_runtime_test.cpp
)
target_compile_features(hlsdk_rewrite_entity_runtime_test PRIVATE cxx_std_17)
target_include_directories(hlsdk_rewrite_entity_runtime_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
set_target_properties(hlsdk_rewrite_entity_runtime_test PROPERTIES
    CXX_EXTENSIONS OFF
)

if(BUILD_TESTING)
    add_test(
        NAME hlsdk_rewrite_entity_runtime
        COMMAND hlsdk_rewrite_entity_runtime_test
    )
endif()


# Bounded, allocation-free map KeyValue collection and dispatch tests.
add_executable(hlsdk_rewrite_entity_keyvalue_store_test
    abi/entity_keyvalue_store_test.cpp
)
target_compile_features(hlsdk_rewrite_entity_keyvalue_store_test PRIVATE cxx_std_17)
target_include_directories(hlsdk_rewrite_entity_keyvalue_store_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
set_target_properties(hlsdk_rewrite_entity_keyvalue_store_test PROPERTIES
    CXX_EXTENSIONS OFF
)

if(BUILD_TESTING)
    add_test(
        NAME hlsdk_rewrite_entity_keyvalue_store
        COMMAND hlsdk_rewrite_entity_keyvalue_store_test
    )
endif()

# Typed, class-schema-driven map property access and validation tests.
add_executable(hlsdk_rewrite_entity_properties_test
    abi/entity_properties_test.cpp
)
target_compile_features(hlsdk_rewrite_entity_properties_test PRIVATE cxx_std_17)
target_include_directories(hlsdk_rewrite_entity_properties_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
set_target_properties(hlsdk_rewrite_entity_properties_test PROPERTIES
    CXX_EXTENSIONS OFF
)

if(BUILD_TESTING)
    add_test(
        NAME hlsdk_rewrite_entity_properties
        COMMAND hlsdk_rewrite_entity_properties_test
    )
endif()

# Think, Use, Touch and Blocked event dispatch with synchronous-removal safety.
add_executable(hlsdk_rewrite_entity_event_dispatch_test
    abi/entity_event_dispatch_test.cpp
)
target_compile_features(hlsdk_rewrite_entity_event_dispatch_test PRIVATE cxx_std_17)
target_include_directories(hlsdk_rewrite_entity_event_dispatch_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
set_target_properties(hlsdk_rewrite_entity_event_dispatch_test PROPERTIES
    CXX_EXTENSIONS OFF
)

if(BUILD_TESTING)
    add_test(
        NAME hlsdk_rewrite_entity_event_dispatch
        COMMAND hlsdk_rewrite_entity_event_dispatch_test
    )
endif()


# Bounded targetname/killtarget relationships and removal-safe target dispatch.
add_executable(hlsdk_rewrite_entity_targets_test
    abi/entity_targets_test.cpp
)
target_compile_features(hlsdk_rewrite_entity_targets_test PRIVATE cxx_std_17)
target_include_directories(hlsdk_rewrite_entity_targets_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
set_target_properties(hlsdk_rewrite_entity_targets_test PROPERTIES
    CXX_EXTENSIONS OFF
)

if(BUILD_TESTING)
    add_test(
        NAME hlsdk_rewrite_entity_targets
        COMMAND hlsdk_rewrite_entity_targets_test
    )
endif()
