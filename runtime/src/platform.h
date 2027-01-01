#pragma once

#include "shared/baseTypes.h"

#include <glm/vec2.hpp>


struct PlatformWindow;
struct PlatformDirWatch;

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
    glm::vec2 pointerPos; // Physical pixels, like the window extent.
    f32 scrollDelta;      // Since the last pump; positive scrolls down. One wheel notch is about 15.
    bool leftButtonDown;
    bool middleButtonDown;
    bool rightButtonDown;
    bool pointerInside;
    bool forwardKeyDown; // The keys at the places of W, S, A and D on a US keyboard, whatever the layout.
    bool backKeyDown;
    bool leftKeyDown;
    bool rightKeyDown;
    bool escapePressed;
    bool vsyncTogglePressed;
    bool cameraResetPressed;
    bool shadingModePressed;
    bool shadowProbePressed;
    bool debugTextTogglePressed;
    bool debugUiTogglePressed;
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
[[nodiscard]] PlatformInputState platformGetInputState(const PlatformWindow *pWindow);

[[nodiscard]] void *platformMemoryAlloc(u64 sizeBytes);
void platformMemoryFree(void *pPtr, u64 sizeBytes);

[[nodiscard]] PlatformResult platformGetFileSize(const char *pPath, u64 *pOutSizeBytes);
[[nodiscard]] PlatformResult platformReadEntireFile(const char *pPath, void *pDstBuffer, u64 dstCapacityBytes,
                                                    u64 alignment, u8 **ppOutData, u64 *pOutSizeBytes);

// Reads exactly sizeBytes from the middle of a file.
[[nodiscard]] PlatformResult platformReadFileRange(const char *pPath, u64 offsetBytes, void *pDst, u64 sizeBytes);

// Reports files moved into the given directories. Succeeds if at least one directory can be watched.
[[nodiscard]] PlatformResult platformCreateDirWatch(const char *const *ppDirPaths, u32 dirCount,
                                                    PlatformDirWatch *pOutWatch);
void platformDestroyDirWatch(PlatformDirWatch *pWatch);
// Never blocks. Returns false once no change is pending. An empty name means that any file may have changed.
[[nodiscard]] bool platformNextChangedFile(PlatformDirWatch *pWatch, char *pOutFileName, u32 fileNameCapacity);

[[nodiscard]] u64 platformGetTimeNs();
void platformSleepUntilNs(u64 targetTimeNs);

void platformLogInfo(const char *pMessage);
void platformLogError(const char *pMessage);

// Stops debug builds at a programming error. Never for failures that can happen in a correct program.
#if defined(LUCID_DEBUG)
    #define ASSERT(condition) \
        do \
        { \
            if (!(condition)) \
            { \
                platformLogError("Assertion failed: " #condition); \
                __builtin_trap(); \
            } \
        } while (false)
#else
    #define ASSERT(condition) static_cast<void>(0)
#endif
