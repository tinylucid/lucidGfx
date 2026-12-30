# slangc (submodule), run by shadercook as a separate process. All presets share one build outside their own build
# directory: Slang takes minutes to compile and is always built as Release, even for debug presets.
include(ExternalProject)
find_package(Git REQUIRED)

set(SLANG_SOURCE_DIR "${CMAKE_SOURCE_DIR}/third_party/kitchen/slang")
set(SLANG_BUILD_DIR "${CMAKE_SOURCE_DIR}/build/slang")
set(SLANGC_EXECUTABLE "${SLANG_BUILD_DIR}/Release/bin/slangc")

if(NOT EXISTS "${SLANG_SOURCE_DIR}/external/spirv-tools/CMakeLists.txt")
    message(FATAL_ERROR
        "The Slang submodule is missing or incomplete. Run: git submodule update --init --recursive")
endif()

execute_process(
    COMMAND "${GIT_EXECUTABLE}" -C "${SLANG_SOURCE_DIR}" rev-parse --absolute-git-dir
    OUTPUT_VARIABLE SLANG_GIT_DIR
    OUTPUT_STRIP_TRAILING_WHITESPACE
    COMMAND_ERROR_IS_FATAL ANY
)

# slang-glslang is loaded at run time and contains the SPIR-V optimizer and validator.
ExternalProject_Add(slangc_external
    SOURCE_DIR "${SLANG_SOURCE_DIR}"
    BINARY_DIR "${SLANG_BUILD_DIR}"
    CMAKE_ARGS
        -DCMAKE_BUILD_TYPE=Release
        "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}"
        "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
        "-DCMAKE_INSTALL_PREFIX=${SLANG_BUILD_DIR}/install"
        -DSLANG_SLANG_LLVM_FLAVOR=DISABLE
        -DSLANG_ENABLE_DXIL=OFF
        -DSLANG_ENABLE_EXAMPLES=OFF
        -DSLANG_ENABLE_GFX=OFF
        -DSLANG_ENABLE_RELEASE_DEBUG_INFO=OFF
        -DSLANG_ENABLE_REPLAYER=OFF
        -DSLANG_ENABLE_SLANGD=OFF
        -DSLANG_ENABLE_SLANGI=OFF
        -DSLANG_ENABLE_SLANG_RHI=OFF
        -DSLANG_ENABLE_SPLIT_DEBUG_INFO=OFF
        -DSLANG_ENABLE_TESTS=OFF
    BUILD_COMMAND "${CMAKE_COMMAND}" --build "${SLANG_BUILD_DIR}" --target slangc slang-glslang
    INSTALL_COMMAND ""
    BUILD_BYPRODUCTS "${SLANGC_EXECUTABLE}"
    USES_TERMINAL_CONFIGURE TRUE
    USES_TERMINAL_BUILD TRUE
)

# ExternalProject does not notice source changes, so rebuild whenever another Slang commit is checked out.
ExternalProject_Add_Step(slangc_external checkRevision
    DEPENDS "${SLANG_GIT_DIR}/HEAD"
    DEPENDERS configure
)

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
add_dependencies(shadercook slangc_external)
target_compile_definitions(shadercook PRIVATE
    LUCID_DEFAULT_SLANGC="${SLANGC_EXECUTABLE}"
)
target_compile_options(shadercook PRIVATE -Wall -Wextra)

# cgltf (header-only submodule)
add_library(lucid_cgltf INTERFACE)
target_include_directories(lucid_cgltf SYSTEM INTERFACE
    "${CMAKE_SOURCE_DIR}/third_party/kitchen/cgltf"
)

# CLI: .obj + meshoptimizer -> .meshbin, .gltf + meshoptimizer -> .pak
add_executable(meshcook
    meshcook/main.cpp
    meshcook/gltfImport.cpp
    meshcook/meshBlob.cpp
    meshcook/meshletBuild.cpp
    meshcook/objImport.cpp
    meshcook/pakBuild.cpp
)
target_link_libraries(meshcook PRIVATE
    lucid_shared
    lucid_kitchen_common
    meshoptimizer
    lucid_fast_obj
    lucid_cgltf
)
# clusterlod.h is a header-only library that ships with meshoptimizer's demo.
target_include_directories(meshcook SYSTEM PRIVATE
    "${CMAKE_SOURCE_DIR}/third_party/kitchen/meshoptimizer/demo"
)
target_compile_options(meshcook PRIVATE -Wall -Wextra)

# CLI: textures of a .gltf -> .texpak
add_executable(texcook
    texcook/main.cpp
    texcook/ddsImport.cpp
)
target_link_libraries(texcook PRIVATE
    lucid_shared
    lucid_kitchen_common
    lucid_cgltf
)
target_compile_options(texcook PRIVATE -Wall -Wextra)

# Phase 2 targets slot in here:
#   - pakcook   (stitches per-asset blobs -> 4KB-aligned .pak)
#   - dashboard (ImGui + inotify runner invoking the CLIs above)
