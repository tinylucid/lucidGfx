#pragma once

#include "shared/baseTypes.h"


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

    wl_display *m_pDisplay = nullptr;
    wl_registry *m_pRegistry = nullptr;
    wl_compositor *m_pCompositor = nullptr;
    xdg_wm_base *m_pXdgWmBase = nullptr;
    wl_seat *m_pSeat = nullptr;
    wl_keyboard *m_pKeyboard = nullptr;
    wl_pointer *m_pPointer = nullptr;
    wl_surface *m_pSurface = nullptr;
    xdg_surface *m_pXdgSurface = nullptr;
    xdg_toplevel *m_pXdgToplevel = nullptr;
    zxdg_decoration_manager_v1 *m_pDecorationManager = nullptr;
    zxdg_toplevel_decoration_v1 *m_pToplevelDecoration = nullptr;

    xkb_context *m_pXkbContext = nullptr;
    xkb_keymap *m_pXkbKeymap = nullptr;
    xkb_state *m_pXkbState = nullptr;

    u32 m_width = 0u;
    u32 m_height = 0u;
    u32 m_pendingWidth = 0u;
    u32 m_pendingHeight = 0u;
    bool m_hasPendingSize = false;
    bool m_isConfigured = false;
    bool m_shouldClose = false;
    bool m_wasResized = false;

    PlatformInputState m_input{};
};
