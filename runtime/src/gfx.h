#pragma once

#include "runtime/src/platform.h"
#include "shared/baseTypes.h"

#include <glm/vec2.hpp>
#include <glm/vec4.hpp>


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
    Undefined = 6u,
    Count = 7u
};

enum class GfxLoadOp : u32
{
    Load = 0u,
    Clear = 1u,
    Discard = 2u,
    Count = 3u
};

enum class GfxStoreOp : u32
{
    Store = 0u,
    Discard = 1u,
    Count = 2u
};

enum class GfxCullMode : u32
{
    None = 0u,
    Clockwise = 1u,
    CounterClockwise = 2u,
    Count = 3u
};

enum class GfxPresentMode : u32
{
    Vsync = 0u,
    Mailbox = 1u,
    Immediate = 2u,
    Count = 3u
};

// Depth is reverse-Z: 1 at the near plane, 0 at infinity, and nearer fragments compare greater.
enum class GfxDepthMode : u32
{
    Disabled = 0u,
    ReadOnly = 1u,
    ReadWrite = 2u,
    Count = 3u
};

struct GfxViewport
{
    glm::vec2 origin;
    glm::vec2 extent;
    glm::vec2 depthRange;
};

struct GfxScissor
{
    glm::ivec2 offset;
    glm::uvec2 extent;
};

struct GfxDeviceDesc
{
    const PlatformNativeWindow *pNativeWindow;
    GfxFormat swapchainFormat;
    GfxPresentMode presentMode;
    u32 desiredSwapchainImageCount;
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
    u32 maxMeshTaskGroupCount;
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

// Success with a null pRenderView means no image is available this frame (e.g. minimized or mid-resize).
struct GfxSwapchainFrame
{
    GfxRenderView *pRenderView;
    glm::uvec2 extent;
    GfxResult result;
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

// Set either vertex or mesh, not both.
struct GfxGraphicsPsoDesc
{
    GfxShaderStage vertex;
    GfxShaderStage mesh;
    GfxShaderStage fragment;
    const GfxColorTargetDesc *pColorTargets;
    u32 colorTargetCount;
    GfxDepthMode depthMode;
    GfxCullMode cullMode;
    u32 pushDataSizeBytes;
};

struct GfxColorAttachment
{
    GfxRenderView *pRenderView;
    GfxLoadOp load;
    GfxStoreOp store;
    glm::vec4 clear;
};

struct GfxDepthAttachment
{
    GfxRenderView *pRenderView;
    GfxLoadOp load;
    GfxStoreOp store;
    f32 clear;
};

struct GfxRenderingDesc
{
    const GfxColorAttachment *pColors;
    u32 colorCount;
    const GfxDepthAttachment *pDepth; // Null when no depth buffer is used.
};

[[nodiscard]] GfxDeviceInit gfxCreateDevice(const GfxDeviceDesc *pDesc);
void gfxDestroyDevice(GfxDevice *pDevice);
[[nodiscard]] const GfxDeviceCaps *gfxGetDeviceCaps(const GfxDevice *pDevice);
[[nodiscard]] u32 gfxGetSwapchainImageCount(const GfxDevice *pDevice);
[[nodiscard]] GfxResult gfxSetPresentMode(GfxDevice *pDevice, GfxPresentMode mode);
void gfxWaitIdle(GfxDevice *pDevice);

[[nodiscard]] GfxGpuHeap gfxCreateGpuHeap(GfxDevice *pDevice, u64 sizeBytes, GfxMemoryType memoryType);
void gfxDestroyGpuHeap(GfxGpuHeap *pHeap);
// The copied data is visible to all later commands on the device queue.
void gfxCopyGpuHeap(GfxCommandBuffer *pCommands, const GfxGpuHeap *pDst, u64 dstOffsetBytes,
                    const GfxGpuHeap *pSrc, u64 srcOffsetBytes, u64 sizeBytes);

[[nodiscard]] GfxRenderView *gfxCreateDepthTarget(GfxDevice *pDevice, glm::uvec2 extent);
void gfxDestroyDepthTarget(GfxRenderView *pRenderView);

void gfxBeginGpuTimer(GfxCommandBuffer *pCommands, u32 slotIndex);
void gfxEndGpuTimer(GfxCommandBuffer *pCommands, u32 slotIndex);
[[nodiscard]] u64 gfxReadGpuTimeNs(const GfxDevice *pDevice, u32 slotIndex);

[[nodiscard]] GfxTimelineSemaphore *gfxCreateTimelineSemaphore(GfxDevice *pDevice, u64 initialValue);
void gfxDestroyTimelineSemaphore(GfxTimelineSemaphore *pSemaphore);
void gfxWaitTimeline(GfxTimelinePoint point);

[[nodiscard]] GfxCommandPool *gfxCreateCommandPool(GfxDevice *pDevice);
void gfxDestroyCommandPool(GfxCommandPool *pPool);
void gfxResetCommandPool(GfxCommandPool *pPool);
[[nodiscard]] GfxCommandBuffer *gfxBeginCommands(GfxCommandPool *pPool);
void gfxEndCommands(GfxCommandBuffer *pCommands);

[[nodiscard]] GfxSwapchainFrame gfxAcquire(GfxCommandBuffer *pCommands, const PlatformNativeWindow *pNativeWindow);
// Submits work that does not touch the swapchain.
[[nodiscard]] GfxResult gfxSubmit(GfxDevice *pDevice, const GfxSubmitDesc *pDesc);
// Success with *pOutPresented == false means the work was submitted but the swapchain is out of date.
[[nodiscard]] GfxResult gfxSubmitAndPresent(GfxDevice *pDevice, const GfxSubmitDesc *pDesc, bool *pOutPresented);

void gfxBeginRendering(GfxCommandBuffer *pCommands, const GfxRenderingDesc *pDesc);
void gfxEndRendering(GfxCommandBuffer *pCommands);
void gfxSetViewport(GfxCommandBuffer *pCommands, const GfxViewport *pViewport);
void gfxSetScissor(GfxCommandBuffer *pCommands, const GfxScissor *pScissor);

[[nodiscard]] GfxPso *gfxCreateGraphicsPso(GfxDevice *pDevice, const GfxGraphicsPsoDesc *pDesc);
void gfxDestroyPso(GfxPso *pPso);
void gfxBindPso(GfxCommandBuffer *pCommands, const GfxPso *pPso);
// rootAddress is the BDA of the pass params (0 for none).
void gfxDraw(GfxCommandBuffer *pCommands, u64 rootAddress, u32 vertexCount,
             u32 instanceCount, u32 firstVertex, u32 firstInstance);
// groupCount must not exceed GfxDeviceCaps::maxMeshTaskGroupCount.
void gfxDrawMeshTasks(GfxCommandBuffer *pCommands, u64 rootAddress, u32 groupCount);
