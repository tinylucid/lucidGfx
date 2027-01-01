#pragma once

#include "runtime/src/arena.h"
#include "runtime/src/platform.h"
#include "shared/baseTypes.h"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>


constexpr u32 GfxTimestampSlots = 4u;
constexpr u32 GfxTimestampsPerSlot = 16u;
constexpr u32 GfxMaxTextureMips = 13u; // 4096x4096.

struct GfxDevice;
struct GfxCommandPool;
struct GfxCommandBuffer;
struct GfxRenderView;
struct GfxPso;
struct GfxTimelineSemaphore;
struct GfxGpuHeapOwner;

enum class GfxMemoryType : u32
{
    CpuVisible = 0u, // In VRAM and write-combined: fast to write, but very slow to read.
    GpuOnly = 1u,
    CpuCached = 2u // In system memory, to read results of the GPU. Copy to it instead of writing from shaders.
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
    R32Uint = 5u,
    Rgba16Float = 6u,
    R32Float = 7u,
    Bc7Unorm = 8u,
    Bc7Srgb = 9u,
    D16Unorm = 10u,
    Undefined = 11u,
    Count = 12u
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

enum GfxTextureUsage : u32
{
    GfxTextureUsageColorTarget = 1u << 0u,
    GfxTextureUsageDepthTarget = 1u << 1u,
    GfxTextureUsageSampled = 1u << 2u,
    GfxTextureUsageStorage = 1u << 3u,
    GfxTextureUsageBlitSource = 1u << 4u,
    GfxTextureUsageCopyTarget = 1u << 5u
};

// Bitmask of the work a barrier waits for or protects.
enum GfxStage : u32
{
    GfxStageIndirect = 1u << 0u,
    GfxStageCompute = 1u << 1u,
    GfxStageGeometry = 1u << 2u,
    GfxStageRaster = 1u << 3u, // Color and depth attachment access.
    GfxStageBlit = 1u << 4u,
    GfxStageHost = 1u << 5u,
    GfxStageAll = 1u << 6u,
    GfxStageCopy = 1u << 7u,
    GfxStageFragment = 1u << 8u
};

// Index into the global sampler heap, for SamplerDescriptorHeap in shaders.
enum class GfxSampler : u32
{
    AnisotropicRepeat = 0u,
    PointClamp = 1u,
    Count = 2u
};

struct GfxTextureDesc
{
    GfxFormat format;
    glm::uvec2 extent;
    u32 mipCount; // 0 means 1. At most GfxMaxTextureMips.
    u32 usage; // GfxTextureUsage bitmask.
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
    Arena *pArena; // Holds the device, which must be destroyed before the arena.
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
};

struct GfxColorAttachment
{
    GfxRenderView *pRenderView;
    GfxLoadOp load;
    GfxStoreOp store;
    glm::vec4 clear;
    glm::uvec4 clearUint; // Used instead of clear by integer formats.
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
    u32 colorCount; // 0 to draw only depth.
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

// Records the initial layout transition; the contents are undefined. Textures never change layout afterwards, so all
// other synchronization uses gfxBarrier.
[[nodiscard]] GfxRenderView *gfxCreateTexture(GfxDevice *pDevice, GfxCommandBuffer *pCommands,
                                              const GfxTextureDesc *pDesc);
void gfxDestroyTexture(GfxRenderView *pTexture);
// Copies one whole mip of tightly packed texels. The offset must be a multiple of 16.
void gfxCopyHeapToTexture(GfxCommandBuffer *pCommands, const GfxRenderView *pDst, u32 mip, const GfxGpuHeap *pSrc,
                          u64 srcOffsetBytes);
// Indices into the global descriptor heap, for ResourceDescriptorHeap in shaders. The sampled descriptor covers all
// mips. Storage descriptors cover one mip each and are consecutive.
[[nodiscard]] u32 gfxGetSampledIndex(const GfxRenderView *pTexture);
[[nodiscard]] u32 gfxGetStorageIndex(const GfxRenderView *pTexture, u32 mip);

// Makes writes of srcStages visible to dstStages. Both are GfxStage bitmasks.
void gfxBarrier(GfxCommandBuffer *pCommands, u32 srcStages, u32 dstStages);
// Copies the whole texture with format conversion. Both must have the same extent.
void gfxBlit(GfxCommandBuffer *pCommands, const GfxRenderView *pSrc, const GfxRenderView *pDst);

// Names the commands in between for GPU profilers and debuggers (RGP, RenderDoc). Labels can be nested.
void gfxBeginLabel(GfxCommandBuffer *pCommands, const char *pName);
void gfxEndLabel(GfxCommandBuffer *pCommands);

// GPU timestamps, one slot per frame in flight. A timestamp is taken once all commands before it have finished, so the
// difference between two of them is the time of the passes in between.
// Resetting must precede every reuse of a slot, and the GPU must have finished the frame that used it.
void gfxResetTimestamps(GfxDevice *pDevice, u32 slotIndex);
void gfxWriteTimestamp(GfxCommandBuffer *pCommands, u32 slotIndex, u32 timestampIndex);
// Reads the first timestamps of a slot, relative to its first one. Returns false if any of them was not written.
[[nodiscard]] bool gfxReadTimestampsNs(const GfxDevice *pDevice, u32 slotIndex, u32 timestampCount, u64 *pOutTimesNs);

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
[[nodiscard]] GfxPso *gfxCreateComputePso(GfxDevice *pDevice, const GfxShaderStage *pStage);
void gfxDestroyPso(GfxPso *pPso);
void gfxBindPso(GfxCommandBuffer *pCommands, const GfxPso *pPso);
// rootAddress is the BDA of the pass params (0 for none).
void gfxDraw(GfxCommandBuffer *pCommands, u64 rootAddress, u32 vertexCount,
             u32 instanceCount, u32 firstVertex, u32 firstInstance);
// The group counts are read from three u32 at argsOffsetBytes.
void gfxDrawMeshTasksIndirect(GfxCommandBuffer *pCommands, u64 rootAddress, const GfxGpuHeap *pArgsHeap,
                              u64 argsOffsetBytes);
void gfxDispatch(GfxCommandBuffer *pCommands, u64 rootAddress, glm::uvec3 groupCount);
// The group counts are read from three u32 at argsOffsetBytes.
void gfxDispatchIndirect(GfxCommandBuffer *pCommands, u64 rootAddress, const GfxGpuHeap *pArgsHeap,
                         u64 argsOffsetBytes);
