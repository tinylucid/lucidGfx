#include "runtime/src/platform.h"
#include "runtime/src/stringUtil.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <sys/inotify.h>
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
static void updateSurfaceGeometry(PlatformWindow *pWindow);
static void setPointerPos(PlatformWindow *pWindow, wl_fixed_t surfaceX, wl_fixed_t surfaceY);
static void releasePointerButtons(PlatformWindow *pWindow);
static bool updateMoveKey(PlatformWindow *pWindow, u32 key, bool isDown);
static void releaseMoveKeys(PlatformWindow *pWindow);
static bool failDisplayConnection(PlatformWindow *pWindow);
static const inotify_event *asInotifyEvent(const u8 *pBytes);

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

static PlatformWindow *asWindow(void *pData)
{
    return static_cast<PlatformWindow*>(pData);
}

// Address of a host pointer, for alignment math only.
static u64 toAddress(const void *pPtr)
{
    return static_cast<u64>(reinterpret_cast<uptr>(pPtr));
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

    const usize length = stringLength(pMessage);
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
    releaseMoveKeys(pWindow);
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

    pWindow->extent = pWindow->logicalExtent * pWindow->bufferScale;
}

static void setPointerPos(PlatformWindow *pWindow, wl_fixed_t surfaceX, wl_fixed_t surfaceY)
{
    const glm::vec2 logicalPos(static_cast<f32>(wl_fixed_to_double(surfaceX)),
                               static_cast<f32>(wl_fixed_to_double(surfaceY)));
    pWindow->input.pointerPos = logicalPos * static_cast<f32>(pWindow->bufferScale);
}

static void releasePointerButtons(PlatformWindow *pWindow)
{
    pWindow->input.leftButtonDown = false;
    pWindow->input.middleButtonDown = false;
    pWindow->input.rightButtonDown = false;
}

// Returns false for any other key.
static bool updateMoveKey(PlatformWindow *pWindow, u32 key, bool isDown)
{
    switch (key)
    {
        case KEY_W:
            pWindow->input.forwardKeyDown = isDown;
            return true;
        case KEY_S:
            pWindow->input.backKeyDown = isDown;
            return true;
        case KEY_A:
            pWindow->input.leftKeyDown = isDown;
            return true;
        case KEY_D:
            pWindow->input.rightKeyDown = isDown;
            return true;
        default:
            return false;
    }
}

static void releaseMoveKeys(PlatformWindow *pWindow)
{
    pWindow->input.forwardKeyDown = false;
    pWindow->input.backKeyDown = false;
    pWindow->input.leftKeyDown = false;
    pWindow->input.rightKeyDown = false;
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
        pWindow->logicalExtent = (pWindow->extent + glm::uvec2(newScale - 1u)) / newScale;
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
        pWindow->logicalExtent = pWindow->pendingLogicalExtent;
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
        pWindow->pendingLogicalExtent = glm::uvec2(static_cast<u32>(width), static_cast<u32>(height));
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
    const usize keymapLength = stringLengthBounded(pKeymapText, static_cast<usize>(size));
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
    releaseMoveKeys(pWindow);
}

static void onKeyboardKey(void *pData, wl_keyboard *pKeyboard, u32 serial, u32 timeMs, u32 key, u32 state)
{
    PlatformWindow *pWindow = asWindow(pData);
    const bool isPressed = (state == WL_KEYBOARD_KEY_STATE_PRESSED);
    if (updateMoveKey(pWindow, key, isPressed) || (pWindow->pXkbState == nullptr))
    {
        return;
    }

    const u32 xkbKeycode = key + 8u;
    const xkb_keysym_t keysym = xkb_state_key_get_one_sym(pWindow->pXkbState, xkbKeycode);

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
    else if ((keysym == XKB_KEY_r) || (keysym == XKB_KEY_R))
    {
        if (isPressed)
        {
            pWindow->input.cameraResetPressed = true;
        }
    }
    else if ((keysym == XKB_KEY_m) || (keysym == XKB_KEY_M))
    {
        if (isPressed)
        {
            pWindow->input.shadingModePressed = true;
        }
    }
    else if ((keysym == XKB_KEY_p) || (keysym == XKB_KEY_P))
    {
        if (isPressed)
        {
            pWindow->input.shadowProbePressed = true;
        }
    }
    else if (keysym == XKB_KEY_F1)
    {
        if (isPressed)
        {
            pWindow->input.debugTextTogglePressed = true;
        }
    }
    else if (keysym == XKB_KEY_F2)
    {
        if (isPressed)
        {
            pWindow->input.debugUiTogglePressed = true;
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
    setPointerPos(pWindow, surfaceX, surfaceY);
}

static void onPointerLeave(void *pData, wl_pointer *pPointer, u32 serial, wl_surface *pSurface)
{
    PlatformWindow *pWindow = asWindow(pData);
    pWindow->input.pointerInside = false;
    releasePointerButtons(pWindow);
}

static void onPointerMotion(void *pData, wl_pointer *pPointer, u32 timeMs, wl_fixed_t surfaceX, wl_fixed_t surfaceY)
{
    PlatformWindow *pWindow = asWindow(pData);
    setPointerPos(pWindow, surfaceX, surfaceY);
}

static void onPointerButton(void *pData, wl_pointer *pPointer, u32 serial, u32 timeMs, u32 button, u32 state)
{
    PlatformWindow *pWindow = asWindow(pData);
    const bool isPressed = (state == WL_POINTER_BUTTON_STATE_PRESSED);
    if (button == BTN_LEFT)
    {
        pWindow->input.leftButtonDown = isPressed;
    }
    else if (button == BTN_MIDDLE)
    {
        pWindow->input.middleButtonDown = isPressed;
    }
    else if (button == BTN_RIGHT)
    {
        pWindow->input.rightButtonDown = isPressed;
    }
}

static void onPointerAxis(void *pData, wl_pointer *pPointer, u32 timeMs, u32 axis, wl_fixed_t value)
{
    PlatformWindow *pWindow = asWindow(pData);
    if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL)
    {
        pWindow->input.scrollDelta += static_cast<f32>(wl_fixed_to_double(value));
    }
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

    if (stringEquals(pInterface, wl_compositor_interface.name))
    {
        const u32 bindVersion = (version < 6u) ? version : 6u;
        pWindow->pCompositor = static_cast<wl_compositor*>(
            wl_registry_bind(pRegistry, name, &wl_compositor_interface, bindVersion)
        );
    }
    else if (stringEquals(pInterface, xdg_wm_base_interface.name))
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
    else if (stringEquals(pInterface, zxdg_decoration_manager_v1_interface.name))
    {
        pWindow->pDecorationManager = static_cast<zxdg_decoration_manager_v1*>(
            wl_registry_bind(pRegistry, name, &zxdg_decoration_manager_v1_interface, 1u)
        );
    }
    else if (stringEquals(pInterface, wl_seat_interface.name))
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
    if ((pDesc == nullptr) || (pOutWindow == nullptr) || (pDesc->extent.x == 0u) || (pDesc->extent.y == 0u))
    {
        return PlatformResult::InvalidArgument;
    }

    pOutWindow->extent = pDesc->extent;
    pOutWindow->logicalExtent = pDesc->extent;
    pOutWindow->bufferScale = 1u;
    pOutWindow->hasCompositorSize = false;
    pOutWindow->shouldClose = false;
    pOutWindow->isConfigured = false;
    pOutWindow->hasPendingSize = false;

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

static bool failDisplayConnection(PlatformWindow *pWindow)
{
    platformLogError("Wayland display connection failed.");
    pWindow->shouldClose = true;
    return false;
}

bool platformPumpEvents(PlatformWindow *pWindow)
{
    if ((pWindow == nullptr) || (pWindow->pDisplay == nullptr))
    {
        return false;
    }

    pWindow->input.vsyncTogglePressed = false;
    pWindow->input.cameraResetPressed = false;
    pWindow->input.shadingModePressed = false;
    pWindow->input.shadowProbePressed = false;
    pWindow->input.debugTextTogglePressed = false;
    pWindow->input.debugUiTogglePressed = false;
    pWindow->input.scrollDelta = 0.0f;

    while (wl_display_prepare_read(pWindow->pDisplay) != 0)
    {
        if (wl_display_dispatch_pending(pWindow->pDisplay) < 0)
        {
            return failDisplayConnection(pWindow);
        }
    }

    if ((wl_display_flush(pWindow->pDisplay) < 0) && (errno != EAGAIN))
    {
        wl_display_cancel_read(pWindow->pDisplay);
        return failDisplayConnection(pWindow);
    }

    pollfd descriptor{};
    descriptor.fd = wl_display_get_fd(pWindow->pDisplay);
    descriptor.events = POLLIN;

    const i32 pollResult = poll(&descriptor, 1u, 0);
    if ((pollResult > 0) && ((descriptor.revents & POLLIN) != 0))
    {
        if (wl_display_read_events(pWindow->pDisplay) < 0)
        {
            return failDisplayConnection(pWindow);
        }
    }
    else
    {
        wl_display_cancel_read(pWindow->pDisplay);
    }

    if (wl_display_dispatch_pending(pWindow->pDisplay) < 0)
    {
        return failDisplayConnection(pWindow);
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
    native.extent = pWindow->extent;
    return native;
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

PlatformResult platformGetFileSize(const char *pPath, u64 *pOutSizeBytes)
{
    if ((pPath == nullptr) || (pOutSizeBytes == nullptr))
    {
        return PlatformResult::InvalidArgument;
    }

    struct stat fileStat{};
    if ((stat(pPath, &fileStat) != 0) || !S_ISREG(fileStat.st_mode))
    {
        return PlatformResult::IoError;
    }

    *pOutSizeBytes = static_cast<u64>(fileStat.st_size);
    return PlatformResult::Success;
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
    const u64 baseAddress = toAddress(pDstBuffer);
    const u64 leadingPadBytes = alignUp64(baseAddress, safeAlign) - baseAddress;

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

PlatformResult platformReadFileRange(const char *pPath, u64 offsetBytes, void *pDst, u64 sizeBytes)
{
    if ((pPath == nullptr) || (pDst == nullptr))
    {
        return PlatformResult::InvalidArgument;
    }

    const i32 fd = open(pPath, O_RDONLY);
    if (fd < 0)
    {
        return PlatformResult::IoError;
    }

    u8 *pDstBytes = static_cast<u8*>(pDst);
    u64 readBytes = 0u;
    while (readBytes < sizeBytes)
    {
        const isize result = pread(fd, pDstBytes + readBytes, static_cast<usize>(sizeBytes - readBytes),
                                   static_cast<off_t>(offsetBytes + readBytes));
        if ((result < 0) && (errno == EINTR))
        {
            continue;
        }
        if (result <= 0)
        {
            break;
        }
        readBytes += static_cast<u64>(result);
    }

    close(fd);
    return (readBytes == sizeBytes) ? PlatformResult::Success : PlatformResult::IoError;
}

PlatformResult platformCreateDirWatch(const char *const *ppDirPaths, u32 dirCount, PlatformDirWatch *pOutWatch)
{
    if ((ppDirPaths == nullptr) || (pOutWatch == nullptr))
    {
        return PlatformResult::InvalidArgument;
    }

    pOutWatch->hInotify = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (pOutWatch->hInotify < 0)
    {
        return PlatformResult::PlatformError;
    }

    // Cookers publish files with rename(), so a move is the only event that guarantees complete contents.
    u32 watchedCount = 0u;
    for (u32 i = 0u; i < dirCount; i += 1u)
    {
        if (inotify_add_watch(pOutWatch->hInotify, ppDirPaths[i], IN_MOVED_TO | IN_ONLYDIR) >= 0)
        {
            watchedCount += 1u;
        }
    }

    if (watchedCount == 0u)
    {
        platformDestroyDirWatch(pOutWatch);
        return PlatformResult::IoError;
    }
    return PlatformResult::Success;
}

void platformDestroyDirWatch(PlatformDirWatch *pWatch)
{
    if ((pWatch == nullptr) || (pWatch->hInotify < 0))
    {
        return;
    }

    close(pWatch->hInotify);
    pWatch->hInotify = -1;
    pWatch->eventOffsetBytes = 0u;
    pWatch->eventSizeBytes = 0u;
}

bool platformNextChangedFile(PlatformDirWatch *pWatch, char *pOutFileName, u32 fileNameCapacity)
{
    if ((pWatch == nullptr) || (pWatch->hInotify < 0))
    {
        return false;
    }

    while (true)
    {
        if (pWatch->eventOffsetBytes >= pWatch->eventSizeBytes)
        {
            const isize result = read(pWatch->hInotify, pWatch->eventBytes, sizeof(pWatch->eventBytes));
            if (result <= 0)
            {
                return false;
            }
            pWatch->eventOffsetBytes = 0u;
            pWatch->eventSizeBytes = static_cast<u32>(result);
        }

        const inotify_event *pEvent = asInotifyEvent(pWatch->eventBytes + pWatch->eventOffsetBytes);
        pWatch->eventOffsetBytes += static_cast<u32>(sizeof(inotify_event)) + pEvent->len;

        if ((pEvent->mask & IN_IGNORED) != 0u)
        {
            platformLogError("A watched directory was removed; restart to watch it again.");
        }
        else if ((pEvent->mask & IN_Q_OVERFLOW) != 0u)
        {
            stringCopyBounded(pOutFileName, fileNameCapacity, "");
            return true;
        }
        else if (pEvent->len > 0u)
        {
            stringCopyBounded(pOutFileName, fileNameCapacity, pEvent->name);
            return true;
        }
    }
}

// The kernel pads events, so each one starts aligned within the aligned read buffer.
static const inotify_event *asInotifyEvent(const u8 *pBytes)
{
    return reinterpret_cast<const inotify_event*>(pBytes);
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
    deadline.tv_nsec = static_cast<i64>(targetTimeNs % NanosPerSecond);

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
