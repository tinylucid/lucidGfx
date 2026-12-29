#pragma once

#include "shared/baseTypes.h"


struct PlatformWindowDesc
{
    const char *pTitle;
    u32 width;
    u32 height;
};

struct PlatformNativeWindow
{
    void *pDisplay;
    void *pWaylandSurface;
    u32 width;
    u32 height;
};

struct PlatformInputState
{
    f32 pointerX;
    f32 pointerY;
    bool escapePressed;
    bool vsyncTogglePressed;
    bool pointerInside;
    bool reserved;
};

enum class PlatformResult : u32
{
    Success = 0u,
    InvalidArgument = 1u,
    PlatformError = 2u,
    OutOfMemory = 3u,
    IoError = 4u
};

#if defined(__linux__)
    #include "runtime/src/platform_linux.h"
#else
    #error "Unsupported platform."
#endif

[[nodiscard]] PlatformResult platformCreateWindow(const PlatformWindowDesc *pDesc, PlatformWindow *pOutWindow);
void platformDestroyWindow(PlatformWindow *pWindow);
[[nodiscard]] bool platformPumpEvents(PlatformWindow *pWindow);
[[nodiscard]] PlatformNativeWindow platformGetNativeWindow(const PlatformWindow *pWindow);
[[nodiscard]] bool platformConsumeResizeFlag(PlatformWindow *pWindow);
[[nodiscard]] PlatformInputState platformGetInputState(const PlatformWindow *pWindow);

[[nodiscard]] void *platformMemoryAlloc(u64 sizeBytes);
void platformMemoryFree(void *pPtr, u64 sizeBytes);

[[nodiscard]] PlatformResult platformReadEntireFile(const char *pPath, void *pDstBuffer, u64 dstCapacityBytes,
                                                    u64 alignment, u8 **ppOutData, u64 *pOutSizeBytes);

[[nodiscard]] u64 platformGetTimeNs();
void platformSleepUntilNs(u64 targetTimeNs);

void platformLogInfo(const char *pMessage);
void platformLogError(const char *pMessage);
