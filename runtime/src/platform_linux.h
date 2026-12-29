#pragma once

#include "runtime/src/platform.h"
#include "shared/baseTypes.h"

#include <glm/vec2.hpp>


struct wl_display;
struct wl_registry;
struct wl_compositor;
struct wl_seat;
struct wl_keyboard;
struct wl_pointer;
struct wl_surface;
struct xdg_wm_base;
struct xdg_surface;
struct xdg_toplevel;
struct zxdg_decoration_manager_v1;
struct zxdg_toplevel_decoration_v1;
struct xkb_context;
struct xkb_keymap;
struct xkb_state;

struct PlatformWindow
{
    DISALLOW_COPY_AND_MOVE(PlatformWindow);

    PlatformWindow() = default;

    wl_display *pDisplay = nullptr;
    wl_registry *pRegistry = nullptr;
    wl_compositor *pCompositor = nullptr;
    xdg_wm_base *pXdgWmBase = nullptr;
    wl_seat *pSeat = nullptr;
    wl_keyboard *pKeyboard = nullptr;
    wl_pointer *pPointer = nullptr;
    wl_surface *pSurface = nullptr;
    xdg_surface *pXdgSurface = nullptr;
    xdg_toplevel *pXdgToplevel = nullptr;
    zxdg_decoration_manager_v1 *pDecorationManager = nullptr;
    zxdg_toplevel_decoration_v1 *pToplevelDecoration = nullptr;

    xkb_context *pXkbContext = nullptr;
    xkb_keymap *pXkbKeymap = nullptr;
    xkb_state *pXkbState = nullptr;

    glm::uvec2 extent{ 0u, 0u };
    glm::uvec2 logicalExtent{ 0u, 0u };
    glm::uvec2 pendingLogicalExtent{ 0u, 0u };
    u32 bufferScale = 1u;
    bool hasCompositorSize = false;
    bool hasPendingSize = false;
    bool isConfigured = false;
    bool shouldClose = false;

    PlatformInputState input{};
};

struct PlatformDirWatch
{
    DISALLOW_COPY_AND_MOVE(PlatformDirWatch);

    PlatformDirWatch() = default;

    i32 hInotify = -1;
    u32 eventOffsetBytes = 0u;
    u32 eventSizeBytes = 0u;
    alignas(8) u8 eventBytes[4096]{};
};
