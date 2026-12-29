#pragma once

#include "shared/baseTypes.h"

#include <glm/vec2.hpp>


struct PlatformWindowDesc
{
    const char *pTitle;
    glm::uvec2 extent;
};

struct PlatformNativeWindow
{
    void *pDisplay;
    void *pWaylandSurface;
    glm::uvec2 extent;
};

struct PlatformInputState
{
    glm::vec2 pointerPos;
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
