#pragma once

#include "runtime/src/platform.h"
#include "shared/baseTypes.h"


struct GfxDevice;
struct GfxCommandPool;
struct GfxCommandBuffer;
struct GfxRenderView;
struct GfxPso;
struct GfxTimelineSemaphore;
struct GfxGpuHeapOwner;

enum class GfxMemoryType : u32
{
    CpuVisible = 0u,
    GpuOnly = 1u
};

struct GfxGpuHeap
{
    u8 *pCpu;
    u64 gpuAddress;
    u64 sizeBytes;
    GfxGpuHeapOwner *pOwner;
};

enum class GfxResult : u32
{
    Success = 0u,
    Unsupported = 1u,
    DeviceLost = 2u,
    DriverError = 3u,
    OutOfMemory = 4u,
    InvalidArgument = 5u,
    InvalidAsset = 6u
};

enum class GfxFormat : u32
{
    Bgra8Srgb = 0u,
    Bgra8Unorm = 1u,
    Rgba8Srgb = 2u,
    Rgba8Unorm = 3u,
    D32Float = 4u,
    Rg32Uint = 5u,
    Undefined = 6u
};

enum class GfxLoadOp : u32
{
    Load = 0u,
    Clear = 1u,
    Discard = 2u
};

enum class GfxStoreOp : u32
{
    Store = 0u,
    Discard = 1u
};

enum class GfxCullMode : u32
{
    None = 0u,
    Clockwise = 1u,
    CounterClockwise = 2u
};

enum class GfxPresentMode : u32
{
    Vsync = 0u,
    Mailbox = 1u,
    Immediate = 2u
};

struct GfxUint2
{
    u32 x;
    u32 y;
};

struct GfxUint3
{
    u32 x;
    u32 y;
    u32 z;
};

struct GfxClearColor
{
    f32 r;
    f32 g;
    f32 b;
    f32 a;
};

struct GfxViewport
{
    f32 x;
    f32 y;
    f32 width;
    f32 height;
    f32 minDepth;
    f32 maxDepth;
};

struct GfxScissor
{
    i32 x;
    i32 y;
    u32 width;
    u32 height;
};

struct GfxDeviceDesc
{
    const PlatformNativeWindow *pNativeWindow;
    GfxFormat swapchainFormat;
    u32 desiredSwapchainImageCount;
    bool vsync;
    bool enableValidation;
};

struct GfxDeviceInit
{
    GfxDevice *pDevice;
    GfxResult result;
};

struct GfxDeviceCaps
{
    char deviceName[256];
    u32 queueCount;
    u32 maxPushDataSize;
    f32 timestampPeriodNs;
    bool supportsShaderObject;
    bool supportsMeshShader;
    bool supportsDescriptorHeap;
    bool supportsIndirectMeshDraw;
};

struct GfxTimelinePoint
{
    GfxTimelineSemaphore *pSemaphore;
    u64 value;
};

struct GfxSubmitDesc
{
    GfxCommandBuffer *const *ppCommands;
    u32 commandCount;
    const GfxTimelinePoint *pWaits;
    u32 waitCount;
    GfxTimelinePoint completion;
};

struct GfxSwapchainFrame
{
    GfxRenderView *pRenderView;
    GfxUint2 extent;
};

struct GfxShaderStage
{
    const u8 *pBlobBytes;
    u64 blobSizeBytes;
};

struct GfxColorTargetDesc
{
    GfxFormat format;
    u8 writeMask;
    bool alphaBlend;
};

struct GfxGraphicsPsoDesc
{
    GfxShaderStage vertex;
    GfxShaderStage fragment;
    const GfxColorTargetDesc *pColorTargets;
    u32 colorTargetCount;
    GfxFormat depthFormat;
    GfxCullMode cullMode;
    u32 pushDataSizeBytes;
};

struct GfxColorAttachment
{
    GfxRenderView *pRenderView;
    GfxLoadOp load;
    GfxStoreOp store;
    GfxClearColor clear;
};

struct GfxRenderingDesc
{
    const GfxColorAttachment *pColors;
    u32 colorCount;
};

[[nodiscard]] GfxDeviceInit gfxCreateDevice(const GfxDeviceDesc *pDesc);
void gfxDestroyDevice(GfxDevice *pDevice);
[[nodiscard]] const GfxDeviceCaps *gfxGetDeviceCaps(const GfxDevice *pDevice);
[[nodiscard]] GfxUint2 gfxGetDrawableExtent(GfxDevice *pDevice, const PlatformNativeWindow *pNativeWindow);
[[nodiscard]] u32 gfxGetSwapchainImageCount(const GfxDevice *pDevice);
[[nodiscard]] GfxResult gfxSetPresentMode(GfxDevice *pDevice, GfxPresentMode mode);
[[nodiscard]] GfxResult gfxSetSwapchainVsync(GfxDevice *pDevice, bool enabled);
void gfxWaitIdle(GfxDevice *pDevice);

[[nodiscard]] GfxGpuHeap gfxCreateGpuHeap(GfxDevice *pDevice, u64 sizeBytes, GfxMemoryType memoryType);
void gfxDestroyGpuHeap(GfxGpuHeap *pHeap);

void gfxBeginGpuTimer(GfxCommandBuffer *pCommands, u32 slotIndex);
void gfxEndGpuTimer(GfxCommandBuffer *pCommands, u32 slotIndex);
[[nodiscard]] u64 gfxReadGpuTimeNs(const GfxDevice *pDevice, u32 slotIndex);

[[nodiscard]] GfxTimelineSemaphore *gfxCreateTimelineSemaphore(GfxDevice *pDevice, u64 initialValue);
void gfxDestroyTimelineSemaphore(GfxTimelineSemaphore *pSemaphore);
[[nodiscard]] u64 gfxTimelineCompletedValue(const GfxTimelineSemaphore *pSemaphore);
void gfxWaitTimeline(GfxTimelinePoint point);

[[nodiscard]] GfxCommandPool *gfxCreateCommandPool(GfxDevice *pDevice);
void gfxDestroyCommandPool(GfxCommandPool *pPool);
void gfxResetCommandPool(GfxCommandPool *pPool);
[[nodiscard]] GfxCommandBuffer *gfxBeginCommands(GfxCommandPool *pPool);
void gfxEndCommands(GfxCommandBuffer *pCommands);

[[nodiscard]] GfxSwapchainFrame gfxAcquire(GfxCommandBuffer *pCommands, const PlatformNativeWindow *pNativeWindow);
void gfxSubmitAndPresent(GfxDevice *pDevice, const GfxSubmitDesc *pDesc);

void gfxBeginRendering(GfxCommandBuffer *pCommands, const GfxRenderingDesc *pDesc);
void gfxEndRendering(GfxCommandBuffer *pCommands);
void gfxSetViewport(GfxCommandBuffer *pCommands, const GfxViewport *pViewport);
void gfxSetScissor(GfxCommandBuffer *pCommands, const GfxScissor *pScissor);

[[nodiscard]] GfxPso *gfxCreateGraphicsPso(GfxDevice *pDevice, const GfxGraphicsPsoDesc *pDesc);
void gfxDestroyPso(GfxPso *pPso);
void gfxBindPso(GfxCommandBuffer *pCommands, const GfxPso *pPso);
void gfxDraw(GfxCommandBuffer *pCommands, const void *pRoot, u32 vertexCount,
             u32 instanceCount, u32 firstVertex, u32 firstInstance);
