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

static void onSurfaceEnter(void *pData, wl_surface *pSurface, wl_output *pOutput);
static void onSurfaceLeave(void *pData, wl_surface *pSurface, wl_output *pOutput);
static void onSurfacePreferredBufferScale(void *pData, wl_surface *pSurface, i32 factor);
static void onSurfacePreferredBufferTransform(void *pData, wl_surface *pSurface, u32 transform);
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

static constexpr wl_surface_listener s_surfaceListener =
{
    onSurfaceEnter,
    onSurfaceLeave,
    onSurfacePreferredBufferScale,
    onSurfacePreferredBufferTransform
};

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
    if (pWindow->pKeyboard != nullptr)
    {
        wl_keyboard_destroy(pWindow->pKeyboard);
        pWindow->pKeyboard = nullptr;
    }
}

static void releasePointer(PlatformWindow *pWindow)
{
    if (pWindow->pPointer != nullptr)
    {
        wl_pointer_destroy(pWindow->pPointer);
        pWindow->pPointer = nullptr;
    }
}

static void releaseXkbState(PlatformWindow *pWindow)
{
    if (pWindow->pXkbState != nullptr)
    {
        xkb_state_unref(pWindow->pXkbState);
        pWindow->pXkbState = nullptr;
    }

    if (pWindow->pXkbKeymap != nullptr)
    {
        xkb_keymap_unref(pWindow->pXkbKeymap);
        pWindow->pXkbKeymap = nullptr;
    }

    if (pWindow->pXkbContext != nullptr)
    {
        xkb_context_unref(pWindow->pXkbContext);
        pWindow->pXkbContext = nullptr;
    }
}

static void updateSurfaceGeometry(PlatformWindow *pWindow)
{
    if (pWindow->bufferScale == 0u)
    {
        pWindow->bufferScale = 1u;
    }

    const u32 newWidth = pWindow->logicalWidth * pWindow->bufferScale;
    const u32 newHeight = pWindow->logicalHeight * pWindow->bufferScale;

    if ((newWidth != pWindow->width) || (newHeight != pWindow->height))
    {
        pWindow->width = newWidth;
        pWindow->height = newHeight;
        pWindow->wasResized = true;
    }
}

static void onSurfaceEnter(void *pData, wl_surface *pSurface, wl_output *pOutput)
{
}

static void onSurfaceLeave(void *pData, wl_surface *pSurface, wl_output *pOutput)
{
}

static void onSurfacePreferredBufferScale(void *pData, wl_surface *pSurface, i32 factor)
{
    PlatformWindow *pWindow = asWindow(pData);
    const u32 newScale = (factor > 0) ? static_cast<u32>(factor) : 1u;
    if (newScale == pWindow->bufferScale)
    {
        return;
    }

    pWindow->bufferScale = newScale;
    wl_surface_set_buffer_scale(pSurface, static_cast<i32>(newScale));

    if (!pWindow->hasCompositorSize)
    {
        // Keep the requested physical startup size by scaling logical extents down to match HiDPI.
        pWindow->logicalWidth = (pWindow->width + newScale - 1u) / newScale;
        pWindow->logicalHeight = (pWindow->height + newScale - 1u) / newScale;
    }

    updateSurfaceGeometry(pWindow);
}

static void onSurfacePreferredBufferTransform(void *pData, wl_surface *pSurface, u32 transform)
{
}

static void onXdgWmBasePing(void *pData, xdg_wm_base *pWmBase, u32 serial)
{
    xdg_wm_base_pong(pWmBase, serial);
}

static void onXdgSurfaceConfigure(void *pData, xdg_surface *pXdgSurface, u32 serial)
{
    PlatformWindow *pWindow = asWindow(pData);
    xdg_surface_ack_configure(pXdgSurface, serial);

    if (pWindow->hasPendingSize)
    {
        pWindow->logicalWidth = pWindow->pendingLogicalWidth;
        pWindow->logicalHeight = pWindow->pendingLogicalHeight;
        pWindow->hasCompositorSize = true;
        pWindow->hasPendingSize = false;
        updateSurfaceGeometry(pWindow);
    }

    pWindow->isConfigured = true;
}

static void onXdgToplevelConfigure(void *pData, xdg_toplevel *pToplevel, i32 width, i32 height, wl_array *pStates)
{
    PlatformWindow *pWindow = asWindow(pData);
    if ((width > 0) && (height > 0))
    {
        pWindow->pendingLogicalWidth = static_cast<u32>(width);
        pWindow->pendingLogicalHeight = static_cast<u32>(height);
        pWindow->hasPendingSize = true;
    }
}

static void onXdgToplevelClose(void *pData, xdg_toplevel *pToplevel)
{
    PlatformWindow *pWindow = asWindow(pData);
    pWindow->shouldClose = true;
}

static void onKeyboardKeymap(void *pData, wl_keyboard *pKeyboard, u32 format, i32 fd, u32 size)
{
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
    const usize keymapLength = strnlen(pKeymapText, static_cast<usize>(size));
    xkb_keymap *pKeymap = xkb_keymap_new_from_buffer(
        pWindow->pXkbContext,
        pKeymapText,
        keymapLength,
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

    if (pWindow->pXkbState != nullptr)
    {
        xkb_state_unref(pWindow->pXkbState);
    }

    if (pWindow->pXkbKeymap != nullptr)
    {
        xkb_keymap_unref(pWindow->pXkbKeymap);
    }

    pWindow->pXkbKeymap = pKeymap;
    pWindow->pXkbState = pState;
}

static void onKeyboardEnter(void *pData, wl_keyboard *pKeyboard, u32 serial, wl_surface *pSurface, wl_array *pKeys)
{
}

static void onKeyboardLeave(void *pData, wl_keyboard *pKeyboard, u32 serial, wl_surface *pSurface)
{
    PlatformWindow *pWindow = asWindow(pData);
    pWindow->input.escapePressed = false;
}

static void onKeyboardKey(void *pData, wl_keyboard *pKeyboard, u32 serial, u32 timeMs, u32 key, u32 state)
{
    PlatformWindow *pWindow = asWindow(pData);
    if (pWindow->pXkbState == nullptr)
    {
        return;
    }

    const u32 xkbKeycode = key + 8u;
    const xkb_keysym_t keysym = xkb_state_key_get_one_sym(pWindow->pXkbState, xkbKeycode);
    const bool isPressed = (state == WL_KEYBOARD_KEY_STATE_PRESSED);

    if (keysym == XKB_KEY_Escape)
    {
        pWindow->input.escapePressed = isPressed;
        if (isPressed)
        {
            pWindow->shouldClose = true;
        }
    }
    else if ((keysym == XKB_KEY_v) || (keysym == XKB_KEY_V))
    {
        if (isPressed)
        {
            pWindow->input.vsyncTogglePressed = true;
        }
    }
}

static void onKeyboardModifiers(void *pData, wl_keyboard *pKeyboard, u32 serial,
                                u32 modsDepressed, u32 modsLatched, u32 modsLocked, u32 group)
{
    PlatformWindow *pWindow = asWindow(pData);
    if (pWindow->pXkbState != nullptr)
    {
        xkb_state_update_mask(pWindow->pXkbState, modsDepressed, modsLatched, modsLocked, 0u, 0u, group);
    }
}

static void onKeyboardRepeatInfo(void *pData, wl_keyboard *pKeyboard, i32 rate, i32 delay)
{
}

static void onPointerEnter(void *pData, wl_pointer *pPointer, u32 serial, wl_surface *pSurface,
                           wl_fixed_t surfaceX, wl_fixed_t surfaceY)
{
    PlatformWindow *pWindow = asWindow(pData);
    pWindow->input.pointerInside = true;
    pWindow->input.pointerX = static_cast<f32>(wl_fixed_to_double(surfaceX));
    pWindow->input.pointerY = static_cast<f32>(wl_fixed_to_double(surfaceY));
}

static void onPointerLeave(void *pData, wl_pointer *pPointer, u32 serial, wl_surface *pSurface)
{
    PlatformWindow *pWindow = asWindow(pData);
    pWindow->input.pointerInside = false;
}

static void onPointerMotion(void *pData, wl_pointer *pPointer, u32 timeMs, wl_fixed_t surfaceX, wl_fixed_t surfaceY)
{
    PlatformWindow *pWindow = asWindow(pData);
    pWindow->input.pointerX = static_cast<f32>(wl_fixed_to_double(surfaceX));
    pWindow->input.pointerY = static_cast<f32>(wl_fixed_to_double(surfaceY));
}

static void onPointerButton(void *pData, wl_pointer *pPointer, u32 serial, u32 timeMs, u32 button, u32 state)
{
}

static void onPointerAxis(void *pData, wl_pointer *pPointer, u32 timeMs, u32 axis, wl_fixed_t value)
{
}

static void onPointerFrame(void *pData, wl_pointer *pPointer)
{
}

static void onPointerAxisSource(void *pData, wl_pointer *pPointer, u32 axisSource)
{
}

static void onPointerAxisStop(void *pData, wl_pointer *pPointer, u32 timeMs, u32 axis)
{
}

static void onPointerAxisDiscrete(void *pData, wl_pointer *pPointer, u32 axis, i32 discrete)
{
}

static void onDecorationConfigure(void *pData, zxdg_toplevel_decoration_v1 *pDecoration, u32 mode)
{
}

static void onSeatCapabilities(void *pData, wl_seat *pSeat, u32 capabilities)
{
    PlatformWindow *pWindow = asWindow(pData);
    const bool hasKeyboard = (capabilities & WL_SEAT_CAPABILITY_KEYBOARD) != 0u;
    const bool hasPointer = (capabilities & WL_SEAT_CAPABILITY_POINTER) != 0u;

    if (hasKeyboard && (pWindow->pKeyboard == nullptr))
    {
        pWindow->pKeyboard = wl_seat_get_keyboard(pSeat);
        if (pWindow->pKeyboard != nullptr)
        {
            wl_keyboard_add_listener(pWindow->pKeyboard, &s_keyboardListener, pWindow);
        }
    }
    else if (!hasKeyboard && (pWindow->pKeyboard != nullptr))
    {
        releaseKeyboard(pWindow);
    }

    if (hasPointer && (pWindow->pPointer == nullptr))
    {
        pWindow->pPointer = wl_seat_get_pointer(pSeat);
        if (pWindow->pPointer != nullptr)
        {
            wl_pointer_add_listener(pWindow->pPointer, &s_pointerListener, pWindow);
        }
    }
    else if (!hasPointer && (pWindow->pPointer != nullptr))
    {
        releasePointer(pWindow);
    }
}

static void onSeatName(void *pData, wl_seat *pSeat, const char *pName)
{
}

static void onRegistryGlobal(void *pData, wl_registry *pRegistry, u32 name, const char *pInterface, u32 version)
{
    PlatformWindow *pWindow = asWindow(pData);

    if (strcmp(pInterface, wl_compositor_interface.name) == 0)
    {
        const u32 bindVersion = (version < 6u) ? version : 6u;
        pWindow->pCompositor = static_cast<wl_compositor*>(
            wl_registry_bind(pRegistry, name, &wl_compositor_interface, bindVersion)
        );
    }
    else if (strcmp(pInterface, xdg_wm_base_interface.name) == 0)
    {
        const u32 bindVersion = (version < 2u) ? version : 2u;
        pWindow->pXdgWmBase = static_cast<xdg_wm_base*>(
            wl_registry_bind(pRegistry, name, &xdg_wm_base_interface, bindVersion)
        );
        if (pWindow->pXdgWmBase != nullptr)
        {
            xdg_wm_base_add_listener(pWindow->pXdgWmBase, &s_xdgWmBaseListener, pWindow);
        }
    }
    else if (strcmp(pInterface, zxdg_decoration_manager_v1_interface.name) == 0)
    {
        pWindow->pDecorationManager = static_cast<zxdg_decoration_manager_v1*>(
            wl_registry_bind(pRegistry, name, &zxdg_decoration_manager_v1_interface, 1u)
        );
    }
    else if (strcmp(pInterface, wl_seat_interface.name) == 0)
    {
        const u32 bindVersion = (version < 5u) ? version : 5u;
        pWindow->pSeat = static_cast<wl_seat*>(
            wl_registry_bind(pRegistry, name, &wl_seat_interface, bindVersion)
        );
        if (pWindow->pSeat != nullptr)
        {
            wl_seat_add_listener(pWindow->pSeat, &s_seatListener, pWindow);
        }
    }
}

static void onRegistryGlobalRemove(void *pData, wl_registry *pRegistry, u32 name)
{
}

PlatformResult platformCreateWindow(const PlatformWindowDesc *pDesc, PlatformWindow *pOutWindow)
{
    if ((pDesc == nullptr) || (pOutWindow == nullptr) || (pDesc->width == 0u) || (pDesc->height == 0u))
    {
        return PlatformResult::InvalidArgument;
    }

    pOutWindow->width = pDesc->width;
    pOutWindow->height = pDesc->height;
    pOutWindow->logicalWidth = pDesc->width;
    pOutWindow->logicalHeight = pDesc->height;
    pOutWindow->bufferScale = 1u;
    pOutWindow->hasCompositorSize = false;
    pOutWindow->shouldClose = false;
    pOutWindow->isConfigured = false;
    pOutWindow->hasPendingSize = false;
    pOutWindow->wasResized = false;

    pOutWindow->pXkbContext = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (pOutWindow->pXkbContext == nullptr)
    {
        platformLogError("Failed to create xkb context.");
        platformDestroyWindow(pOutWindow);
        return PlatformResult::PlatformError;
    }

    pOutWindow->pDisplay = wl_display_connect(nullptr);
    if (pOutWindow->pDisplay == nullptr)
    {
        platformLogError("Failed to connect to Wayland display.");
        platformDestroyWindow(pOutWindow);
        return PlatformResult::PlatformError;
    }

    pOutWindow->pRegistry = wl_display_get_registry(pOutWindow->pDisplay);
    if (pOutWindow->pRegistry == nullptr)
    {
        platformLogError("Failed to acquire Wayland registry.");
        platformDestroyWindow(pOutWindow);
        return PlatformResult::PlatformError;
    }

    wl_registry_add_listener(pOutWindow->pRegistry, &s_registryListener, pOutWindow);
    wl_display_roundtrip(pOutWindow->pDisplay);

    if ((pOutWindow->pCompositor == nullptr) || (pOutWindow->pXdgWmBase == nullptr))
    {
        platformLogError("Wayland compositor or xdg_wm_base interface is unavailable.");
        platformDestroyWindow(pOutWindow);
        return PlatformResult::PlatformError;
    }

    pOutWindow->pSurface = wl_compositor_create_surface(pOutWindow->pCompositor);
    if (pOutWindow->pSurface == nullptr)
    {
        platformLogError("Failed to create Wayland surface.");
        platformDestroyWindow(pOutWindow);
        return PlatformResult::PlatformError;
    }

    if (wl_surface_get_version(pOutWindow->pSurface) >= 6u)
    {
        wl_surface_add_listener(pOutWindow->pSurface, &s_surfaceListener, pOutWindow);
    }

    pOutWindow->pXdgSurface = xdg_wm_base_get_xdg_surface(pOutWindow->pXdgWmBase, pOutWindow->pSurface);
    if (pOutWindow->pXdgSurface == nullptr)
    {
        platformLogError("Failed to create xdg_surface.");
        platformDestroyWindow(pOutWindow);
        return PlatformResult::PlatformError;
    }

    xdg_surface_add_listener(pOutWindow->pXdgSurface, &s_xdgSurfaceListener, pOutWindow);

    pOutWindow->pXdgToplevel = xdg_surface_get_toplevel(pOutWindow->pXdgSurface);
    if (pOutWindow->pXdgToplevel == nullptr)
    {
        platformLogError("Failed to create xdg_toplevel.");
        platformDestroyWindow(pOutWindow);
        return PlatformResult::PlatformError;
    }

    xdg_toplevel_add_listener(pOutWindow->pXdgToplevel, &s_xdgToplevelListener, pOutWindow);
    xdg_toplevel_set_app_id(pOutWindow->pXdgToplevel, "lucidGfx");
    xdg_toplevel_set_min_size(pOutWindow->pXdgToplevel, 256, 256);
    if (pDesc->pTitle != nullptr)
    {
        xdg_toplevel_set_title(pOutWindow->pXdgToplevel, pDesc->pTitle);
    }

    if (pOutWindow->pDecorationManager != nullptr)
    {
        pOutWindow->pToplevelDecoration = zxdg_decoration_manager_v1_get_toplevel_decoration(
            pOutWindow->pDecorationManager,
            pOutWindow->pXdgToplevel
        );
        if (pOutWindow->pToplevelDecoration != nullptr)
        {
            zxdg_toplevel_decoration_v1_add_listener(pOutWindow->pToplevelDecoration,
                                                     &s_decorationListener, pOutWindow);
            zxdg_toplevel_decoration_v1_set_mode(pOutWindow->pToplevelDecoration,
                                                 ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
        }
    }

    wl_surface_commit(pOutWindow->pSurface);
    wl_display_roundtrip(pOutWindow->pDisplay);

    while (!pOutWindow->isConfigured && !pOutWindow->shouldClose)
    {
        if (wl_display_dispatch(pOutWindow->pDisplay) < 0)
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

    if (pWindow->pToplevelDecoration != nullptr)
    {
        zxdg_toplevel_decoration_v1_destroy(pWindow->pToplevelDecoration);
        pWindow->pToplevelDecoration = nullptr;
    }

    if (pWindow->pXdgToplevel != nullptr)
    {
        xdg_toplevel_destroy(pWindow->pXdgToplevel);
        pWindow->pXdgToplevel = nullptr;
    }

    if (pWindow->pXdgSurface != nullptr)
    {
        xdg_surface_destroy(pWindow->pXdgSurface);
        pWindow->pXdgSurface = nullptr;
    }

    if (pWindow->pSurface != nullptr)
    {
        wl_surface_destroy(pWindow->pSurface);
        pWindow->pSurface = nullptr;
    }

    if (pWindow->pDecorationManager != nullptr)
    {
        zxdg_decoration_manager_v1_destroy(pWindow->pDecorationManager);
        pWindow->pDecorationManager = nullptr;
    }

    if (pWindow->pSeat != nullptr)
    {
        wl_seat_destroy(pWindow->pSeat);
        pWindow->pSeat = nullptr;
    }

    if (pWindow->pXdgWmBase != nullptr)
    {
        xdg_wm_base_destroy(pWindow->pXdgWmBase);
        pWindow->pXdgWmBase = nullptr;
    }

    if (pWindow->pCompositor != nullptr)
    {
        wl_compositor_destroy(pWindow->pCompositor);
        pWindow->pCompositor = nullptr;
    }

    if (pWindow->pRegistry != nullptr)
    {
        wl_registry_destroy(pWindow->pRegistry);
        pWindow->pRegistry = nullptr;
    }

    if (pWindow->pDisplay != nullptr)
    {
        wl_display_disconnect(pWindow->pDisplay);
        pWindow->pDisplay = nullptr;
    }

    releaseXkbState(pWindow);
}

bool platformPumpEvents(PlatformWindow *pWindow)
{
    if ((pWindow == nullptr) || (pWindow->pDisplay == nullptr))
    {
        return false;
    }

    pWindow->input.vsyncTogglePressed = false;

    while (wl_display_prepare_read(pWindow->pDisplay) != 0)
    {
        if (wl_display_dispatch_pending(pWindow->pDisplay) < 0)
        {
            pWindow->shouldClose = true;
            return false;
        }
    }

    if ((wl_display_flush(pWindow->pDisplay) < 0) && (errno != EAGAIN))
    {
        wl_display_cancel_read(pWindow->pDisplay);
        pWindow->shouldClose = true;
        return false;
    }

    pollfd descriptor{};
    descriptor.fd = wl_display_get_fd(pWindow->pDisplay);
    descriptor.events = POLLIN;

    const i32 pollResult = poll(&descriptor, 1u, 0);
    if ((pollResult > 0) && ((descriptor.revents & POLLIN) != 0))
    {
        if (wl_display_read_events(pWindow->pDisplay) < 0)
        {
            pWindow->shouldClose = true;
            return false;
        }
    }
    else
    {
        wl_display_cancel_read(pWindow->pDisplay);
    }

    if (wl_display_dispatch_pending(pWindow->pDisplay) < 0)
    {
        pWindow->shouldClose = true;
        return false;
    }

    return !pWindow->shouldClose;
}

PlatformNativeWindow platformGetNativeWindow(const PlatformWindow *pWindow)
{
    if (pWindow == nullptr)
    {
        return PlatformNativeWindow{};
    }

    PlatformNativeWindow native{};
    native.pDisplay = pWindow->pDisplay;
    native.pWaylandSurface = pWindow->pSurface;
    native.width = pWindow->width;
    native.height = pWindow->height;
    return native;
}

bool platformConsumeResizeFlag(PlatformWindow *pWindow)
{
    if (pWindow == nullptr)
    {
        return false;
    }

    const bool resized = pWindow->wasResized;
    pWindow->wasResized = false;
    return resized;
}

PlatformInputState platformGetInputState(const PlatformWindow *pWindow)
{
    if (pWindow == nullptr)
    {
        return PlatformInputState{};
    }

    return pWindow->input;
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
