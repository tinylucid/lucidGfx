#include "runtime/src/platform.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "xdg-decoration-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"


static constexpr u64 NanosPerSecond = 1000000000ull;

static void writeAllFd(i32 fd, const char *pMessage, usize length);
static void writeLineFd(i32 fd, const char *pMessage);
static void releaseKeyboard(PlatformWindow *pWindow);
static void releasePointer(PlatformWindow *pWindow);
static void releaseXkbState(PlatformWindow *pWindow);

static void onXdgWmBasePing(void *pData, xdg_wm_base *pWmBase, u32 serial);
static void onXdgSurfaceConfigure(void *pData, xdg_surface *pXdgSurface, u32 serial);
static void onXdgToplevelConfigure(void *pData, xdg_toplevel *pToplevel, i32 width, i32 height, wl_array *pStates);
static void onXdgToplevelClose(void *pData, xdg_toplevel *pToplevel);
static void onKeyboardKeymap(void *pData, wl_keyboard *pKeyboard, u32 format, i32 fd, u32 size);
static void onKeyboardEnter(void *pData, wl_keyboard *pKeyboard, u32 serial, wl_surface *pSurface, wl_array *pKeys);
static void onKeyboardLeave(void *pData, wl_keyboard *pKeyboard, u32 serial, wl_surface *pSurface);
static void onKeyboardKey(void *pData, wl_keyboard *pKeyboard, u32 serial, u32 timeMs, u32 key, u32 state);
static void onKeyboardModifiers(void *pData, wl_keyboard *pKeyboard, u32 serial,
                                u32 modsDepressed, u32 modsLatched, u32 modsLocked, u32 group);
static void onKeyboardRepeatInfo(void *pData, wl_keyboard *pKeyboard, i32 rate, i32 delay);
static void onPointerEnter(void *pData, wl_pointer *pPointer, u32 serial, wl_surface *pSurface,
                           wl_fixed_t surfaceX, wl_fixed_t surfaceY);
static void onPointerLeave(void *pData, wl_pointer *pPointer, u32 serial, wl_surface *pSurface);
static void onPointerMotion(void *pData, wl_pointer *pPointer, u32 timeMs, wl_fixed_t surfaceX, wl_fixed_t surfaceY);
static void onPointerButton(void *pData, wl_pointer *pPointer, u32 serial, u32 timeMs, u32 button, u32 state);
static void onPointerAxis(void *pData, wl_pointer *pPointer, u32 timeMs, u32 axis, wl_fixed_t value);
static void onPointerFrame(void *pData, wl_pointer *pPointer);
static void onPointerAxisSource(void *pData, wl_pointer *pPointer, u32 axisSource);
static void onPointerAxisStop(void *pData, wl_pointer *pPointer, u32 timeMs, u32 axis);
static void onPointerAxisDiscrete(void *pData, wl_pointer *pPointer, u32 axis, i32 discrete);
static void onDecorationConfigure(void *pData, zxdg_toplevel_decoration_v1 *pDecoration, u32 mode);
static void onSeatCapabilities(void *pData, wl_seat *pSeat, u32 capabilities);
static void onSeatName(void *pData, wl_seat *pSeat, const char *pName);
static void onRegistryGlobal(void *pData, wl_registry *pRegistry, u32 name, const char *pInterface, u32 version);
static void onRegistryGlobalRemove(void *pData, wl_registry *pRegistry, u32 name);

static constexpr xdg_wm_base_listener s_xdgWmBaseListener =
{
    onXdgWmBasePing
};

static constexpr xdg_surface_listener s_xdgSurfaceListener =
{
    onXdgSurfaceConfigure
};

static constexpr xdg_toplevel_listener s_xdgToplevelListener =
{
    onXdgToplevelConfigure,
    onXdgToplevelClose,
    nullptr,
    nullptr
};

static constexpr wl_keyboard_listener s_keyboardListener =
{
    onKeyboardKeymap,
    onKeyboardEnter,
    onKeyboardLeave,
    onKeyboardKey,
    onKeyboardModifiers,
    onKeyboardRepeatInfo
};

static constexpr wl_pointer_listener s_pointerListener =
{
    onPointerEnter,
    onPointerLeave,
    onPointerMotion,
    onPointerButton,
    onPointerAxis,
    onPointerFrame,
    onPointerAxisSource,
    onPointerAxisStop,
    onPointerAxisDiscrete,
    nullptr,
    nullptr,
    nullptr
};

static constexpr zxdg_toplevel_decoration_v1_listener s_decorationListener =
{
    onDecorationConfigure
};

static constexpr wl_seat_listener s_seatListener =
{
    onSeatCapabilities,
    onSeatName
};

static constexpr wl_registry_listener s_registryListener =
{
    onRegistryGlobal,
    onRegistryGlobalRemove
};

// Reinterpret Wayland listener user-data pointer back to PlatformWindow.
static PlatformWindow *asWindow(void *pData)
{
    return reinterpret_cast<PlatformWindow*>(pData);
}

static void writeAllFd(i32 fd, const char *pMessage, usize length)
{
    usize written = 0u;
    while (written < length)
    {
        const isize result = write(fd, pMessage + written, length - written);
        if (result < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            return;
        }
        written += static_cast<usize>(result);
    }
}

static void writeLineFd(i32 fd, const char *pMessage)
{
    if (pMessage == nullptr)
    {
        return;
    }

    const usize length = strlen(pMessage);
    writeAllFd(fd, pMessage, length);
    const char newline = '\n';
    writeAllFd(fd, &newline, 1u);
}

static void releaseKeyboard(PlatformWindow *pWindow)
{
    if (pWindow->m_pKeyboard != nullptr)
    {
        wl_keyboard_destroy(pWindow->m_pKeyboard);
        pWindow->m_pKeyboard = nullptr;
    }
}

static void releasePointer(PlatformWindow *pWindow)
{
    if (pWindow->m_pPointer != nullptr)
    {
        wl_pointer_destroy(pWindow->m_pPointer);
        pWindow->m_pPointer = nullptr;
    }
}

static void releaseXkbState(PlatformWindow *pWindow)
{
    if (pWindow->m_pXkbState != nullptr)
    {
        xkb_state_unref(pWindow->m_pXkbState);
        pWindow->m_pXkbState = nullptr;
    }

    if (pWindow->m_pXkbKeymap != nullptr)
    {
        xkb_keymap_unref(pWindow->m_pXkbKeymap);
        pWindow->m_pXkbKeymap = nullptr;
    }

    if (pWindow->m_pXkbContext != nullptr)
    {
        xkb_context_unref(pWindow->m_pXkbContext);
        pWindow->m_pXkbContext = nullptr;
    }
}

static void onXdgWmBasePing(void *pData, xdg_wm_base *pWmBase, u32 serial)
{
    (void)pData;
    xdg_wm_base_pong(pWmBase, serial);
}

static void onXdgSurfaceConfigure(void *pData, xdg_surface *pXdgSurface, u32 serial)
{
    PlatformWindow *pWindow = asWindow(pData);
    xdg_surface_ack_configure(pXdgSurface, serial);

    if (pWindow->m_hasPendingSize)
    {
        const u32 newWidth = pWindow->m_pendingWidth;
        const u32 newHeight = pWindow->m_pendingHeight;
        pWindow->m_hasPendingSize = false;

        if ((newWidth != pWindow->m_width) || (newHeight != pWindow->m_height))
        {
            pWindow->m_width = newWidth;
            pWindow->m_height = newHeight;
            pWindow->m_wasResized = true;
        }
    }

    pWindow->m_isConfigured = true;
}

static void onXdgToplevelConfigure(void *pData, xdg_toplevel *pToplevel, i32 width, i32 height, wl_array *pStates)
{
    (void)pToplevel;
    (void)pStates;

    PlatformWindow *pWindow = asWindow(pData);
    if ((width > 0) && (height > 0))
    {
        pWindow->m_pendingWidth = static_cast<u32>(width);
        pWindow->m_pendingHeight = static_cast<u32>(height);
        pWindow->m_hasPendingSize = true;
    }
}

static void onXdgToplevelClose(void *pData, xdg_toplevel *pToplevel)
{
    (void)pToplevel;

    PlatformWindow *pWindow = asWindow(pData);
    pWindow->m_shouldClose = true;
}

static void onKeyboardKeymap(void *pData, wl_keyboard *pKeyboard, u32 format, i32 fd, u32 size)
{
    (void)pKeyboard;

    PlatformWindow *pWindow = asWindow(pData);
    if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1)
    {
        close(fd);
        return;
    }

    if (size == 0u)
    {
        close(fd);
        return;
    }

    void *pMapped = mmap(nullptr, static_cast<usize>(size), PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (pMapped == MAP_FAILED)
    {
        return;
    }

    const char *pKeymapText = static_cast<const char*>(pMapped);
    xkb_keymap *pKeymap = xkb_keymap_new_from_string(
        pWindow->m_pXkbContext,
        pKeymapText,
        XKB_KEYMAP_FORMAT_TEXT_V1,
        XKB_KEYMAP_COMPILE_NO_FLAGS
    );
    munmap(pMapped, static_cast<usize>(size));

    if (pKeymap == nullptr)
    {
        return;
    }

    xkb_state *pState = xkb_state_new(pKeymap);
    if (pState == nullptr)
    {
        xkb_keymap_unref(pKeymap);
        return;
    }

    if (pWindow->m_pXkbState != nullptr)
    {
        xkb_state_unref(pWindow->m_pXkbState);
    }

    if (pWindow->m_pXkbKeymap != nullptr)
    {
        xkb_keymap_unref(pWindow->m_pXkbKeymap);
    }

    pWindow->m_pXkbKeymap = pKeymap;
    pWindow->m_pXkbState = pState;
}

static void onKeyboardEnter(void *pData, wl_keyboard *pKeyboard, u32 serial, wl_surface *pSurface, wl_array *pKeys)
{
    (void)pData;
    (void)pKeyboard;
    (void)serial;
    (void)pSurface;
    (void)pKeys;
}

static void onKeyboardLeave(void *pData, wl_keyboard *pKeyboard, u32 serial, wl_surface *pSurface)
{
    (void)pKeyboard;
    (void)serial;
    (void)pSurface;

    PlatformWindow *pWindow = asWindow(pData);
    pWindow->m_input.escapePressed = false;
}

static void onKeyboardKey(void *pData, wl_keyboard *pKeyboard, u32 serial, u32 timeMs, u32 key, u32 state)
{
    (void)pKeyboard;
    (void)serial;
    (void)timeMs;

    PlatformWindow *pWindow = asWindow(pData);
    if (pWindow->m_pXkbState == nullptr)
    {
        return;
    }

    const u32 xkbKeycode = key + 8u;
    const xkb_keysym_t keysym = xkb_state_key_get_one_sym(pWindow->m_pXkbState, xkbKeycode);
    const bool isPressed = (state == WL_KEYBOARD_KEY_STATE_PRESSED);

    if (keysym == XKB_KEY_Escape)
    {
        pWindow->m_input.escapePressed = isPressed;
        if (isPressed)
        {
            pWindow->m_shouldClose = true;
        }
    }
    else if ((keysym == XKB_KEY_v) || (keysym == XKB_KEY_V))
    {
        if (isPressed)
        {
            pWindow->m_input.vsyncTogglePressed = true;
        }
    }
}

static void onKeyboardModifiers(void *pData, wl_keyboard *pKeyboard, u32 serial,
                                u32 modsDepressed, u32 modsLatched, u32 modsLocked, u32 group)
{
    (void)pKeyboard;
    (void)serial;

    PlatformWindow *pWindow = asWindow(pData);
    if (pWindow->m_pXkbState != nullptr)
    {
        xkb_state_update_mask(pWindow->m_pXkbState, modsDepressed, modsLatched, modsLocked, 0u, 0u, group);
    }
}

static void onKeyboardRepeatInfo(void *pData, wl_keyboard *pKeyboard, i32 rate, i32 delay)
{
    (void)pData;
    (void)pKeyboard;
    (void)rate;
    (void)delay;
}

static void onPointerEnter(void *pData, wl_pointer *pPointer, u32 serial, wl_surface *pSurface,
                           wl_fixed_t surfaceX, wl_fixed_t surfaceY)
{
    (void)pPointer;
    (void)serial;
    (void)pSurface;

    PlatformWindow *pWindow = asWindow(pData);
    pWindow->m_input.pointerInside = true;
    pWindow->m_input.pointerX = static_cast<f32>(wl_fixed_to_double(surfaceX));
    pWindow->m_input.pointerY = static_cast<f32>(wl_fixed_to_double(surfaceY));
}

static void onPointerLeave(void *pData, wl_pointer *pPointer, u32 serial, wl_surface *pSurface)
{
    (void)pPointer;
    (void)serial;
    (void)pSurface;

    PlatformWindow *pWindow = asWindow(pData);
    pWindow->m_input.pointerInside = false;
}

static void onPointerMotion(void *pData, wl_pointer *pPointer, u32 timeMs, wl_fixed_t surfaceX, wl_fixed_t surfaceY)
{
    (void)pPointer;
    (void)timeMs;

    PlatformWindow *pWindow = asWindow(pData);
    pWindow->m_input.pointerX = static_cast<f32>(wl_fixed_to_double(surfaceX));
    pWindow->m_input.pointerY = static_cast<f32>(wl_fixed_to_double(surfaceY));
}

static void onPointerButton(void *pData, wl_pointer *pPointer, u32 serial, u32 timeMs, u32 button, u32 state)
{
    (void)pData;
    (void)pPointer;
    (void)serial;
    (void)timeMs;
    (void)button;
    (void)state;
}

static void onPointerAxis(void *pData, wl_pointer *pPointer, u32 timeMs, u32 axis, wl_fixed_t value)
{
    (void)pData;
    (void)pPointer;
    (void)timeMs;
    (void)axis;
    (void)value;
}

static void onPointerFrame(void *pData, wl_pointer *pPointer)
{
    (void)pData;
    (void)pPointer;
}

static void onPointerAxisSource(void *pData, wl_pointer *pPointer, u32 axisSource)
{
    (void)pData;
    (void)pPointer;
    (void)axisSource;
}

static void onPointerAxisStop(void *pData, wl_pointer *pPointer, u32 timeMs, u32 axis)
{
    (void)pData;
    (void)pPointer;
    (void)timeMs;
    (void)axis;
}

static void onPointerAxisDiscrete(void *pData, wl_pointer *pPointer, u32 axis, i32 discrete)
{
    (void)pData;
    (void)pPointer;
    (void)axis;
    (void)discrete;
}

static void onDecorationConfigure(void *pData, zxdg_toplevel_decoration_v1 *pDecoration, u32 mode)
{
    (void)pData;
    (void)pDecoration;
    (void)mode;
}

static void onSeatCapabilities(void *pData, wl_seat *pSeat, u32 capabilities)
{
    PlatformWindow *pWindow = asWindow(pData);
    const bool hasKeyboard = (capabilities & WL_SEAT_CAPABILITY_KEYBOARD) != 0u;
    const bool hasPointer = (capabilities & WL_SEAT_CAPABILITY_POINTER) != 0u;

    if (hasKeyboard && (pWindow->m_pKeyboard == nullptr))
    {
        pWindow->m_pKeyboard = wl_seat_get_keyboard(pSeat);
        if (pWindow->m_pKeyboard != nullptr)
        {
            wl_keyboard_add_listener(pWindow->m_pKeyboard, &s_keyboardListener, pWindow);
        }
    }
    else if (!hasKeyboard && (pWindow->m_pKeyboard != nullptr))
    {
        releaseKeyboard(pWindow);
    }

    if (hasPointer && (pWindow->m_pPointer == nullptr))
    {
        pWindow->m_pPointer = wl_seat_get_pointer(pSeat);
        if (pWindow->m_pPointer != nullptr)
        {
            wl_pointer_add_listener(pWindow->m_pPointer, &s_pointerListener, pWindow);
        }
    }
    else if (!hasPointer && (pWindow->m_pPointer != nullptr))
    {
        releasePointer(pWindow);
    }
}

static void onSeatName(void *pData, wl_seat *pSeat, const char *pName)
{
    (void)pData;
    (void)pSeat;
    (void)pName;
}

static void onRegistryGlobal(void *pData, wl_registry *pRegistry, u32 name, const char *pInterface, u32 version)
{
    PlatformWindow *pWindow = asWindow(pData);

    if (strcmp(pInterface, wl_compositor_interface.name) == 0)
    {
        const u32 bindVersion = (version < 4u) ? version : 4u;
        pWindow->m_pCompositor = static_cast<wl_compositor*>(
            wl_registry_bind(pRegistry, name, &wl_compositor_interface, bindVersion)
        );
    }
    else if (strcmp(pInterface, xdg_wm_base_interface.name) == 0)
    {
        const u32 bindVersion = (version < 2u) ? version : 2u;
        pWindow->m_pXdgWmBase = static_cast<xdg_wm_base*>(
            wl_registry_bind(pRegistry, name, &xdg_wm_base_interface, bindVersion)
        );
        if (pWindow->m_pXdgWmBase != nullptr)
        {
            xdg_wm_base_add_listener(pWindow->m_pXdgWmBase, &s_xdgWmBaseListener, pWindow);
        }
    }
    else if (strcmp(pInterface, zxdg_decoration_manager_v1_interface.name) == 0)
    {
        pWindow->m_pDecorationManager = static_cast<zxdg_decoration_manager_v1*>(
            wl_registry_bind(pRegistry, name, &zxdg_decoration_manager_v1_interface, 1u)
        );
    }
    else if (strcmp(pInterface, wl_seat_interface.name) == 0)
    {
        const u32 bindVersion = (version < 5u) ? version : 5u;
        pWindow->m_pSeat = static_cast<wl_seat*>(
            wl_registry_bind(pRegistry, name, &wl_seat_interface, bindVersion)
        );
        if (pWindow->m_pSeat != nullptr)
        {
            wl_seat_add_listener(pWindow->m_pSeat, &s_seatListener, pWindow);
        }
    }
}

static void onRegistryGlobalRemove(void *pData, wl_registry *pRegistry, u32 name)
{
    (void)pData;
    (void)pRegistry;
    (void)name;
}

PlatformResult platformCreateWindow(const PlatformWindowDesc *pDesc, PlatformWindow *pOutWindow)
{
    if ((pDesc == nullptr) || (pOutWindow == nullptr) || (pDesc->width == 0u) || (pDesc->height == 0u))
    {
        return PlatformResult::InvalidArgument;
    }

    pOutWindow->m_width = pDesc->width;
    pOutWindow->m_height = pDesc->height;
    pOutWindow->m_shouldClose = false;
    pOutWindow->m_isConfigured = false;
    pOutWindow->m_hasPendingSize = false;
    pOutWindow->m_wasResized = false;

    pOutWindow->m_pXkbContext = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (pOutWindow->m_pXkbContext == nullptr)
    {
        platformLogError("Failed to create xkb context.");
        platformDestroyWindow(pOutWindow);
        return PlatformResult::PlatformError;
    }

    pOutWindow->m_pDisplay = wl_display_connect(nullptr);
    if (pOutWindow->m_pDisplay == nullptr)
    {
        platformLogError("Failed to connect to Wayland display.");
        platformDestroyWindow(pOutWindow);
        return PlatformResult::PlatformError;
    }

    pOutWindow->m_pRegistry = wl_display_get_registry(pOutWindow->m_pDisplay);
    if (pOutWindow->m_pRegistry == nullptr)
    {
        platformLogError("Failed to acquire Wayland registry.");
        platformDestroyWindow(pOutWindow);
        return PlatformResult::PlatformError;
    }

    wl_registry_add_listener(pOutWindow->m_pRegistry, &s_registryListener, pOutWindow);
    wl_display_roundtrip(pOutWindow->m_pDisplay);

    if ((pOutWindow->m_pCompositor == nullptr) || (pOutWindow->m_pXdgWmBase == nullptr))
    {
        platformLogError("Wayland compositor or xdg_wm_base interface is unavailable.");
        platformDestroyWindow(pOutWindow);
        return PlatformResult::PlatformError;
    }

    pOutWindow->m_pSurface = wl_compositor_create_surface(pOutWindow->m_pCompositor);
    if (pOutWindow->m_pSurface == nullptr)
    {
        platformLogError("Failed to create Wayland surface.");
        platformDestroyWindow(pOutWindow);
        return PlatformResult::PlatformError;
    }

    pOutWindow->m_pXdgSurface = xdg_wm_base_get_xdg_surface(pOutWindow->m_pXdgWmBase, pOutWindow->m_pSurface);
    if (pOutWindow->m_pXdgSurface == nullptr)
    {
        platformLogError("Failed to create xdg_surface.");
        platformDestroyWindow(pOutWindow);
        return PlatformResult::PlatformError;
    }

    xdg_surface_add_listener(pOutWindow->m_pXdgSurface, &s_xdgSurfaceListener, pOutWindow);

    pOutWindow->m_pXdgToplevel = xdg_surface_get_toplevel(pOutWindow->m_pXdgSurface);
    if (pOutWindow->m_pXdgToplevel == nullptr)
    {
        platformLogError("Failed to create xdg_toplevel.");
        platformDestroyWindow(pOutWindow);
        return PlatformResult::PlatformError;
    }

    xdg_toplevel_add_listener(pOutWindow->m_pXdgToplevel, &s_xdgToplevelListener, pOutWindow);
    xdg_toplevel_set_app_id(pOutWindow->m_pXdgToplevel, "lucidGfx");
    xdg_toplevel_set_min_size(pOutWindow->m_pXdgToplevel, 256, 256);
    if (pDesc->pTitle != nullptr)
    {
        xdg_toplevel_set_title(pOutWindow->m_pXdgToplevel, pDesc->pTitle);
    }

    if (pOutWindow->m_pDecorationManager != nullptr)
    {
        pOutWindow->m_pToplevelDecoration = zxdg_decoration_manager_v1_get_toplevel_decoration(
            pOutWindow->m_pDecorationManager,
            pOutWindow->m_pXdgToplevel
        );
        if (pOutWindow->m_pToplevelDecoration != nullptr)
        {
            zxdg_toplevel_decoration_v1_add_listener(pOutWindow->m_pToplevelDecoration,
                                                     &s_decorationListener, pOutWindow);
            zxdg_toplevel_decoration_v1_set_mode(pOutWindow->m_pToplevelDecoration,
                                                 ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
        }
    }

    wl_surface_commit(pOutWindow->m_pSurface);
    wl_display_roundtrip(pOutWindow->m_pDisplay);

    while (!pOutWindow->m_isConfigured && !pOutWindow->m_shouldClose)
    {
        if (wl_display_dispatch(pOutWindow->m_pDisplay) < 0)
        {
            platformLogError("Wayland dispatch failed during initial configure.");
            platformDestroyWindow(pOutWindow);
            return PlatformResult::PlatformError;
        }
    }

    return PlatformResult::Success;
}

void platformDestroyWindow(PlatformWindow *pWindow)
{
    if (pWindow == nullptr)
    {
        return;
    }

    releaseKeyboard(pWindow);
    releasePointer(pWindow);

    if (pWindow->m_pToplevelDecoration != nullptr)
    {
        zxdg_toplevel_decoration_v1_destroy(pWindow->m_pToplevelDecoration);
        pWindow->m_pToplevelDecoration = nullptr;
    }

    if (pWindow->m_pXdgToplevel != nullptr)
    {
        xdg_toplevel_destroy(pWindow->m_pXdgToplevel);
        pWindow->m_pXdgToplevel = nullptr;
    }

    if (pWindow->m_pXdgSurface != nullptr)
    {
        xdg_surface_destroy(pWindow->m_pXdgSurface);
        pWindow->m_pXdgSurface = nullptr;
    }

    if (pWindow->m_pSurface != nullptr)
    {
        wl_surface_destroy(pWindow->m_pSurface);
        pWindow->m_pSurface = nullptr;
    }

    if (pWindow->m_pDecorationManager != nullptr)
    {
        zxdg_decoration_manager_v1_destroy(pWindow->m_pDecorationManager);
        pWindow->m_pDecorationManager = nullptr;
    }

    if (pWindow->m_pSeat != nullptr)
    {
        wl_seat_destroy(pWindow->m_pSeat);
        pWindow->m_pSeat = nullptr;
    }

    if (pWindow->m_pXdgWmBase != nullptr)
    {
        xdg_wm_base_destroy(pWindow->m_pXdgWmBase);
        pWindow->m_pXdgWmBase = nullptr;
    }

    if (pWindow->m_pCompositor != nullptr)
    {
        wl_compositor_destroy(pWindow->m_pCompositor);
        pWindow->m_pCompositor = nullptr;
    }

    if (pWindow->m_pRegistry != nullptr)
    {
        wl_registry_destroy(pWindow->m_pRegistry);
        pWindow->m_pRegistry = nullptr;
    }

    if (pWindow->m_pDisplay != nullptr)
    {
        wl_display_disconnect(pWindow->m_pDisplay);
        pWindow->m_pDisplay = nullptr;
    }

    releaseXkbState(pWindow);
}

bool platformPumpEvents(PlatformWindow *pWindow)
{
    if ((pWindow == nullptr) || (pWindow->m_pDisplay == nullptr))
    {
        return false;
    }

    pWindow->m_input.vsyncTogglePressed = false;

    while (wl_display_prepare_read(pWindow->m_pDisplay) != 0)
    {
        if (wl_display_dispatch_pending(pWindow->m_pDisplay) < 0)
        {
            pWindow->m_shouldClose = true;
            return false;
        }
    }

    if ((wl_display_flush(pWindow->m_pDisplay) < 0) && (errno != EAGAIN))
    {
        wl_display_cancel_read(pWindow->m_pDisplay);
        pWindow->m_shouldClose = true;
        return false;
    }

    pollfd descriptor{};
    descriptor.fd = wl_display_get_fd(pWindow->m_pDisplay);
    descriptor.events = POLLIN;

    const i32 pollResult = poll(&descriptor, 1u, 0);
    if ((pollResult > 0) && ((descriptor.revents & POLLIN) != 0))
    {
        if (wl_display_read_events(pWindow->m_pDisplay) < 0)
        {
            pWindow->m_shouldClose = true;
            return false;
        }
    }
    else
    {
        wl_display_cancel_read(pWindow->m_pDisplay);
    }

    if (wl_display_dispatch_pending(pWindow->m_pDisplay) < 0)
    {
        pWindow->m_shouldClose = true;
        return false;
    }

    return !pWindow->m_shouldClose;
}

PlatformNativeWindow platformGetNativeWindow(const PlatformWindow *pWindow)
{
    if (pWindow == nullptr)
    {
        return PlatformNativeWindow{};
    }

    PlatformNativeWindow native{};
    native.pDisplay = pWindow->m_pDisplay;
    native.pWaylandSurface = pWindow->m_pSurface;
    native.width = pWindow->m_width;
    native.height = pWindow->m_height;
    return native;
}

bool platformConsumeResizeFlag(PlatformWindow *pWindow)
{
    if (pWindow == nullptr)
    {
        return false;
    }

    const bool resized = pWindow->m_wasResized;
    pWindow->m_wasResized = false;
    return resized;
}

PlatformInputState platformGetInputState(const PlatformWindow *pWindow)
{
    if (pWindow == nullptr)
    {
        return PlatformInputState{};
    }

    return pWindow->m_input;
}

void *platformMemoryAlloc(u64 sizeBytes)
{
    if (sizeBytes == 0u)
    {
        return nullptr;
    }

    const u64 pageAlignedBytes = alignUp64(sizeBytes, static_cast<u64>(AssetDiskAlignmentBytes));
    void *pPtr = mmap(nullptr, static_cast<usize>(pageAlignedBytes), PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (pPtr == MAP_FAILED)
    {
        return nullptr;
    }

    return pPtr;
}

void platformMemoryFree(void *pPtr, u64 sizeBytes)
{
    if ((pPtr == nullptr) || (sizeBytes == 0u))
    {
        return;
    }

    const u64 pageAlignedBytes = alignUp64(sizeBytes, static_cast<u64>(AssetDiskAlignmentBytes));
    munmap(pPtr, static_cast<usize>(pageAlignedBytes));
}

PlatformResult platformReadEntireFile(const char *pPath, void *pDstBuffer, u64 dstCapacityBytes,
                                      u64 alignment, u8 **ppOutData, u64 *pOutSizeBytes)
{
    if ((pPath == nullptr) || (pDstBuffer == nullptr) || (ppOutData == nullptr) || (pOutSizeBytes == nullptr))
    {
        return PlatformResult::InvalidArgument;
    }

    const i32 fd = open(pPath, O_RDONLY);
    if (fd < 0)
    {
        return PlatformResult::IoError;
    }

    struct stat fileStat{};
    if (fstat(fd, &fileStat) != 0)
    {
        close(fd);
        return PlatformResult::IoError;
    }

    if (fileStat.st_size < 0)
    {
        close(fd);
        return PlatformResult::IoError;
    }

    const u64 fileSizeBytes = static_cast<u64>(fileStat.st_size);
    const u64 safeAlign = (alignment == 0u) ? 1u : alignment;
    const uptr baseAddress = reinterpret_cast<uptr>(pDstBuffer);
    const uptr alignedAddress = alignUp64(static_cast<u64>(baseAddress), safeAlign);
    const u64 leadingPadBytes = static_cast<u64>(alignedAddress - baseAddress);

    if ((leadingPadBytes > dstCapacityBytes) || (fileSizeBytes > (dstCapacityBytes - leadingPadBytes)))
    {
        close(fd);
        return PlatformResult::OutOfMemory;
    }

    u8 *pDstBytes = static_cast<u8*>(pDstBuffer) + leadingPadBytes;
    u64 bytesReadTotal = 0u;
    while (bytesReadTotal < fileSizeBytes)
    {
        const isize result = read(fd, pDstBytes + bytesReadTotal, static_cast<usize>(fileSizeBytes - bytesReadTotal));
        if (result < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            close(fd);
            return PlatformResult::IoError;
        }

        if (result == 0)
        {
            break;
        }

        bytesReadTotal += static_cast<u64>(result);
    }

    close(fd);

    if (bytesReadTotal != fileSizeBytes)
    {
        return PlatformResult::IoError;
    }

    *ppOutData = pDstBytes;
    *pOutSizeBytes = fileSizeBytes;
    return PlatformResult::Success;
}

u64 platformGetTimeNs()
{
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (static_cast<u64>(now.tv_sec) * NanosPerSecond) + static_cast<u64>(now.tv_nsec);
}

void platformSleepUntilNs(u64 targetTimeNs)
{
    timespec deadline{};
    deadline.tv_sec = static_cast<time_t>(targetTimeNs / NanosPerSecond);
    deadline.tv_nsec = static_cast<long>(targetTimeNs % NanosPerSecond);

    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &deadline, nullptr) == EINTR)
    {
    }
}

void platformLogInfo(const char *pMessage)
{
    writeLineFd(STDOUT_FILENO, pMessage);
}

void platformLogError(const char *pMessage)
{
    writeLineFd(STDERR_FILENO, pMessage);
}
