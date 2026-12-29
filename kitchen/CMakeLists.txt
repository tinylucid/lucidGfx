# Locate prebuilt slangc (system PATH or VULKAN_SDK)
find_program(SLANGC_EXECUTABLE
    NAMES slangc
    HINTS
        "$ENV{VULKAN_SDK}/bin"
        "$ENV{SLANG_ROOT}/bin"
)

if(NOT SLANGC_EXECUTABLE)
    message(WARNING "slangc not found in PATH, VULKAN_SDK, or SLANG_ROOT. shadercook will require --slangc at runtime.")
endif()

# meshoptimizer (submodule)
set(MESHOPT_BUILD_DEMO OFF CACHE BOOL "" FORCE)
set(MESHOPT_BUILD_GLTFPACK OFF CACHE BOOL "" FORCE)
set(MESHOPT_BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory(
    "${CMAKE_SOURCE_DIR}/third_party/kitchen/meshoptimizer"
    "${CMAKE_BINARY_DIR}/third_party/meshoptimizer"
    EXCLUDE_FROM_ALL
)

# fast_obj (header-only submodule)
add_library(lucid_fast_obj INTERFACE)
target_include_directories(lucid_fast_obj SYSTEM INTERFACE
    "${CMAKE_SOURCE_DIR}/third_party/kitchen/fast_obj"
)

# Shared kitchen utilities (atomic binary writer, depfile emitter, hashing)
add_library(lucid_kitchen_common STATIC
    common/kitchenIo.cpp
)
target_include_directories(lucid_kitchen_common PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(lucid_kitchen_common PUBLIC lucid_shared)
target_compile_options(lucid_kitchen_common PRIVATE -Wall -Wextra)

# Phase 1 CLI: Slang -> .shdr (header + SPIR-V)
add_executable(shadercook
    shadercook/main.cpp
    shadercook/shaderBatch.cpp
    shadercook/shaderCompile.cpp
    shadercook/shaderWatch.cpp
)
find_package(Threads REQUIRED)
target_link_libraries(shadercook PRIVATE
    lucid_shared
    lucid_kitchen_common
    Threads::Threads
)
if(SLANGC_EXECUTABLE)
    target_compile_definitions(shadercook PRIVATE
        LUCID_DEFAULT_SLANGC="${SLANGC_EXECUTABLE}"
    )
endif()
target_compile_options(shadercook PRIVATE -Wall -Wextra)

# Phase 1 CLI: .obj + meshoptimizer -> .meshbin
add_executable(meshcook
    meshcook/main.cpp
    meshcook/meshletBuild.cpp
    meshcook/objImport.cpp
)
target_link_libraries(meshcook PRIVATE
    lucid_shared
    lucid_kitchen_common
    meshoptimizer
    lucid_fast_obj
)
target_compile_options(meshcook PRIVATE -Wall -Wextra)

# Phase 2 targets slot in here:
#   - texcook   (bc7enc_rdo + stb_image -> BC7/BC5/BC4 mip blobs)
#   - pakcook   (stitches per-asset blobs -> 4KB-aligned .pak)
#   - dashboard (ImGui + inotify runner invoking the CLIs above)