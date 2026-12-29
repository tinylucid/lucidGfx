cmake_minimum_required(VERSION 3.25)

project(lucidGfx
    VERSION 0.1.0
    LANGUAGES C CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

option(BUILD_KITCHEN "Build offline asset cookers in kitchen/" ON)

# Header-only ABI shared by runtime, kitchen, and Slang shaders.
# Root include path enables repo-relative includes (e.g. "shared/baseTypes.h").
add_library(lucid_shared INTERFACE)
target_include_directories(lucid_shared INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(lucid_shared INTERFACE cxx_std_20)

add_subdirectory(runtime)

if(BUILD_KITCHEN)
    add_subdirectory(kitchen)
endif()