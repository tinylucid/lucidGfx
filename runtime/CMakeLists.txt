find_package(Vulkan REQUIRED)
find_package(PkgConfig REQUIRED)

pkg_check_modules(WAYLAND_CLIENT REQUIRED IMPORTED_TARGET wayland-client)
pkg_check_modules(WAYLAND_PROTOCOLS REQUIRED wayland-protocols)
pkg_check_modules(XKBCOMMON REQUIRED IMPORTED_TARGET xkbcommon)

find_program(WAYLAND_SCANNER_EXECUTABLE NAMES wayland-scanner REQUIRED)
pkg_get_variable(WAYLAND_PROTOCOLS_DATADIR wayland-protocols pkgdatadir)

set(XDG_SHELL_XML "${WAYLAND_PROTOCOLS_DATADIR}/stable/xdg-shell/xdg-shell.xml")
set(XDG_SHELL_HEADER "${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-client-protocol.h")
set(XDG_SHELL_SOURCE "${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-client-protocol.c")

set(XDG_DECOR_XML "${WAYLAND_PROTOCOLS_DATADIR}/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml")
set(XDG_DECOR_HEADER "${CMAKE_CURRENT_BINARY_DIR}/xdg-decoration-unstable-v1-client-protocol.h")
set(XDG_DECOR_SOURCE "${CMAKE_CURRENT_BINARY_DIR}/xdg-decoration-unstable-v1-client-protocol.c")

add_custom_command(
    OUTPUT "${XDG_SHELL_HEADER}" "${XDG_SHELL_SOURCE}"
    COMMAND "${WAYLAND_SCANNER_EXECUTABLE}" client-header "${XDG_SHELL_XML}" "${XDG_SHELL_HEADER}"
    COMMAND "${WAYLAND_SCANNER_EXECUTABLE}" private-code "${XDG_SHELL_XML}" "${XDG_SHELL_SOURCE}"
    DEPENDS "${XDG_SHELL_XML}"
    COMMENT "Generating xdg-shell Wayland protocol"
    VERBATIM
)

add_custom_command(
    OUTPUT "${XDG_DECOR_HEADER}" "${XDG_DECOR_SOURCE}"
    COMMAND "${WAYLAND_SCANNER_EXECUTABLE}" client-header "${XDG_DECOR_XML}" "${XDG_DECOR_HEADER}"
    COMMAND "${WAYLAND_SCANNER_EXECUTABLE}" private-code "${XDG_DECOR_XML}" "${XDG_DECOR_SOURCE}"
    DEPENDS "${XDG_DECOR_XML}"
    COMMENT "Generating xdg-decoration Wayland protocol"
    VERBATIM
)

add_library(lucid_xdg_shell STATIC
    "${XDG_SHELL_SOURCE}"
    "${XDG_SHELL_HEADER}"
    "${XDG_DECOR_SOURCE}"
    "${XDG_DECOR_HEADER}"
)
target_include_directories(lucid_xdg_shell PUBLIC "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(lucid_xdg_shell PUBLIC PkgConfig::WAYLAND_CLIENT)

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

# Dear ImGui (submodule), core library only: debugUi draws it through gfx. Always optimized, so that the UI does not
# distort the CPU times it shows in debug builds.
set(IMGUI_DIR "${CMAKE_SOURCE_DIR}/third_party/runtime/imgui")
add_library(lucid_imgui STATIC
    "${IMGUI_DIR}/imgui.cpp"
    "${IMGUI_DIR}/imgui_draw.cpp"
    "${IMGUI_DIR}/imgui_tables.cpp"
    "${IMGUI_DIR}/imgui_widgets.cpp"
)
target_include_directories(lucid_imgui SYSTEM PUBLIC "${IMGUI_DIR}")
target_compile_definitions(lucid_imgui PUBLIC IMGUI_USER_CONFIG="runtime/src/imguiConfig.h")
target_compile_options(lucid_imgui PRIVATE -fno-exceptions -fno-rtti -O2)
target_link_libraries(lucid_imgui PUBLIC lucid_shared)

# Inter, embedded as a compressed array so that the UI needs no font file at run time.
set(INTER_TTF "${CMAKE_SOURCE_DIR}/third_party/runtime/inter/Inter-Regular.ttf")
set(INTER_HEADER_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(INTER_HEADER "${INTER_HEADER_DIR}/interFont.h")
add_executable(lucid_font_embed "${IMGUI_DIR}/misc/fonts/binary_to_compressed_c.cpp")
add_custom_command(
    OUTPUT "${INTER_HEADER}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${INTER_HEADER_DIR}"
    COMMAND lucid_font_embed -u32 "${INTER_TTF}" InterFont > "${INTER_HEADER}"
    DEPENDS lucid_font_embed "${INTER_TTF}"
    COMMENT "Embedding the Inter font"
    VERBATIM
)

# lucidGfx runtime executable
add_executable(lucid_runtime
    src/main.cpp
    src/arena.cpp
    src/platform_linux.cpp
    src/gfx.cpp
    src/debugUi.cpp
    src/framePass.cpp
    src/meshPass.cpp
    src/orbitCamera.cpp
    src/shadowPass.cpp
    src/ambientOcclusion.cpp
    src/shadowProbe.cpp
    src/shadowUi.cpp
    src/stringUtil.cpp
    src/sunShadow.cpp
    src/texturePak.cpp
    src/uiWidgets.cpp
    "${INTER_HEADER}"
)
target_include_directories(lucid_runtime SYSTEM PRIVATE "${INTER_HEADER_DIR}")

target_link_libraries(lucid_runtime PRIVATE
    lucid_shared
    lucid_volk
    lucid_glm
    lucid_imgui
    lucid_xdg_shell
    PkgConfig::WAYLAND_CLIENT
    PkgConfig::XKBCOMMON
)

target_compile_definitions(lucid_runtime PRIVATE
    $<$<CONFIG:Debug>:LUCID_DEBUG=1>
    $<$<CONFIG:Release>:LUCID_RELEASE=1>
    LUCID_SHADER_DIR="${CMAKE_SOURCE_DIR}/cooked/shaders"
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
