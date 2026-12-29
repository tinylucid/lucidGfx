find_package(Vulkan REQUIRED)
find_package(PkgConfig REQUIRED)


# volk (compiled directly from submodule; links only Vulkan::Headers + libdl)
set(VOLK_DIR "${CMAKE_SOURCE_DIR}/third_party/runtime/volk")
add_library(lucid_volk STATIC
    "${VOLK_DIR}/volk.c"
)
target_include_directories(lucid_volk SYSTEM PUBLIC "${VOLK_DIR}")
target_compile_definitions(lucid_volk PUBLIC
    VK_NO_PROTOTYPES
    VK_USE_PLATFORM_WAYLAND_KHR
)
target_link_libraries(lucid_volk PUBLIC
    Vulkan::Headers
    ${CMAKE_DL_LIBS}
)

# glm (header-only submodule)
set(GLM_DIR "${CMAKE_SOURCE_DIR}/third_party/runtime/glm")
add_library(lucid_glm INTERFACE)
target_include_directories(lucid_glm SYSTEM INTERFACE "${GLM_DIR}")
target_compile_definitions(lucid_glm INTERFACE
    GLM_FORCE_RADIANS
    GLM_FORCE_DEPTH_ZERO_TO_ONE
)

# lucidGfx runtime executable
add_executable(lucid_runtime
    src/main.cpp
    src/gfxShader.cpp
)

target_link_libraries(lucid_runtime PRIVATE
    lucid_shared
    lucid_volk
    lucid_glm
)

target_compile_definitions(lucid_runtime PRIVATE
    $<$<CONFIG:Debug>:LUCID_DEBUG=1>
    $<$<CONFIG:Release>:LUCID_RELEASE=1>
)

target_compile_options(lucid_runtime PRIVATE
    -fno-exceptions
    -fno-rtti
    -Wall
    -Wextra
    -Wpedantic
    -Wshadow
    -Wconversion
    -Wno-unused-parameter
    -Werror=return-type
    $<$<CONFIG:Debug>:-O0 -g3>
    $<$<CONFIG:Release>:-O3 -march=native -DNDEBUG>
)