#include "runtime/src/gfx.h"
#include "runtime/src/stringUtil.h"

#include <glm/common.hpp>
#include <volk.h>


static constexpr u32 MaxSwapchainImages = 8u;
static constexpr u32 MaxRetiredSwapchains = 8u;
static constexpr u32 MaxPresentContexts = 4u;
static constexpr u32 MaxCommandBuffersPerPool = 8u;
static constexpr u32 MaxColorAttachments = 8u;
static constexpr u32 MaxGpuHeaps = 64u;
static constexpr u32 MaxTimelineSemaphores = 16u;
static constexpr u32 MaxCommandPools = 16u;
static constexpr u32 MaxPsos = 64u;
static constexpr u32 MaxTextures = 2048u;
static constexpr u32 DescriptorsPerTexture = 1u + GfxMaxTextureMips; // Sampled, then storage for every mip.
static constexpr u32 MaxDescriptors = MaxTextures * DescriptorsPerTexture;
static constexpr u32 SamplerCount = static_cast<u32>(GfxSampler::Count);
static constexpr f32 MaxAnisotropy = 8.0f;
static constexpr u32 MaxDeviceExtensions = 512u;
static constexpr u32 MaxInstanceExtensions = 128u;
static constexpr u32 MaxInstanceLayers = 64u;
static constexpr u32 MaxPhysicalDevices = 16u;
static constexpr u32 MaxQueueFamilies = 32u;
static constexpr u32 MaxSurfaceFormats = 256u;
static constexpr u32 MaxPresentModes = 16u;
static constexpr u32 MaxSubmitWaits = 8u;
static constexpr u32 PresentModePreferenceCount = 2u;
static constexpr u32 InvalidMemoryTypeIndex = 0xFFFFFFFFu;
static constexpr u64 InfiniteTimeoutNs = 0xFFFFFFFFFFFFFFFFull;

static constexpr VkShaderStageFlagBits StageFlagLut[static_cast<u32>(AssetShaderStage::Count)] =
{
    VK_SHADER_STAGE_VERTEX_BIT,
    VK_SHADER_STAGE_MESH_BIT_EXT,
    VK_SHADER_STAGE_FRAGMENT_BIT,
    VK_SHADER_STAGE_COMPUTE_BIT
};

static constexpr VkFormat FormatLut[static_cast<u32>(GfxFormat::Count)] =
{
    VK_FORMAT_B8G8R8A8_SRGB,
    VK_FORMAT_B8G8R8A8_UNORM,
    VK_FORMAT_R8G8B8A8_SRGB,
    VK_FORMAT_R8G8B8A8_UNORM,
    VK_FORMAT_D32_SFLOAT,
    VK_FORMAT_R32_UINT,
    VK_FORMAT_R16G16B16A16_SFLOAT,
    VK_FORMAT_R32_SFLOAT,
    VK_FORMAT_BC7_UNORM_BLOCK,
    VK_FORMAT_BC7_SRGB_BLOCK,
    VK_FORMAT_D16_UNORM,
    VK_FORMAT_UNDEFINED
};

static constexpr VkAttachmentLoadOp LoadOpLut[static_cast<u32>(GfxLoadOp::Count)] =
{
    VK_ATTACHMENT_LOAD_OP_LOAD,
    VK_ATTACHMENT_LOAD_OP_CLEAR,
    VK_ATTACHMENT_LOAD_OP_DONT_CARE
};

static constexpr VkAttachmentStoreOp StoreOpLut[static_cast<u32>(GfxStoreOp::Count)] =
{
    VK_ATTACHMENT_STORE_OP_STORE,
    VK_ATTACHMENT_STORE_OP_DONT_CARE
};

// Front face is VK_FRONT_FACE_COUNTER_CLOCKWISE, so CW faces are back and CCW faces are front.
static constexpr VkCullModeFlags CullModeLut[static_cast<u32>(GfxCullMode::Count)] =
{
    VK_CULL_MODE_NONE,
    VK_CULL_MODE_BACK_BIT,
    VK_CULL_MODE_FRONT_BIT
};

// Tried in order; VK_PRESENT_MODE_FIFO_KHR is the guaranteed fallback.
static constexpr VkPresentModeKHR PresentModePreferenceLut[static_cast<u32>(GfxPresentMode::Count)]
                                                          [PresentModePreferenceCount] =
{
    { VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_FIFO_KHR },
    { VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR },
    { VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR }
};

// Indexed by the bit position in GfxTextureUsage.
static constexpr VkImageUsageFlags TextureUsageLut[] =
{
    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
    VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
    VK_IMAGE_USAGE_SAMPLED_BIT,
    VK_IMAGE_USAGE_STORAGE_BIT,
    VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
    VK_IMAGE_USAGE_TRANSFER_DST_BIT
};

struct GfxStageInfo
{
    VkPipelineStageFlags2 stages;
    VkAccessFlags2 reads;
    VkAccessFlags2 writes;
};

// Indexed by the bit position in GfxStage.
static constexpr GfxStageInfo StageInfoLut[] =
{
    { VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT, 0u },
    { VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
      VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT },
    { VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_MESH_SHADER_BIT_EXT,
      VK_ACCESS_2_SHADER_STORAGE_READ_BIT, 0u },
    { VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
          VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
      VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT },
    { VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT },
    { VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT, VK_ACCESS_2_HOST_WRITE_BIT },
    { VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT },
    { VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT },
    { VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
      VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, 0u }
};

struct GfxRenderView
{
    GfxDevice *pDevice = nullptr;
    VkDeviceMemory hMemory = VK_NULL_HANDLE;
    VkImage hImage = VK_NULL_HANDLE;
    VkImageView hImageView = VK_NULL_HANDLE;
    GfxFormat format = GfxFormat::Undefined;
    glm::uvec2 extent{ 0u, 0u };
    bool inUse = false;
};

struct GfxTimelineSemaphore
{
    GfxDevice *pDevice = nullptr;
    VkSemaphore hSemaphore = VK_NULL_HANDLE;
    bool inUse = false;
};

struct GfxGpuHeapOwner
{
    GfxDevice *pDevice = nullptr;
    VkBuffer hBuffer = VK_NULL_HANDLE;
    VkDeviceMemory hMemory = VK_NULL_HANDLE;
    u64 sizeBytes = 0u;
    bool isMapped = false;
    bool inUse = false;
};

struct GfxCommandBuffer
{
    GfxDevice *pDevice = nullptr;
    VkCommandBuffer hCommandBuffer = VK_NULL_HANDLE;
    const GfxPso *pActivePso = nullptr;
    u32 swapchainImageIndex = MaxSwapchainImages;
    bool hasAcquiredSwapchain = false;
    bool isRecording = false;
};

struct GfxCommandPool
{
    GfxDevice *pDevice = nullptr;
    VkCommandPool hPool = VK_NULL_HANDLE;
    GfxCommandBuffer buffers[MaxCommandBuffersPerPool];
    u32 nextBufferIndex = 0u;
    bool inUse = false;
};

struct GfxPso
{
    GfxDevice *pDevice = nullptr;
    VkShaderEXT hVertexShader = VK_NULL_HANDLE;
    VkShaderEXT hMeshShader = VK_NULL_HANDLE;
    VkShaderEXT hFragmentShader = VK_NULL_HANDLE;
    VkShaderEXT hComputeShader = VK_NULL_HANDLE;
    GfxDepthMode depthMode = GfxDepthMode::Disabled;
    GfxCullMode cullMode = GfxCullMode::None;
    u32 colorTargetCount = 0u;
    u8 writeMasks[MaxColorAttachments];
    bool alphaBlends[MaxColorAttachments];
    bool inUse = false;
};

struct GfxPresentContext
{
    VkSemaphore hImageAcquired = VK_NULL_HANDLE;
    u64 completionValue = 0u;
    bool isPending = false;
};

struct GfxRetiredSwapchain
{
    VkSwapchainKHR hSwapchain = VK_NULL_HANDLE;
    VkImageView hImageViews[MaxSwapchainImages];
    VkSemaphore hRenderFinished[MaxSwapchainImages];
    VkFence hImagePresentFence[MaxSwapchainImages];
    bool imagePresented[MaxSwapchainImages];
    u32 imageCount = 0u;
    u64 retireTimelineValue = 0u;
    u64 retireFrameIndex = 0u;
    bool inUse = false;
};

struct GfxSwapchain
{
    VkSwapchainKHR hSwapchain = VK_NULL_HANDLE;
    VkFormat vkFormat = VK_FORMAT_B8G8R8A8_SRGB;
    VkColorSpaceKHR vkColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
    GfxPresentMode requestedPresentMode = GfxPresentMode::Vsync;
    GfxFormat format = GfxFormat::Bgra8Srgb;
    glm::uvec2 extent{ 0u, 0u };
    u32 imageCount = 0u;
    u32 desiredImageCount = 3u;
    u32 acquiredImageIndex = MaxSwapchainImages;
    u32 activeContextIndex = 0u;
    u32 nextContextIndex = 0u;
    bool surfaceFormatCached = false;
    bool presentModeDirty = true;
    bool recreateRequired = false;
    bool acquired = false;
    VkImage hImages[MaxSwapchainImages];
    VkSemaphore hRenderFinished[MaxSwapchainImages];
    VkFence hImagePresentFence[MaxSwapchainImages];
    bool imagePresented[MaxSwapchainImages];
    u64 imageLastSubmitValue[MaxSwapchainImages];
    GfxRenderView views[MaxSwapchainImages];
    GfxPresentContext contexts[MaxPresentContexts];
    GfxRetiredSwapchain retired[MaxRetiredSwapchains];
    VkSemaphore hPresentTimeline = VK_NULL_HANDLE;
    u64 nextPresentValue = 0u;
    u64 frameCounter = 0u;
};

struct GfxDevice
{
    DISALLOW_COPY_AND_MOVE(GfxDevice);

    GfxDevice() = default;

    VkInstance hInstance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT hDebugMessenger = VK_NULL_HANDLE;
    VkSurfaceKHR hSurface = VK_NULL_HANDLE;
    VkPhysicalDevice hPhysicalDevice = VK_NULL_HANDLE;
    VkDevice hDevice = VK_NULL_HANDLE;
    VkQueue hQueue = VK_NULL_HANDLE;
    u32 queueFamilyIndex = 0u;
    bool hasSwapchainMaintenance1 = false;

    GfxDeviceCaps caps{};
    GfxSwapchain swapchain{};
    glm::uvec2 requestedExtent{ 0u, 0u };
    VkQueryPool hTimestampQueryPool = VK_NULL_HANDLE;

    GfxGpuHeapOwner gpuHeapPool[MaxGpuHeaps];
    GfxTimelineSemaphore timelinePool[MaxTimelineSemaphores];
    GfxCommandPool commandPoolStorage[MaxCommandPools];
    GfxPso psoPool[MaxPsos];
    GfxRenderView texturePool[MaxTextures];

    GfxGpuHeap descriptorHeap;
    u64 descriptorStrideBytes;
    u64 descriptorHeapReservedBytes;
    GfxGpuHeap samplerHeap;
    u64 samplerStrideBytes;
    u64 samplerHeapReservedBytes;
};

static void zeroBytes(void *pDst, usize byteCount)
{
    u8 *pBytes = static_cast<u8*>(pDst);
    for (usize i = 0u; i < byteCount; i += 1u)
    {
        pBytes[i] = 0u;
    }
}

// Reinterpret raw aligned asset blob bytes as AssetShaderHeader.
static const AssetShaderHeader *asShaderHeader(const u8 *pBytes)
{
    return reinterpret_cast<const AssetShaderHeader*>(pBytes);
}

static uptr ptrToUint(const void *pPtr)
{
    return reinterpret_cast<uptr>(pPtr);
}

static bool hasExtension(const VkExtensionProperties *pExts, u32 extCount, const char *pName)
{
    for (u32 i = 0u; i < extCount; i += 1u)
    {
        if (stringEquals(pExts[i].extensionName, pName))
        {
            return true;
        }
    }
    return false;
}

#if defined(LUCID_DEBUG)
static bool hasLayer(const VkLayerProperties *pLayers, u32 layerCount, const char *pName)
{
    for (u32 i = 0u; i < layerCount; i += 1u)
    {
        if (stringEquals(pLayers[i].layerName, pName))
        {
            return true;
        }
    }
    return false;
}

static VKAPI_ATTR VkBool32 VKAPI_CALL debugMessengerCallback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT messageTypes,
    const VkDebugUtilsMessengerCallbackDataEXT *pCallbackData,
    void *pUserData
)
{
    if ((pCallbackData != nullptr) && (pCallbackData->pMessage != nullptr))
    {
        platformLogError(pCallbackData->pMessage);
    }

    return VK_FALSE;
}
#endif

static GfxResult mapVkResult(VkResult vkResult)
{
    switch (vkResult)
    {
        case VK_SUCCESS:
            return GfxResult::Success;
        case VK_ERROR_OUT_OF_HOST_MEMORY:
        case VK_ERROR_OUT_OF_DEVICE_MEMORY:
        case VK_ERROR_TOO_MANY_OBJECTS:
            return GfxResult::OutOfMemory;
        case VK_ERROR_DEVICE_LOST:
            return GfxResult::DeviceLost;
        case VK_ERROR_EXTENSION_NOT_PRESENT:
        case VK_ERROR_LAYER_NOT_PRESENT:
        case VK_ERROR_FEATURE_NOT_PRESENT:
        case VK_ERROR_INCOMPATIBLE_DRIVER:
        case VK_ERROR_FORMAT_NOT_SUPPORTED:
            return GfxResult::Unsupported;
        default:
            return GfxResult::DriverError;
    }
}

static VkFormat toVkFormat(GfxFormat format)
{
    return FormatLut[static_cast<u32>(format)];
}

static GfxFormat fromVkFormat(VkFormat format)
{
    for (u32 i = 0u; i < ARRAY_COUNT(FormatLut); i += 1u)
    {
        if (FormatLut[i] == format)
        {
            return static_cast<GfxFormat>(i);
        }
    }
    return GfxFormat::Undefined;
}

static bool validateShaderBlob(const u8 *pBytes, u64 byteCount, AssetShaderStage expectedStage,
                               const AssetShaderHeader **ppOutHeader)
{
    if ((pBytes == nullptr) || (byteCount < sizeof(AssetShaderHeader)))
    {
        return false;
    }

    if ((ptrToUint(pBytes) % alignof(AssetShaderHeader)) != 0u)
    {
        return false;
    }

    const AssetShaderHeader *pHeader = asShaderHeader(pBytes);
    const bool blobValid = assetValidateBlobHeader(&pHeader->blob, AssetMagicShdr, AssetFormatVersionShdr,
                                                   static_cast<u32>(sizeof(AssetShaderHeader)), byteCount);
    if (!blobValid)
    {
        return false;
    }

    if (pHeader->stage != static_cast<u32>(expectedStage))
    {
        return false;
    }

    const bool spvValid = (pHeader->spvSizeBytes > 0u) &&
                          ((pHeader->spvSizeBytes % 4u) == 0u) &&
                          ((pHeader->spvOffsetBytes % 4u) == 0u) &&
                          (pHeader->spvOffsetBytes >= sizeof(AssetShaderHeader)) &&
                          (pHeader->spvOffsetBytes <= byteCount) &&
                          (pHeader->spvSizeBytes <= (byteCount - pHeader->spvOffsetBytes));
    if (!spvValid)
    {
        return false;
    }

    if (pHeader->entryPoint[AssetEntryPointMaxBytes - 1u] != '\0')
    {
        return false;
    }

    *ppOutHeader = pHeader;
    return true;
}

static void waitTimelineValueRaw(VkDevice hDevice, VkSemaphore hSemaphore, u64 value)
{
    if (value == 0u)
    {
        return;
    }

    VkSemaphoreWaitInfo waitInfo{};
    waitInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
    waitInfo.semaphoreCount = 1u;
    waitInfo.pSemaphores = &hSemaphore;
    waitInfo.pValues = &value;

    vkWaitSemaphores(hDevice, &waitInfo, InfiniteTimeoutNs);
}

static void destroyRetiredSwapchain(GfxDevice *pDevice, GfxRetiredSwapchain *pRetired)
{
    if (!pRetired->inUse)
    {
        return;
    }

    for (u32 i = 0u; i < pRetired->imageCount; i += 1u)
    {
        if (pRetired->hImageViews[i] != VK_NULL_HANDLE)
        {
            vkDestroyImageView(pDevice->hDevice, pRetired->hImageViews[i], nullptr);
            pRetired->hImageViews[i] = VK_NULL_HANDLE;
        }
        if (pRetired->hRenderFinished[i] != VK_NULL_HANDLE)
        {
            vkDestroySemaphore(pDevice->hDevice, pRetired->hRenderFinished[i], nullptr);
            pRetired->hRenderFinished[i] = VK_NULL_HANDLE;
        }
        if (pRetired->hImagePresentFence[i] != VK_NULL_HANDLE)
        {
            vkDestroyFence(pDevice->hDevice, pRetired->hImagePresentFence[i], nullptr);
            pRetired->hImagePresentFence[i] = VK_NULL_HANDLE;
        }
        pRetired->imagePresented[i] = false;
    }

    if (pRetired->hSwapchain != VK_NULL_HANDLE)
    {
        vkDestroySwapchainKHR(pDevice->hDevice, pRetired->hSwapchain, nullptr);
        pRetired->hSwapchain = VK_NULL_HANDLE;
    }

    pRetired->imageCount = 0u;
    pRetired->retireTimelineValue = 0u;
    pRetired->retireFrameIndex = 0u;
    pRetired->inUse = false;
}

static bool isRetiredSwapchainComplete(const GfxDevice *pDevice, const GfxRetiredSwapchain *pRetired,
                                       u64 completedValue)
{
    if (completedValue < pRetired->retireTimelineValue)
    {
        return false;
    }

    if (pDevice->hasSwapchainMaintenance1)
    {
        for (u32 i = 0u; i < pRetired->imageCount; i += 1u)
        {
            if (pRetired->imagePresented[i] && (pRetired->hImagePresentFence[i] != VK_NULL_HANDLE))
            {
                if (vkGetFenceStatus(pDevice->hDevice, pRetired->hImagePresentFence[i]) != VK_SUCCESS)
                {
                    return false;
                }
            }
        }
        return true;
    }

    return pDevice->swapchain.frameCounter >= (pRetired->retireFrameIndex + 2u);
}

static void waitRetiredSwapchain(GfxDevice *pDevice, const GfxRetiredSwapchain *pRetired)
{
    waitTimelineValueRaw(pDevice->hDevice, pDevice->swapchain.hPresentTimeline, pRetired->retireTimelineValue);

    if (pDevice->hasSwapchainMaintenance1)
    {
        VkFence pendingFences[MaxSwapchainImages];
        u32 pendingCount = 0u;
        for (u32 i = 0u; i < pRetired->imageCount; i += 1u)
        {
            if (pRetired->imagePresented[i] && (pRetired->hImagePresentFence[i] != VK_NULL_HANDLE))
            {
                pendingFences[pendingCount] = pRetired->hImagePresentFence[i];
                pendingCount += 1u;
            }
        }
        if (pendingCount > 0u)
        {
            vkWaitForFences(pDevice->hDevice, pendingCount, pendingFences, VK_TRUE, InfiniteTimeoutNs);
        }
    }
    else
    {
        vkDeviceWaitIdle(pDevice->hDevice);
    }
}

static void collectRetiredSwapchains(GfxDevice *pDevice, bool forceWaitAll)
{
    GfxSwapchain *pSwapchain = &pDevice->swapchain;
    bool hasRetired = false;
    for (u32 i = 0u; i < MaxRetiredSwapchains; i += 1u)
    {
        hasRetired = hasRetired || pSwapchain->retired[i].inUse;
    }
    if (!hasRetired)
    {
        // Runs every frame, and querying the timeline costs a system call.
        return;
    }

    u64 completedValue = 0u;
    if (pSwapchain->hPresentTimeline != VK_NULL_HANDLE)
    {
        vkGetSemaphoreCounterValue(pDevice->hDevice, pSwapchain->hPresentTimeline, &completedValue);
    }

    for (u32 i = 0u; i < MaxRetiredSwapchains; i += 1u)
    {
        GfxRetiredSwapchain *pRetired = &pSwapchain->retired[i];
        if (!pRetired->inUse)
        {
            continue;
        }

        if (forceWaitAll)
        {
            waitRetiredSwapchain(pDevice, pRetired);
            destroyRetiredSwapchain(pDevice, pRetired);
        }
        else if (isRetiredSwapchainComplete(pDevice, pRetired, completedValue))
        {
            destroyRetiredSwapchain(pDevice, pRetired);
        }
    }
}

static void retireCurrentSwapchain(GfxDevice *pDevice)
{
    GfxSwapchain *pSwapchain = &pDevice->swapchain;
    if (pSwapchain->hSwapchain == VK_NULL_HANDLE)
    {
        return;
    }

    collectRetiredSwapchains(pDevice, false);

    u32 freeIndex = MaxRetiredSwapchains;
    u32 oldestIndex = 0u;
    for (u32 i = 0u; i < MaxRetiredSwapchains; i += 1u)
    {
        if (!pSwapchain->retired[i].inUse)
        {
            freeIndex = i;
            break;
        }
        if (pSwapchain->retired[i].retireTimelineValue < pSwapchain->retired[oldestIndex].retireTimelineValue)
        {
            oldestIndex = i;
        }
    }

    if (freeIndex == MaxRetiredSwapchains)
    {
        waitRetiredSwapchain(pDevice, &pSwapchain->retired[oldestIndex]);
        destroyRetiredSwapchain(pDevice, &pSwapchain->retired[oldestIndex]);
        freeIndex = oldestIndex;
    }

    GfxRetiredSwapchain *pSlot = &pSwapchain->retired[freeIndex];
    pSlot->hSwapchain = pSwapchain->hSwapchain;
    pSlot->imageCount = pSwapchain->imageCount;
    pSlot->retireTimelineValue = pSwapchain->nextPresentValue;
    pSlot->retireFrameIndex = pSwapchain->frameCounter;
    pSlot->inUse = true;

    for (u32 i = 0u; i < pSwapchain->imageCount; i += 1u)
    {
        pSlot->hImageViews[i] = pSwapchain->views[i].hImageView;
        pSlot->hRenderFinished[i] = pSwapchain->hRenderFinished[i];
        pSlot->hImagePresentFence[i] = pSwapchain->hImagePresentFence[i];
        pSlot->imagePresented[i] = pSwapchain->imagePresented[i];
        pSwapchain->views[i].hImageView = VK_NULL_HANDLE;
        pSwapchain->hRenderFinished[i] = VK_NULL_HANDLE;
        pSwapchain->hImagePresentFence[i] = VK_NULL_HANDLE;
        pSwapchain->imagePresented[i] = false;
        pSwapchain->hImages[i] = VK_NULL_HANDLE;
        pSwapchain->imageLastSubmitValue[i] = 0u;
    }

    pSwapchain->hSwapchain = VK_NULL_HANDLE;
    pSwapchain->imageCount = 0u;
}

static void destroySwapchainObjects(GfxDevice *pDevice)
{
    vkDeviceWaitIdle(pDevice->hDevice);
    retireCurrentSwapchain(pDevice);
    collectRetiredSwapchains(pDevice, true);
}

static VkSurfaceFormatKHR chooseSurfaceFormat(const VkSurfaceFormatKHR *pFormats, u32 formatCount, GfxFormat desired)
{
    const VkFormat targetVkFormat = toVkFormat(desired);

    for (u32 i = 0u; i < formatCount; i += 1u)
    {
        if ((pFormats[i].format == targetVkFormat) &&
            (pFormats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR))
        {
            return pFormats[i];
        }
    }

    for (u32 i = 0u; i < formatCount; i += 1u)
    {
        if (pFormats[i].format == targetVkFormat)
        {
            return pFormats[i];
        }
    }

    return pFormats[0];
}

static VkPresentModeKHR choosePresentMode(const VkPresentModeKHR *pModes, u32 modeCount, GfxPresentMode requested)
{
    const VkPresentModeKHR *pPreferred = PresentModePreferenceLut[static_cast<u32>(requested)];
    for (u32 preferredIndex = 0u; preferredIndex < PresentModePreferenceCount; preferredIndex += 1u)
    {
        for (u32 i = 0u; i < modeCount; i += 1u)
        {
            if (pModes[i] == pPreferred[preferredIndex])
            {
                return pModes[i];
            }
        }
    }

    return VK_PRESENT_MODE_FIFO_KHR;
}

static GfxResult createOrRecreateSwapchain(GfxDevice *pDevice)
{
    GfxSwapchain *pSwapchain = &pDevice->swapchain;

    VkSurfaceCapabilitiesKHR caps{};
    VkResult vkResult = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(pDevice->hPhysicalDevice, pDevice->hSurface, &caps);
    if (vkResult != VK_SUCCESS)
    {
        return mapVkResult(vkResult);
    }

    VkExtent2D extent{};
    if (caps.currentExtent.width != 0xFFFFFFFFu)
    {
        extent = caps.currentExtent;
    }
    else
    {
        extent.width = pDevice->requestedExtent.x;
        extent.height = pDevice->requestedExtent.y;
    }

    if (extent.width < caps.minImageExtent.width)
    {
        extent.width = caps.minImageExtent.width;
    }
    if (extent.width > caps.maxImageExtent.width)
    {
        extent.width = caps.maxImageExtent.width;
    }
    if (extent.height < caps.minImageExtent.height)
    {
        extent.height = caps.minImageExtent.height;
    }
    if (extent.height > caps.maxImageExtent.height)
    {
        extent.height = caps.maxImageExtent.height;
    }

    if ((extent.width == 0u) || (extent.height == 0u))
    {
        pSwapchain->recreateRequired = true;
        return GfxResult::Success;
    }

    if (!pSwapchain->surfaceFormatCached)
    {
        u32 surfaceFormatCount = MaxSurfaceFormats;
        VkSurfaceFormatKHR surfaceFormats[MaxSurfaceFormats];
        vkResult = vkGetPhysicalDeviceSurfaceFormatsKHR(pDevice->hPhysicalDevice, pDevice->hSurface,
                                                        &surfaceFormatCount, surfaceFormats);
        if ((vkResult != VK_SUCCESS) && (vkResult != VK_INCOMPLETE))
        {
            return mapVkResult(vkResult);
        }
        if (surfaceFormatCount == 0u)
        {
            return GfxResult::Unsupported;
        }

        const VkSurfaceFormatKHR chosenFormat = chooseSurfaceFormat(surfaceFormats, surfaceFormatCount,
                                                                    pSwapchain->format);
        pSwapchain->vkFormat = chosenFormat.format;
        pSwapchain->vkColorSpace = chosenFormat.colorSpace;
        pSwapchain->surfaceFormatCached = true;
    }

    if (pSwapchain->presentModeDirty)
    {
        u32 presentModeCount = MaxPresentModes;
        VkPresentModeKHR presentModes[MaxPresentModes];
        vkResult = vkGetPhysicalDeviceSurfacePresentModesKHR(pDevice->hPhysicalDevice, pDevice->hSurface,
                                                             &presentModeCount, presentModes);
        if ((vkResult != VK_SUCCESS) && (vkResult != VK_INCOMPLETE))
        {
            return mapVkResult(vkResult);
        }

        pSwapchain->presentMode = choosePresentMode(presentModes, presentModeCount, pSwapchain->requestedPresentMode);
        pSwapchain->presentModeDirty = false;
    }

    u32 imageCount = pSwapchain->desiredImageCount;
    if (imageCount < caps.minImageCount)
    {
        imageCount = caps.minImageCount;
    }
    if ((caps.maxImageCount > 0u) && (imageCount > caps.maxImageCount))
    {
        imageCount = caps.maxImageCount;
    }
    if (imageCount > MaxSwapchainImages)
    {
        imageCount = MaxSwapchainImages;
    }

    const VkSwapchainKHR hOldSwapchain = pSwapchain->hSwapchain;

    VkSwapchainCreateInfoKHR createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    createInfo.surface = pDevice->hSurface;
    createInfo.minImageCount = imageCount;
    createInfo.imageFormat = pSwapchain->vkFormat;
    createInfo.imageColorSpace = pSwapchain->vkColorSpace;
    createInfo.imageExtent = extent;
    createInfo.imageArrayLayers = 1u;
    createInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    createInfo.preTransform = caps.currentTransform;
    createInfo.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    createInfo.presentMode = pSwapchain->presentMode;
    createInfo.clipped = VK_TRUE;
    createInfo.oldSwapchain = hOldSwapchain;

    VkSwapchainKHR hNewSwapchain = VK_NULL_HANDLE;
    vkResult = vkCreateSwapchainKHR(pDevice->hDevice, &createInfo, nullptr, &hNewSwapchain);
    if (vkResult != VK_SUCCESS)
    {
        // oldSwapchain is retired even on failure and still owns the surface, so destroy it before any retry.
        destroySwapchainObjects(pDevice);
        return mapVkResult(vkResult);
    }

    // Retire the previous swapchain asynchronously to avoid stalling resize frames.
    retireCurrentSwapchain(pDevice);

    pSwapchain->hSwapchain = hNewSwapchain;
    pSwapchain->extent = glm::uvec2(extent.width, extent.height);

    u32 actualImageCount = MaxSwapchainImages;
    vkResult = vkGetSwapchainImagesKHR(pDevice->hDevice, hNewSwapchain, &actualImageCount, pSwapchain->hImages);
    if (vkResult != VK_SUCCESS)
    {
        destroySwapchainObjects(pDevice);
        pSwapchain->recreateRequired = true;
        return mapVkResult(vkResult);
    }
    pSwapchain->imageCount = actualImageCount;

    const GfxFormat actualFormat = fromVkFormat(pSwapchain->vkFormat);
    for (u32 i = 0u; i < actualImageCount; i += 1u)
    {
        VkImageViewCreateInfo viewInfo{};
        viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image = pSwapchain->hImages[i];
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = pSwapchain->vkFormat;
        viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        viewInfo.subresourceRange.baseMipLevel = 0u;
        viewInfo.subresourceRange.levelCount = 1u;
        viewInfo.subresourceRange.baseArrayLayer = 0u;
        viewInfo.subresourceRange.layerCount = 1u;

        vkResult = vkCreateImageView(pDevice->hDevice, &viewInfo, nullptr, &pSwapchain->views[i].hImageView);
        if (vkResult != VK_SUCCESS)
        {
            destroySwapchainObjects(pDevice);
            pSwapchain->recreateRequired = true;
            return mapVkResult(vkResult);
        }

        pSwapchain->views[i].hImage = pSwapchain->hImages[i];
        pSwapchain->views[i].format = actualFormat;
        pSwapchain->views[i].extent = pSwapchain->extent;

        VkSemaphoreCreateInfo semInfo{};
        semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        vkResult = vkCreateSemaphore(pDevice->hDevice, &semInfo, nullptr, &pSwapchain->hRenderFinished[i]);
        if (vkResult != VK_SUCCESS)
        {
            destroySwapchainObjects(pDevice);
            pSwapchain->recreateRequired = true;
            return mapVkResult(vkResult);
        }

        if (pDevice->hasSwapchainMaintenance1)
        {
            VkFenceCreateInfo fenceInfo{};
            fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
            vkResult = vkCreateFence(pDevice->hDevice, &fenceInfo, nullptr, &pSwapchain->hImagePresentFence[i]);
            if (vkResult != VK_SUCCESS)
            {
                destroySwapchainObjects(pDevice);
                pSwapchain->recreateRequired = true;
                return mapVkResult(vkResult);
            }
        }
        pSwapchain->imagePresented[i] = false;
        pSwapchain->imageLastSubmitValue[i] = 0u;
    }

    pSwapchain->recreateRequired = false;
    return GfxResult::Success;
}

static void transitionImageLayout(VkCommandBuffer hCmd, VkImage hImage, VkImageAspectFlags aspectMask,
                                  VkImageLayout oldLayout, VkImageLayout newLayout,
                                  VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                                  VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess)
{
    VkImageMemoryBarrier2 barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrier.srcStageMask = srcStage;
    barrier.srcAccessMask = srcAccess;
    barrier.dstStageMask = dstStage;
    barrier.dstAccessMask = dstAccess;
    barrier.oldLayout = oldLayout;
    barrier.newLayout = newLayout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = hImage;
    barrier.subresourceRange.aspectMask = aspectMask;
    barrier.subresourceRange.baseMipLevel = 0u;
    barrier.subresourceRange.levelCount = VK_REMAINING_MIP_LEVELS;
    barrier.subresourceRange.baseArrayLayer = 0u;
    barrier.subresourceRange.layerCount = 1u;

    VkDependencyInfo depInfo{};
    depInfo.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    depInfo.imageMemoryBarrierCount = 1u;
    depInfo.pImageMemoryBarriers = &barrier;

    vkCmdPipelineBarrier2(hCmd, &depInfo);
}

static void setDefaultGraphicsDynamicState(VkCommandBuffer hCmd, glm::uvec2 extent, u32 colorCount)
{
    VkViewport viewport{};
    viewport.x = 0.0f;
    viewport.y = 0.0f;
    viewport.width = static_cast<f32>(extent.x);
    viewport.height = static_cast<f32>(extent.y);
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;

    VkRect2D scissor{};
    scissor.offset.x = 0;
    scissor.offset.y = 0;
    scissor.extent.width = extent.x;
    scissor.extent.height = extent.y;

    vkCmdSetViewportWithCount(hCmd, 1u, &viewport);
    vkCmdSetScissorWithCount(hCmd, 1u, &scissor);

    vkCmdSetRasterizerDiscardEnable(hCmd, VK_FALSE);
    vkCmdSetPrimitiveTopology(hCmd, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    vkCmdSetPrimitiveRestartEnable(hCmd, VK_FALSE);
    vkCmdSetPolygonModeEXT(hCmd, VK_POLYGON_MODE_FILL);
    vkCmdSetRasterizationSamplesEXT(hCmd, VK_SAMPLE_COUNT_1_BIT);

    const VkSampleMask sampleMask = 0xFFFFFFFFu;
    vkCmdSetSampleMaskEXT(hCmd, VK_SAMPLE_COUNT_1_BIT, &sampleMask);
    vkCmdSetAlphaToCoverageEnableEXT(hCmd, VK_FALSE);
    vkCmdSetAlphaToOneEnableEXT(hCmd, VK_FALSE);
    vkCmdSetCullMode(hCmd, VK_CULL_MODE_NONE);
    vkCmdSetFrontFace(hCmd, VK_FRONT_FACE_COUNTER_CLOCKWISE);
    vkCmdSetDepthTestEnable(hCmd, VK_FALSE);
    vkCmdSetDepthWriteEnable(hCmd, VK_FALSE);
    vkCmdSetDepthCompareOp(hCmd, VK_COMPARE_OP_GREATER);
    vkCmdSetDepthClampEnableEXT(hCmd, VK_FALSE);
    vkCmdSetDepthBiasEnable(hCmd, VK_FALSE);
    vkCmdSetDepthBoundsTestEnable(hCmd, VK_FALSE);
    vkCmdSetStencilTestEnable(hCmd, VK_FALSE);
    vkCmdSetLogicOpEnableEXT(hCmd, VK_FALSE);

    vkCmdSetVertexInputEXT(hCmd, 0u, nullptr, 0u, nullptr);

    if (colorCount == 0u)
    {
        return;
    }

    VkBool32 blendEnables[MaxColorAttachments];
    VkColorComponentFlags writeMasks[MaxColorAttachments];
    VkColorBlendEquationEXT blendEquations[MaxColorAttachments];
    for (u32 i = 0u; i < colorCount; i += 1u)
    {
        blendEnables[i] = VK_FALSE;
        writeMasks[i] = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                        VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        blendEquations[i] = VkColorBlendEquationEXT{};
    }

    vkCmdSetColorBlendEnableEXT(hCmd, 0u, colorCount, blendEnables);
    vkCmdSetColorBlendEquationEXT(hCmd, 0u, colorCount, blendEquations);
    vkCmdSetColorWriteMaskEXT(hCmd, 0u, colorCount, writeMasks);
}

static u32 findMemoryTypeIndex(VkPhysicalDevice hPhys, u32 typeFilter, VkMemoryPropertyFlags requiredFlags);
static GfxGpuHeap createGpuHeap(GfxDevice *pDevice, u64 sizeBytes, GfxMemoryType memoryType,
                                VkBufferUsageFlags usage);

// One fixed-stride slot per descriptor. The stride must match OpConstantSizeOfEXT of an image, which
// ResourceDescriptorHeap is indexed with: imageDescriptorSize aligned to imageDescriptorAlignment.
static bool createSamplerHeap(GfxDevice *pDevice, const VkPhysicalDeviceDescriptorHeapPropertiesEXT &heapProps);

static bool createDescriptorHeap(GfxDevice *pDevice)
{
    VkPhysicalDeviceDescriptorHeapPropertiesEXT heapProps{};
    heapProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_HEAP_PROPERTIES_EXT;
    VkPhysicalDeviceProperties2 props{};
    props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    props.pNext = &heapProps;
    vkGetPhysicalDeviceProperties2(pDevice->hPhysicalDevice, &props);

    pDevice->caps.maxPushDataSize = static_cast<u32>(heapProps.maxPushDataSize);
    pDevice->descriptorStrideBytes = alignUp64(heapProps.imageDescriptorSize, heapProps.imageDescriptorAlignment);
    pDevice->descriptorHeapReservedBytes = heapProps.minResourceHeapReservedRange;

    const u64 sizeBytes = (pDevice->descriptorStrideBytes * MaxDescriptors) + pDevice->descriptorHeapReservedBytes;
    pDevice->descriptorHeap = createGpuHeap(pDevice, sizeBytes, GfxMemoryType::CpuVisible,
                                            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                                            VK_BUFFER_USAGE_DESCRIPTOR_HEAP_BIT_EXT);
    if ((pDevice->descriptorHeap.pCpu == nullptr) ||
        ((pDevice->descriptorHeap.gpuAddress % heapProps.resourceHeapAlignment) != 0u))
    {
        return false;
    }
    return createSamplerHeap(pDevice, heapProps);
}

static bool createSamplerHeap(GfxDevice *pDevice, const VkPhysicalDeviceDescriptorHeapPropertiesEXT &heapProps)
{
    pDevice->samplerStrideBytes = alignUp64(heapProps.samplerDescriptorSize, heapProps.samplerDescriptorAlignment);
    pDevice->samplerHeapReservedBytes = heapProps.minSamplerHeapReservedRange;
    const u64 sizeBytes = (pDevice->samplerStrideBytes * SamplerCount) + pDevice->samplerHeapReservedBytes;
    pDevice->samplerHeap = createGpuHeap(pDevice, sizeBytes, GfxMemoryType::CpuVisible,
                                         VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                                         VK_BUFFER_USAGE_DESCRIPTOR_HEAP_BIT_EXT);
    if ((pDevice->samplerHeap.pCpu == nullptr) ||
        ((pDevice->samplerHeap.gpuAddress % heapProps.samplerHeapAlignment) != 0u))
    {
        return false;
    }

    VkSamplerCreateInfo samplerInfos[SamplerCount]{};
    VkSamplerCreateInfo *pAnisotropic = &samplerInfos[static_cast<u32>(GfxSampler::AnisotropicRepeat)];
    pAnisotropic->magFilter = VK_FILTER_LINEAR;
    pAnisotropic->minFilter = VK_FILTER_LINEAR;
    pAnisotropic->mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    pAnisotropic->addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    pAnisotropic->addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    pAnisotropic->addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    pAnisotropic->anisotropyEnable = VK_TRUE;
    pAnisotropic->maxAnisotropy = MaxAnisotropy;
    pAnisotropic->maxLod = VK_LOD_CLAMP_NONE;

    VkSamplerCreateInfo *pPoint = &samplerInfos[static_cast<u32>(GfxSampler::PointClamp)];
    pPoint->magFilter = VK_FILTER_NEAREST;
    pPoint->minFilter = VK_FILTER_NEAREST;
    pPoint->mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    pPoint->addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    pPoint->addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    pPoint->addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    pPoint->maxLod = VK_LOD_CLAMP_NONE;

    VkHostAddressRangeEXT ranges[SamplerCount]{};
    for (u32 i = 0u; i < SamplerCount; i += 1u)
    {
        samplerInfos[i].sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        ranges[i].address = pDevice->samplerHeap.pCpu + (i * pDevice->samplerStrideBytes);
        ranges[i].size = static_cast<usize>(pDevice->samplerStrideBytes);
    }
    return vkWriteSamplerDescriptorsEXT(pDevice->hDevice, SamplerCount, samplerInfos, ranges) == VK_SUCCESS;
}

GfxDeviceInit gfxCreateDevice(const GfxDeviceDesc *pDesc)
{
    GfxDeviceInit init{};
    init.pDevice = nullptr;
    init.result = GfxResult::InvalidArgument;

    if ((pDesc == nullptr) || (pDesc->pArena == nullptr) || (pDesc->pNativeWindow == nullptr))
    {
        return init;
    }

    if ((pDesc->pNativeWindow->pDisplay == nullptr) || (pDesc->pNativeWindow->pWaylandSurface == nullptr))
    {
        return init;
    }

    if (volkInitialize() != VK_SUCCESS)
    {
        platformLogError("volkInitialize failed.");
        init.result = GfxResult::Unsupported;
        return init;
    }

    u32 instanceVersion = VK_API_VERSION_1_0;
    if (vkEnumerateInstanceVersion != nullptr)
    {
        vkEnumerateInstanceVersion(&instanceVersion);
    }
    if (instanceVersion < VK_API_VERSION_1_4)
    {
        platformLogError("Vulkan 1.4 instance support is required.");
        init.result = GfxResult::Unsupported;
        return init;
    }

    u32 availableExtCount = MaxInstanceExtensions;
    VkExtensionProperties availableExts[MaxInstanceExtensions];
    vkEnumerateInstanceExtensionProperties(nullptr, &availableExtCount, availableExts);

    const char *enabledExts[6];
    u32 enabledExtCount = 0u;
    enabledExts[enabledExtCount] = VK_KHR_SURFACE_EXTENSION_NAME;
    enabledExtCount += 1u;
    enabledExts[enabledExtCount] = VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME;
    enabledExtCount += 1u;

    const bool hasSurfaceMaint1Instance =
        hasExtension(availableExts, availableExtCount, VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME) &&
        hasExtension(availableExts, availableExtCount, VK_KHR_SURFACE_MAINTENANCE_1_EXTENSION_NAME);
    if (hasSurfaceMaint1Instance)
    {
        enabledExts[enabledExtCount] = VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME;
        enabledExtCount += 1u;
        enabledExts[enabledExtCount] = VK_KHR_SURFACE_MAINTENANCE_1_EXTENSION_NAME;
        enabledExtCount += 1u;
    }

    // Enabled in every build, because release builds are the ones to profile.
    const bool hasDebugUtils = hasExtension(availableExts, availableExtCount, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    if (hasDebugUtils)
    {
        enabledExts[enabledExtCount] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
        enabledExtCount += 1u;
    }

    const char *enabledLayers[2];
    u32 enabledLayerCount = 0u;
    bool useDebugMessenger = false;

#if defined(LUCID_DEBUG)
    if (pDesc->enableValidation)
    {
        u32 availableLayerCount = MaxInstanceLayers;
        VkLayerProperties availableLayers[MaxInstanceLayers];
        vkEnumerateInstanceLayerProperties(&availableLayerCount, availableLayers);

        if (hasLayer(availableLayers, availableLayerCount, "VK_LAYER_KHRONOS_validation"))
        {
            enabledLayers[enabledLayerCount] = "VK_LAYER_KHRONOS_validation";
            enabledLayerCount += 1u;
        }
        else
        {
            platformLogError("VK_LAYER_KHRONOS_validation not found; continuing without validation.");
        }

        useDebugMessenger = hasDebugUtils;
    }
#endif

    void *pRawDeviceMem = arenaAlloc(pDesc->pArena, sizeof(GfxDevice), alignof(GfxDevice));
    if (pRawDeviceMem == nullptr)
    {
        init.result = GfxResult::OutOfMemory;
        return init;
    }
    zeroBytes(pRawDeviceMem, sizeof(GfxDevice));
    GfxDevice *pDevice = static_cast<GfxDevice*>(pRawDeviceMem);

    VkApplicationInfo appInfo{};
    appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.pApplicationName = "lucidGfx";
    appInfo.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
    appInfo.pEngineName = "lucidGfx";
    appInfo.engineVersion = VK_MAKE_VERSION(0, 1, 0);
    appInfo.apiVersion = VK_API_VERSION_1_4;

    VkDebugUtilsMessengerCreateInfoEXT debugInfo{};
#if defined(LUCID_DEBUG)
    if (useDebugMessenger)
    {
        debugInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
        debugInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                                    VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        debugInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                                VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        debugInfo.pfnUserCallback = debugMessengerCallback;
    }
#endif

    VkInstanceCreateInfo instanceInfo{};
    instanceInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instanceInfo.pNext = useDebugMessenger ? &debugInfo : nullptr;
    instanceInfo.pApplicationInfo = &appInfo;
    instanceInfo.enabledExtensionCount = enabledExtCount;
    instanceInfo.ppEnabledExtensionNames = enabledExts;
    instanceInfo.enabledLayerCount = enabledLayerCount;
    instanceInfo.ppEnabledLayerNames = enabledLayers;

    VkResult vkResult = vkCreateInstance(&instanceInfo, nullptr, &pDevice->hInstance);
    if (vkResult != VK_SUCCESS)
    {
        platformLogError("vkCreateInstance failed.");
        init.result = mapVkResult(vkResult);
        return init;
    }

    volkLoadInstance(pDevice->hInstance);

#if defined(LUCID_DEBUG)
    if (useDebugMessenger && (vkCreateDebugUtilsMessengerEXT != nullptr))
    {
        vkCreateDebugUtilsMessengerEXT(pDevice->hInstance, &debugInfo, nullptr, &pDevice->hDebugMessenger);
    }
#endif

    VkWaylandSurfaceCreateInfoKHR surfaceInfo{};
    surfaceInfo.sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR;
    surfaceInfo.display = static_cast<struct wl_display*>(pDesc->pNativeWindow->pDisplay);
    surfaceInfo.surface = static_cast<struct wl_surface*>(pDesc->pNativeWindow->pWaylandSurface);

    vkResult = vkCreateWaylandSurfaceKHR(pDevice->hInstance, &surfaceInfo, nullptr, &pDevice->hSurface);
    if (vkResult != VK_SUCCESS)
    {
        platformLogError("vkCreateWaylandSurfaceKHR failed.");
        gfxDestroyDevice(pDevice);
        init.result = mapVkResult(vkResult);
        return init;
    }

    u32 physDeviceCount = MaxPhysicalDevices;
    VkPhysicalDevice physDevices[MaxPhysicalDevices];
    vkResult = vkEnumeratePhysicalDevices(pDevice->hInstance, &physDeviceCount, physDevices);
    if ((vkResult != VK_SUCCESS) && (vkResult != VK_INCOMPLETE))
    {
        gfxDestroyDevice(pDevice);
        init.result = mapVkResult(vkResult);
        return init;
    }

    VkPhysicalDevice selectedPhys = VK_NULL_HANDLE;
    u32 selectedQueueFamily = 0u;
    bool selectedIsDiscrete = false;
    bool selectedSwapchainMaint1 = false;
    u32 selectedTimestampBits = 0u;
    VkPhysicalDeviceProperties selectedProps{};

    for (u32 i = 0u; i < physDeviceCount; i += 1u)
    {
        VkPhysicalDevice candidate = physDevices[i];
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(candidate, &props);

        if (props.apiVersion < VK_API_VERSION_1_4)
        {
            continue;
        }

        u32 devExtCount = MaxDeviceExtensions;
        VkExtensionProperties devExts[MaxDeviceExtensions];
        vkEnumerateDeviceExtensionProperties(candidate, nullptr, &devExtCount, devExts);

        const bool hasSwapchain = hasExtension(devExts, devExtCount, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        const bool hasShaderObject = hasExtension(devExts, devExtCount, VK_EXT_SHADER_OBJECT_EXTENSION_NAME);
        const bool hasMeshShader = hasExtension(devExts, devExtCount, VK_EXT_MESH_SHADER_EXTENSION_NAME);
        const bool hasDescriptorHeap = hasExtension(devExts, devExtCount, VK_EXT_DESCRIPTOR_HEAP_EXTENSION_NAME);
        const bool hasUntypedPointers = hasExtension(devExts, devExtCount,
                                                     VK_KHR_SHADER_UNTYPED_POINTERS_EXTENSION_NAME);
        if (!hasSwapchain || !hasShaderObject || !hasMeshShader || !hasDescriptorHeap || !hasUntypedPointers)
        {
            continue;
        }

        u32 qfCount = MaxQueueFamilies;
        VkQueueFamilyProperties qfProps[MaxQueueFamilies];
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &qfCount, qfProps);

        bool foundQueue = false;
        u32 candidateQueueFamily = 0u;
        for (u32 q = 0u; q < qfCount; q += 1u)
        {
            const VkQueueFlags requiredFlags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
            if ((qfProps[q].queueFlags & requiredFlags) != requiredFlags)
            {
                continue;
            }

            VkBool32 supportsPresent = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(candidate, q, pDevice->hSurface, &supportsPresent);
            if (supportsPresent == VK_TRUE)
            {
                foundQueue = true;
                candidateQueueFamily = q;
                break;
            }
        }

        if (!foundQueue)
        {
            continue;
        }

        const bool isDiscrete = (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU);
        if ((selectedPhys == VK_NULL_HANDLE) || (isDiscrete && !selectedIsDiscrete))
        {
            selectedPhys = candidate;
            selectedQueueFamily = candidateQueueFamily;
            selectedIsDiscrete = isDiscrete;
            selectedProps = props;
            selectedTimestampBits = qfProps[candidateQueueFamily].timestampValidBits;
            selectedSwapchainMaint1 = hasSurfaceMaint1Instance &&
                hasExtension(devExts, devExtCount, VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME);
        }
    }

    if (selectedPhys == VK_NULL_HANDLE)
    {
        platformLogError("No Vulkan 1.4 GPU with shader object, mesh shader, descriptor heap and untyped pointer "
                         "support found.");
        gfxDestroyDevice(pDevice);
        init.result = GfxResult::Unsupported;
        return init;
    }

    pDevice->hPhysicalDevice = selectedPhys;
    pDevice->queueFamilyIndex = selectedQueueFamily;

    const f32 queuePriority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo{};
    queueInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queueInfo.queueFamilyIndex = selectedQueueFamily;
    queueInfo.queueCount = 1u;
    queueInfo.pQueuePriorities = &queuePriority;

    bool enableSwapchainMaint1 = false;
    if (selectedSwapchainMaint1)
    {
        VkPhysicalDeviceSwapchainMaintenance1FeaturesKHR maint1Query{};
        maint1Query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_KHR;
        VkPhysicalDeviceFeatures2 queryFeatures{};
        queryFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        queryFeatures.pNext = &maint1Query;
        vkGetPhysicalDeviceFeatures2(selectedPhys, &queryFeatures);
        enableSwapchainMaint1 = (maint1Query.swapchainMaintenance1 == VK_TRUE);
    }

    const char *deviceExts[6];
    u32 deviceExtCount = 0u;
    deviceExts[deviceExtCount] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    deviceExtCount += 1u;
    deviceExts[deviceExtCount] = VK_EXT_SHADER_OBJECT_EXTENSION_NAME;
    deviceExtCount += 1u;
    deviceExts[deviceExtCount] = VK_EXT_MESH_SHADER_EXTENSION_NAME;
    deviceExtCount += 1u;
    deviceExts[deviceExtCount] = VK_EXT_DESCRIPTOR_HEAP_EXTENSION_NAME;
    deviceExtCount += 1u;
    deviceExts[deviceExtCount] = VK_KHR_SHADER_UNTYPED_POINTERS_EXTENSION_NAME;
    deviceExtCount += 1u;
    if (enableSwapchainMaint1)
    {
        deviceExts[deviceExtCount] = VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME;
        deviceExtCount += 1u;
    }

    VkPhysicalDeviceSwapchainMaintenance1FeaturesKHR swapchainMaint1Features{};
    swapchainMaint1Features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_KHR;
    swapchainMaint1Features.swapchainMaintenance1 = VK_TRUE;

    VkPhysicalDeviceShaderObjectFeaturesEXT shaderObjectFeatures{};
    shaderObjectFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_OBJECT_FEATURES_EXT;
    shaderObjectFeatures.pNext = enableSwapchainMaint1 ? &swapchainMaint1Features : nullptr;
    shaderObjectFeatures.shaderObject = VK_TRUE;

    VkPhysicalDeviceMeshShaderFeaturesEXT meshShaderFeatures{};
    meshShaderFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT;
    meshShaderFeatures.pNext = &shaderObjectFeatures;
    meshShaderFeatures.meshShader = VK_TRUE;

    VkPhysicalDeviceDescriptorHeapFeaturesEXT descriptorHeapFeatures{};
    descriptorHeapFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_HEAP_FEATURES_EXT;
    descriptorHeapFeatures.pNext = &meshShaderFeatures;
    descriptorHeapFeatures.descriptorHeap = VK_TRUE;

    // Shaders address the descriptor heap through untyped pointers.
    VkPhysicalDeviceShaderUntypedPointersFeaturesKHR untypedPointersFeatures{};
    untypedPointersFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_UNTYPED_POINTERS_FEATURES_KHR;
    untypedPointersFeatures.pNext = &descriptorHeapFeatures;
    untypedPointersFeatures.shaderUntypedPointers = VK_TRUE;

    VkPhysicalDeviceVulkan14Features features14{};
    features14.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_FEATURES;
    features14.pNext = &untypedPointersFeatures;
    features14.maintenance5 = VK_TRUE;

    VkPhysicalDeviceVulkan13Features features13{};
    features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    features13.pNext = &features14;
    features13.dynamicRendering = VK_TRUE;
    features13.synchronization2 = VK_TRUE;
    features13.shaderDemoteToHelperInvocation = VK_TRUE;

    VkPhysicalDeviceVulkan12Features features12{};
    features12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    features12.pNext = &features13;
    features12.timelineSemaphore = VK_TRUE;
    features12.bufferDeviceAddress = VK_TRUE;
    features12.scalarBlockLayout = VK_TRUE;
    features12.hostQueryReset = VK_TRUE;
    features12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE; // Materials differ from pixel to pixel.

    VkPhysicalDeviceFeatures2 features2{};
    features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    features2.pNext = &features12;
    features2.features.shaderInt64 = VK_TRUE;
    features2.features.samplerAnisotropy = VK_TRUE;
    features2.features.textureCompressionBC = VK_TRUE;
    features2.features.geometryShader = VK_TRUE; // Required to read SV_PrimitiveID in fragment shaders.
    features2.features.shaderClipDistance = VK_TRUE;
    features2.features.shaderStorageImageExtendedFormats = VK_TRUE;
    features2.features.shaderStorageImageReadWithoutFormat = VK_TRUE;
    features2.features.shaderStorageImageWriteWithoutFormat = VK_TRUE;

    VkDeviceCreateInfo deviceInfo{};
    deviceInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    deviceInfo.pNext = &features2;
    deviceInfo.queueCreateInfoCount = 1u;
    deviceInfo.pQueueCreateInfos = &queueInfo;
    deviceInfo.enabledExtensionCount = deviceExtCount;
    deviceInfo.ppEnabledExtensionNames = deviceExts;

    vkResult = vkCreateDevice(selectedPhys, &deviceInfo, nullptr, &pDevice->hDevice);
    if (vkResult != VK_SUCCESS)
    {
        platformLogError("vkCreateDevice failed.");
        gfxDestroyDevice(pDevice);
        init.result = mapVkResult(vkResult);
        return init;
    }

    volkLoadDevice(pDevice->hDevice);
    vkGetDeviceQueue(pDevice->hDevice, selectedQueueFamily, 0u, &pDevice->hQueue);
    pDevice->hasSwapchainMaintenance1 = enableSwapchainMaint1;

    stringCopyBounded(pDevice->caps.deviceName, ARRAY_COUNT(pDevice->caps.deviceName), selectedProps.deviceName);
    pDevice->caps.queueCount = 1u;
    pDevice->caps.timestampPeriodNs = selectedProps.limits.timestampPeriod;
    pDevice->caps.supportsShaderObject = true;
    pDevice->caps.supportsMeshShader = true;
    pDevice->caps.supportsDescriptorHeap = true;
    pDevice->caps.supportsIndirectMeshDraw = true;

    if (!createDescriptorHeap(pDevice))
    {
        platformLogError("Failed to create the descriptor heap.");
        gfxDestroyDevice(pDevice);
        init.result = GfxResult::OutOfMemory;
        return init;
    }

    if (selectedTimestampBits > 0u)
    {
        VkQueryPoolCreateInfo queryPoolInfo{};
        queryPoolInfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        queryPoolInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
        queryPoolInfo.queryCount = GfxTimestampSlots * GfxTimestampsPerSlot;
        if (vkCreateQueryPool(pDevice->hDevice, &queryPoolInfo, nullptr, &pDevice->hTimestampQueryPool) != VK_SUCCESS)
        {
            pDevice->hTimestampQueryPool = VK_NULL_HANDLE;
        }
    }
    for (u32 i = 0u; i < GfxTimestampSlots; i += 1u)
    {
        gfxResetTimestamps(pDevice, i);
    }

    pDevice->requestedExtent = pDesc->pNativeWindow->extent;

    GfxSwapchain *pSwapchain = &pDevice->swapchain;
    pSwapchain->format = (pDesc->swapchainFormat == GfxFormat::Undefined)
        ? GfxFormat::Bgra8Srgb
        : pDesc->swapchainFormat;
    pSwapchain->presentMode = VK_PRESENT_MODE_FIFO_KHR;
    pSwapchain->requestedPresentMode = pDesc->presentMode;
    pSwapchain->surfaceFormatCached = false;
    pSwapchain->presentModeDirty = true;
    pSwapchain->acquiredImageIndex = MaxSwapchainImages;
    pSwapchain->desiredImageCount = (pDesc->desiredSwapchainImageCount == 0u)
        ? 3u
        : pDesc->desiredSwapchainImageCount;

    VkSemaphoreTypeCreateInfo timelineTypeInfo{};
    timelineTypeInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
    timelineTypeInfo.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    timelineTypeInfo.initialValue = 0u;

    VkSemaphoreCreateInfo timelineInfo{};
    timelineInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    timelineInfo.pNext = &timelineTypeInfo;

    vkResult = vkCreateSemaphore(pDevice->hDevice, &timelineInfo, nullptr, &pSwapchain->hPresentTimeline);
    if (vkResult != VK_SUCCESS)
    {
        gfxDestroyDevice(pDevice);
        init.result = mapVkResult(vkResult);
        return init;
    }

    for (u32 i = 0u; i < MaxPresentContexts; i += 1u)
    {
        VkSemaphoreCreateInfo semInfo{};
        semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        vkResult = vkCreateSemaphore(pDevice->hDevice, &semInfo, nullptr, &pSwapchain->contexts[i].hImageAcquired);
        if (vkResult != VK_SUCCESS)
        {
            gfxDestroyDevice(pDevice);
            init.result = mapVkResult(vkResult);
            return init;
        }
    }

    const GfxResult swapchainResult = createOrRecreateSwapchain(pDevice);
    if (swapchainResult != GfxResult::Success)
    {
        gfxDestroyDevice(pDevice);
        init.result = swapchainResult;
        return init;
    }

    init.pDevice = pDevice;
    init.result = GfxResult::Success;
    return init;
}

void gfxDestroyDevice(GfxDevice *pDevice)
{
    if (pDevice == nullptr)
    {
        return;
    }

    if (pDevice->hDevice != VK_NULL_HANDLE)
    {
        vkDeviceWaitIdle(pDevice->hDevice);
        destroySwapchainObjects(pDevice);
        gfxDestroyGpuHeap(&pDevice->samplerHeap);
        gfxDestroyGpuHeap(&pDevice->descriptorHeap);

        for (u32 i = 0u; i < MaxPresentContexts; i += 1u)
        {
            if (pDevice->swapchain.contexts[i].hImageAcquired != VK_NULL_HANDLE)
            {
                vkDestroySemaphore(pDevice->hDevice, pDevice->swapchain.contexts[i].hImageAcquired, nullptr);
                pDevice->swapchain.contexts[i].hImageAcquired = VK_NULL_HANDLE;
            }
        }

        if (pDevice->hTimestampQueryPool != VK_NULL_HANDLE)
        {
            vkDestroyQueryPool(pDevice->hDevice, pDevice->hTimestampQueryPool, nullptr);
            pDevice->hTimestampQueryPool = VK_NULL_HANDLE;
        }

        if (pDevice->swapchain.hPresentTimeline != VK_NULL_HANDLE)
        {
            vkDestroySemaphore(pDevice->hDevice, pDevice->swapchain.hPresentTimeline, nullptr);
            pDevice->swapchain.hPresentTimeline = VK_NULL_HANDLE;
        }

        vkDestroyDevice(pDevice->hDevice, nullptr);
        pDevice->hDevice = VK_NULL_HANDLE;
    }

    if (pDevice->hSurface != VK_NULL_HANDLE)
    {
        vkDestroySurfaceKHR(pDevice->hInstance, pDevice->hSurface, nullptr);
        pDevice->hSurface = VK_NULL_HANDLE;
    }

#if defined(LUCID_DEBUG)
    if ((pDevice->hDebugMessenger != VK_NULL_HANDLE) && (vkDestroyDebugUtilsMessengerEXT != nullptr))
    {
        vkDestroyDebugUtilsMessengerEXT(pDevice->hInstance, pDevice->hDebugMessenger, nullptr);
        pDevice->hDebugMessenger = VK_NULL_HANDLE;
    }
#endif

    if (pDevice->hInstance != VK_NULL_HANDLE)
    {
        vkDestroyInstance(pDevice->hInstance, nullptr);
        pDevice->hInstance = VK_NULL_HANDLE;
    }

}

const GfxDeviceCaps *gfxGetDeviceCaps(const GfxDevice *pDevice)
{
    if (pDevice == nullptr)
    {
        return nullptr;
    }
    return &pDevice->caps;
}

u32 gfxGetSwapchainImageCount(const GfxDevice *pDevice)
{
    if (pDevice == nullptr)
    {
        return 0u;
    }
    return pDevice->swapchain.imageCount;
}

static u32 findMemoryTypeIndex(VkPhysicalDevice hPhys, u32 typeFilter, VkMemoryPropertyFlags requiredFlags)
{
    VkPhysicalDeviceMemoryProperties memProps{};
    vkGetPhysicalDeviceMemoryProperties(hPhys, &memProps);

    for (u32 i = 0u; i < memProps.memoryTypeCount; i += 1u)
    {
        const bool typeMatch = (typeFilter & (1u << i)) != 0u;
        const bool flagsMatch = (memProps.memoryTypes[i].propertyFlags & requiredFlags) == requiredFlags;
        if (typeMatch && flagsMatch)
        {
            return i;
        }
    }

    return InvalidMemoryTypeIndex;
}

GfxGpuHeap gfxCreateGpuHeap(GfxDevice *pDevice, u64 sizeBytes, GfxMemoryType memoryType)
{
    return createGpuHeap(pDevice, sizeBytes, memoryType,
                         VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                         VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                         VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                         VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                         VK_BUFFER_USAGE_TRANSFER_DST_BIT);
}

static GfxGpuHeap createGpuHeap(GfxDevice *pDevice, u64 sizeBytes, GfxMemoryType memoryType,
                                VkBufferUsageFlags usage)
{
    GfxGpuHeap heap{};
    if ((pDevice == nullptr) || (pDevice->hDevice == VK_NULL_HANDLE) || (sizeBytes == 0u))
    {
        return heap;
    }

    const u64 alignedSize = alignUp64(sizeBytes, 16ull);

    VkBufferCreateInfo bufInfo{};
    bufInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufInfo.size = alignedSize;
    bufInfo.usage = usage;
    bufInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VkBuffer hBuffer = VK_NULL_HANDLE;
    if (vkCreateBuffer(pDevice->hDevice, &bufInfo, nullptr, &hBuffer) != VK_SUCCESS)
    {
        return heap;
    }

    VkMemoryRequirements memReqs{};
    vkGetBufferMemoryRequirements(pDevice->hDevice, hBuffer, &memReqs);

    u32 memTypeIndex = InvalidMemoryTypeIndex;
    const bool isMapped = memoryType != GfxMemoryType::GpuOnly;
    if (isMapped)
    {
        const VkMemoryPropertyFlags preferred =
            ((memoryType == GfxMemoryType::CpuCached) ? VK_MEMORY_PROPERTY_HOST_CACHED_BIT
                                                      : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) |
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
            VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        memTypeIndex = findMemoryTypeIndex(pDevice->hPhysicalDevice, memReqs.memoryTypeBits, preferred);
        if (memTypeIndex == InvalidMemoryTypeIndex)
        {
            const VkMemoryPropertyFlags fallback =
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            memTypeIndex = findMemoryTypeIndex(pDevice->hPhysicalDevice, memReqs.memoryTypeBits, fallback);
        }
    }
    else
    {
        memTypeIndex = findMemoryTypeIndex(pDevice->hPhysicalDevice, memReqs.memoryTypeBits,
                                           VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    }

    if (memTypeIndex == InvalidMemoryTypeIndex)
    {
        vkDestroyBuffer(pDevice->hDevice, hBuffer, nullptr);
        return heap;
    }

    VkMemoryAllocateFlagsInfo allocFlags{};
    allocFlags.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO;
    allocFlags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;

    VkMemoryAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocInfo.pNext = &allocFlags;
    allocInfo.allocationSize = memReqs.size;
    allocInfo.memoryTypeIndex = memTypeIndex;

    VkDeviceMemory hMemory = VK_NULL_HANDLE;
    if (vkAllocateMemory(pDevice->hDevice, &allocInfo, nullptr, &hMemory) != VK_SUCCESS)
    {
        vkDestroyBuffer(pDevice->hDevice, hBuffer, nullptr);
        return heap;
    }

    if (vkBindBufferMemory(pDevice->hDevice, hBuffer, hMemory, 0u) != VK_SUCCESS)
    {
        vkFreeMemory(pDevice->hDevice, hMemory, nullptr);
        vkDestroyBuffer(pDevice->hDevice, hBuffer, nullptr);
        return heap;
    }

    void *pMapped = nullptr;
    if (isMapped)
    {
        if (vkMapMemory(pDevice->hDevice, hMemory, 0u, alignedSize, 0u, &pMapped) != VK_SUCCESS)
        {
            vkFreeMemory(pDevice->hDevice, hMemory, nullptr);
            vkDestroyBuffer(pDevice->hDevice, hBuffer, nullptr);
            return heap;
        }
    }

    GfxGpuHeapOwner *pOwner = nullptr;
    for (u32 i = 0u; i < MaxGpuHeaps; i += 1u)
    {
        if (!pDevice->gpuHeapPool[i].inUse)
        {
            pOwner = &pDevice->gpuHeapPool[i];
            break;
        }
    }

    if (pOwner == nullptr)
    {
        if (pMapped != nullptr)
        {
            vkUnmapMemory(pDevice->hDevice, hMemory);
        }
        vkFreeMemory(pDevice->hDevice, hMemory, nullptr);
        vkDestroyBuffer(pDevice->hDevice, hBuffer, nullptr);
        return heap;
    }

    zeroBytes(pOwner, sizeof(GfxGpuHeapOwner));
    pOwner->pDevice = pDevice;
    pOwner->hBuffer = hBuffer;
    pOwner->hMemory = hMemory;
    pOwner->sizeBytes = alignedSize;
    pOwner->isMapped = (pMapped != nullptr);
    pOwner->inUse = true;

    VkBufferDeviceAddressInfo bdaInfo{};
    bdaInfo.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
    bdaInfo.buffer = hBuffer;

    heap.pCpu = static_cast<u8*>(pMapped);
    heap.gpuAddress = vkGetBufferDeviceAddress(pDevice->hDevice, &bdaInfo);
    heap.sizeBytes = alignedSize;
    heap.pOwner = pOwner;
    return heap;
}

void gfxDestroyGpuHeap(GfxGpuHeap *pHeap)
{
    if ((pHeap == nullptr) || (pHeap->pOwner == nullptr))
    {
        return;
    }

    GfxGpuHeapOwner *pOwner = pHeap->pOwner;
    if ((pOwner->pDevice != nullptr) && (pOwner->pDevice->hDevice != VK_NULL_HANDLE))
    {
        if (pOwner->isMapped)
        {
            vkUnmapMemory(pOwner->pDevice->hDevice, pOwner->hMemory);
        }
        if (pOwner->hBuffer != VK_NULL_HANDLE)
        {
            vkDestroyBuffer(pOwner->pDevice->hDevice, pOwner->hBuffer, nullptr);
        }
        if (pOwner->hMemory != VK_NULL_HANDLE)
        {
            vkFreeMemory(pOwner->pDevice->hDevice, pOwner->hMemory, nullptr);
        }
    }

    zeroBytes(pOwner, sizeof(GfxGpuHeapOwner));
    pHeap->pCpu = nullptr;
    pHeap->gpuAddress = 0u;
    pHeap->sizeBytes = 0u;
    pHeap->pOwner = nullptr;
}

void gfxCopyGpuHeap(GfxCommandBuffer *pCommands, const GfxGpuHeap *pDst, u64 dstOffsetBytes,
                    const GfxGpuHeap *pSrc, u64 srcOffsetBytes, u64 sizeBytes)
{
    if ((pCommands == nullptr) || (pDst == nullptr) || (pSrc == nullptr) || (sizeBytes == 0u) ||
        (pDst->pOwner == nullptr) || (pSrc->pOwner == nullptr))
    {
        return;
    }

    const bool isInRange = (dstOffsetBytes <= pDst->sizeBytes) && (sizeBytes <= (pDst->sizeBytes - dstOffsetBytes)) &&
                           (srcOffsetBytes <= pSrc->sizeBytes) && (sizeBytes <= (pSrc->sizeBytes - srcOffsetBytes));
    if (!isInRange)
    {
        platformLogError("gfxCopyGpuHeap range is out of bounds.");
        return;
    }

    VkBufferCopy region{};
    region.srcOffset = srcOffsetBytes;
    region.dstOffset = dstOffsetBytes;
    region.size = sizeBytes;
    vkCmdCopyBuffer(pCommands->hCommandBuffer, pSrc->pOwner->hBuffer, pDst->pOwner->hBuffer, 1u, &region);

    VkMemoryBarrier2 barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;

    VkDependencyInfo depInfo{};
    depInfo.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    depInfo.memoryBarrierCount = 1u;
    depInfo.pMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(pCommands->hCommandBuffer, &depInfo);
}

static VkImageUsageFlags toVkImageUsage(u32 usage)
{
    VkImageUsageFlags flags = 0u;
    for (u32 i = 0u; i < ARRAY_COUNT(TextureUsageLut); i += 1u)
    {
        if ((usage & (1u << i)) != 0u)
        {
            flags |= TextureUsageLut[i];
        }
    }
    return flags;
}

static bool writeImageDescriptor(GfxDevice *pDevice, u32 descriptorIndex, VkDescriptorType type,
                                 const VkImageViewCreateInfo *pViewInfo)
{
    VkImageDescriptorInfoEXT imageInfo{};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_DESCRIPTOR_INFO_EXT;
    imageInfo.pView = pViewInfo;
    imageInfo.layout = VK_IMAGE_LAYOUT_GENERAL;

    VkResourceDescriptorInfoEXT resourceInfo{};
    resourceInfo.sType = VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT;
    resourceInfo.type = type;
    resourceInfo.data.pImage = &imageInfo;

    VkHostAddressRangeEXT range{};
    range.address = pDevice->descriptorHeap.pCpu + (descriptorIndex * pDevice->descriptorStrideBytes);
    range.size = static_cast<usize>(pDevice->descriptorStrideBytes);
    return vkWriteResourceDescriptorsEXT(pDevice->hDevice, 1u, &resourceInfo, &range) == VK_SUCCESS;
}

GfxRenderView *gfxCreateTexture(GfxDevice *pDevice, GfxCommandBuffer *pCommands, const GfxTextureDesc *pDesc)
{
    if ((pDevice == nullptr) || (pCommands == nullptr) || (pDesc == nullptr) ||
        (pDesc->extent.x == 0u) || (pDesc->extent.y == 0u) || (pDesc->mipCount > GfxMaxTextureMips))
    {
        return nullptr;
    }
    const u32 mipCount = glm::max(pDesc->mipCount, 1u);

    GfxRenderView *pTexture = nullptr;
    for (u32 i = 0u; i < MaxTextures; i += 1u)
    {
        if (!pDevice->texturePool[i].inUse)
        {
            pTexture = &pDevice->texturePool[i];
            break;
        }
    }
    if (pTexture == nullptr)
    {
        return nullptr;
    }

    zeroBytes(pTexture, sizeof(GfxRenderView));
    pTexture->pDevice = pDevice;
    pTexture->format = pDesc->format;
    pTexture->extent = pDesc->extent;
    pTexture->inUse = true;

    VkImageCreateInfo imageInfo{};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = toVkFormat(pDesc->format);
    imageInfo.extent.width = pDesc->extent.x;
    imageInfo.extent.height = pDesc->extent.y;
    imageInfo.extent.depth = 1u;
    imageInfo.mipLevels = mipCount;
    imageInfo.arrayLayers = 1u;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = toVkImageUsage(pDesc->usage);
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateImage(pDevice->hDevice, &imageInfo, nullptr, &pTexture->hImage) != VK_SUCCESS)
    {
        gfxDestroyTexture(pTexture);
        return nullptr;
    }

    VkMemoryRequirements memReqs{};
    vkGetImageMemoryRequirements(pDevice->hDevice, pTexture->hImage, &memReqs);

    VkMemoryAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocInfo.allocationSize = memReqs.size;
    allocInfo.memoryTypeIndex = findMemoryTypeIndex(pDevice->hPhysicalDevice, memReqs.memoryTypeBits,
                                                    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if ((allocInfo.memoryTypeIndex == InvalidMemoryTypeIndex) ||
        (vkAllocateMemory(pDevice->hDevice, &allocInfo, nullptr, &pTexture->hMemory) != VK_SUCCESS) ||
        (vkBindImageMemory(pDevice->hDevice, pTexture->hImage, pTexture->hMemory, 0u) != VK_SUCCESS))
    {
        gfxDestroyTexture(pTexture);
        return nullptr;
    }

    const bool isDepth = (pDesc->format == GfxFormat::D32Float) || (pDesc->format == GfxFormat::D16Unorm);
    VkImageViewCreateInfo viewInfo{};
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = pTexture->hImage;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = imageInfo.format;
    viewInfo.subresourceRange.aspectMask = isDepth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    viewInfo.subresourceRange.levelCount = 1u;
    viewInfo.subresourceRange.layerCount = 1u;

    bool ok = vkCreateImageView(pDevice->hDevice, &viewInfo, nullptr, &pTexture->hImageView) == VK_SUCCESS;
    if ((pDesc->usage & GfxTextureUsageSampled) != 0u)
    {
        VkImageViewCreateInfo sampledInfo = viewInfo;
        sampledInfo.subresourceRange.levelCount = mipCount;
        ok = ok && writeImageDescriptor(pDevice, gfxGetSampledIndex(pTexture), VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                                        &sampledInfo);
    }
    if ((pDesc->usage & GfxTextureUsageStorage) != 0u)
    {
        for (u32 mip = 0u; mip < mipCount; mip += 1u)
        {
            VkImageViewCreateInfo storageInfo = viewInfo;
            storageInfo.subresourceRange.baseMipLevel = mip;
            ok = ok && writeImageDescriptor(pDevice, gfxGetStorageIndex(pTexture, mip),
                                            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &storageInfo);
        }
    }
    if (!ok)
    {
        gfxDestroyTexture(pTexture);
        return nullptr;
    }

    transitionImageLayout(
        pCommands->hCommandBuffer,
        pTexture->hImage,
        viewInfo.subresourceRange.aspectMask,
        VK_IMAGE_LAYOUT_UNDEFINED,
        VK_IMAGE_LAYOUT_GENERAL,
        VK_PIPELINE_STAGE_2_NONE,
        0u,
        VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT
    );
    return pTexture;
}

void gfxDestroyTexture(GfxRenderView *pTexture)
{
    if ((pTexture == nullptr) || (pTexture->pDevice == nullptr))
    {
        return;
    }

    const VkDevice hDevice = pTexture->pDevice->hDevice;
    if (pTexture->hImageView != VK_NULL_HANDLE)
    {
        vkDestroyImageView(hDevice, pTexture->hImageView, nullptr);
    }
    if (pTexture->hImage != VK_NULL_HANDLE)
    {
        vkDestroyImage(hDevice, pTexture->hImage, nullptr);
    }
    if (pTexture->hMemory != VK_NULL_HANDLE)
    {
        vkFreeMemory(hDevice, pTexture->hMemory, nullptr);
    }

    zeroBytes(pTexture, sizeof(GfxRenderView));
}

void gfxCopyHeapToTexture(GfxCommandBuffer *pCommands, const GfxRenderView *pDst, u32 mip, const GfxGpuHeap *pSrc,
                          u64 srcOffsetBytes)
{
    if ((pCommands == nullptr) || (pDst == nullptr) || (pSrc == nullptr) || (pSrc->pOwner == nullptr))
    {
        return;
    }

    VkBufferImageCopy region{};
    region.bufferOffset = srcOffsetBytes;
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.mipLevel = mip;
    region.imageSubresource.layerCount = 1u;
    region.imageExtent.width = glm::max(pDst->extent.x >> mip, 1u);
    region.imageExtent.height = glm::max(pDst->extent.y >> mip, 1u);
    region.imageExtent.depth = 1u;
    vkCmdCopyBufferToImage(pCommands->hCommandBuffer, pSrc->pOwner->hBuffer, pDst->hImage, VK_IMAGE_LAYOUT_GENERAL,
                           1u, &region);
}

u32 gfxGetSampledIndex(const GfxRenderView *pTexture)
{
    const isize poolIndex = pTexture - pTexture->pDevice->texturePool;
    return static_cast<u32>(poolIndex) * DescriptorsPerTexture;
}

u32 gfxGetStorageIndex(const GfxRenderView *pTexture, u32 mip)
{
    return gfxGetSampledIndex(pTexture) + 1u + mip;
}

void gfxBarrier(GfxCommandBuffer *pCommands, u32 srcStages, u32 dstStages)
{
    if (pCommands == nullptr)
    {
        return;
    }

    VkMemoryBarrier2 barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    for (u32 i = 0u; i < ARRAY_COUNT(StageInfoLut); i += 1u)
    {
        if ((srcStages & (1u << i)) != 0u)
        {
            barrier.srcStageMask |= StageInfoLut[i].stages;
            barrier.srcAccessMask |= StageInfoLut[i].writes;
        }
        if ((dstStages & (1u << i)) != 0u)
        {
            barrier.dstStageMask |= StageInfoLut[i].stages;
            barrier.dstAccessMask |= StageInfoLut[i].reads | StageInfoLut[i].writes;
        }
    }

    VkDependencyInfo depInfo{};
    depInfo.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    depInfo.memoryBarrierCount = 1u;
    depInfo.pMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(pCommands->hCommandBuffer, &depInfo);
}

void gfxBlit(GfxCommandBuffer *pCommands, const GfxRenderView *pSrc, const GfxRenderView *pDst)
{
    if ((pCommands == nullptr) || (pSrc == nullptr) || (pDst == nullptr) || (pSrc->extent != pDst->extent))
    {
        return;
    }

    const VkOffset3D extent{ static_cast<i32>(pSrc->extent.x), static_cast<i32>(pSrc->extent.y), 1 };
    VkImageBlit2 region{};
    region.sType = VK_STRUCTURE_TYPE_IMAGE_BLIT_2;
    region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.srcSubresource.layerCount = 1u;
    region.srcOffsets[1] = extent;
    region.dstSubresource = region.srcSubresource;
    region.dstOffsets[1] = extent;

    VkBlitImageInfo2 blitInfo{};
    blitInfo.sType = VK_STRUCTURE_TYPE_BLIT_IMAGE_INFO_2;
    blitInfo.srcImage = pSrc->hImage;
    blitInfo.srcImageLayout = VK_IMAGE_LAYOUT_GENERAL;
    blitInfo.dstImage = pDst->hImage;
    blitInfo.dstImageLayout = VK_IMAGE_LAYOUT_GENERAL;
    blitInfo.regionCount = 1u;
    blitInfo.pRegions = &region;
    blitInfo.filter = VK_FILTER_NEAREST;
    vkCmdBlitImage2(pCommands->hCommandBuffer, &blitInfo);
}

void gfxBeginLabel(GfxCommandBuffer *pCommands, const char *pName)
{
    if ((pCommands == nullptr) || (pName == nullptr) || (vkCmdBeginDebugUtilsLabelEXT == nullptr))
    {
        return;
    }

    VkDebugUtilsLabelEXT label{};
    label.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
    label.pLabelName = pName;
    vkCmdBeginDebugUtilsLabelEXT(pCommands->hCommandBuffer, &label);
}

void gfxEndLabel(GfxCommandBuffer *pCommands)
{
    if ((pCommands == nullptr) || (vkCmdEndDebugUtilsLabelEXT == nullptr))
    {
        return;
    }

    vkCmdEndDebugUtilsLabelEXT(pCommands->hCommandBuffer);
}

void gfxResetTimestamps(GfxDevice *pDevice, u32 slotIndex)
{
    if ((pDevice == nullptr) || (pDevice->hTimestampQueryPool == VK_NULL_HANDLE) || (slotIndex >= GfxTimestampSlots))
    {
        return;
    }
    vkResetQueryPool(pDevice->hDevice, pDevice->hTimestampQueryPool, slotIndex * GfxTimestampsPerSlot,
                     GfxTimestampsPerSlot);
}

void gfxWriteTimestamp(GfxCommandBuffer *pCommands, u32 slotIndex, u32 timestampIndex)
{
    if ((pCommands == nullptr) || (pCommands->pDevice->hTimestampQueryPool == VK_NULL_HANDLE) ||
        (slotIndex >= GfxTimestampSlots) || (timestampIndex >= GfxTimestampsPerSlot))
    {
        return;
    }
    vkCmdWriteTimestamp2(pCommands->hCommandBuffer, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,
                         pCommands->pDevice->hTimestampQueryPool,
                         (slotIndex * GfxTimestampsPerSlot) + timestampIndex);
}

bool gfxReadTimestampsNs(const GfxDevice *pDevice, u32 slotIndex, u32 timestampCount, u64 *pOutTimesNs)
{
    if ((pDevice == nullptr) || (pOutTimesNs == nullptr) || (pDevice->hTimestampQueryPool == VK_NULL_HANDLE) ||
        (slotIndex >= GfxTimestampSlots) || (timestampCount == 0u) || (timestampCount > GfxTimestampsPerSlot))
    {
        return false;
    }

    u64 ticks[GfxTimestampsPerSlot];
    const VkResult vkResult = vkGetQueryPoolResults(pDevice->hDevice, pDevice->hTimestampQueryPool,
                                                    slotIndex * GfxTimestampsPerSlot, timestampCount,
                                                    timestampCount * sizeof(u64), ticks, sizeof(u64),
                                                    VK_QUERY_RESULT_64_BIT);
    if (vkResult != VK_SUCCESS)
    {
        return false;
    }

    // Converting offsets instead of absolute times keeps full precision however long the machine has been running.
    for (u32 i = 0u; i < timestampCount; i += 1u)
    {
        const u64 elapsedTicks = (ticks[i] > ticks[0]) ? (ticks[i] - ticks[0]) : 0u;
        pOutTimesNs[i] = static_cast<u64>(static_cast<f64>(elapsedTicks) *
                                          static_cast<f64>(pDevice->caps.timestampPeriodNs));
    }
    return true;
}

GfxResult gfxSetPresentMode(GfxDevice *pDevice, GfxPresentMode mode)
{
    if (pDevice == nullptr)
    {
        return GfxResult::InvalidArgument;
    }

    if (pDevice->swapchain.requestedPresentMode == mode)
    {
        return GfxResult::Success;
    }

    pDevice->swapchain.requestedPresentMode = mode;
    pDevice->swapchain.presentModeDirty = true;
    pDevice->swapchain.recreateRequired = true;
    return GfxResult::Success;
}

void gfxWaitIdle(GfxDevice *pDevice)
{
    if ((pDevice != nullptr) && (pDevice->hDevice != VK_NULL_HANDLE))
    {
        vkDeviceWaitIdle(pDevice->hDevice);
    }
}

GfxTimelineSemaphore *gfxCreateTimelineSemaphore(GfxDevice *pDevice, u64 initialValue)
{
    if ((pDevice == nullptr) || (pDevice->hDevice == VK_NULL_HANDLE))
    {
        return nullptr;
    }

    GfxTimelineSemaphore *pSemaphore = nullptr;
    for (u32 i = 0u; i < MaxTimelineSemaphores; i += 1u)
    {
        if (!pDevice->timelinePool[i].inUse)
        {
            pSemaphore = &pDevice->timelinePool[i];
            break;
        }
    }
    if (pSemaphore == nullptr)
    {
        return nullptr;
    }
    zeroBytes(pSemaphore, sizeof(GfxTimelineSemaphore));

    VkSemaphoreTypeCreateInfo typeInfo{};
    typeInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
    typeInfo.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    typeInfo.initialValue = initialValue;

    VkSemaphoreCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    createInfo.pNext = &typeInfo;

    if (vkCreateSemaphore(pDevice->hDevice, &createInfo, nullptr, &pSemaphore->hSemaphore) != VK_SUCCESS)
    {
        return nullptr;
    }

    pSemaphore->pDevice = pDevice;
    pSemaphore->inUse = true;
    return pSemaphore;
}

void gfxDestroyTimelineSemaphore(GfxTimelineSemaphore *pSemaphore)
{
    if (pSemaphore == nullptr)
    {
        return;
    }

    if ((pSemaphore->pDevice != nullptr) && (pSemaphore->hSemaphore != VK_NULL_HANDLE))
    {
        vkDestroySemaphore(pSemaphore->pDevice->hDevice, pSemaphore->hSemaphore, nullptr);
    }

    zeroBytes(pSemaphore, sizeof(GfxTimelineSemaphore));
}

void gfxWaitTimeline(GfxTimelinePoint point)
{
    if ((point.pSemaphore == nullptr) || (point.pSemaphore->pDevice == nullptr) || (point.value == 0u))
    {
        return;
    }

    waitTimelineValueRaw(point.pSemaphore->pDevice->hDevice, point.pSemaphore->hSemaphore, point.value);
}

GfxCommandPool *gfxCreateCommandPool(GfxDevice *pDevice)
{
    if ((pDevice == nullptr) || (pDevice->hDevice == VK_NULL_HANDLE))
    {
        return nullptr;
    }

    GfxCommandPool *pPool = nullptr;
    for (u32 i = 0u; i < MaxCommandPools; i += 1u)
    {
        if (!pDevice->commandPoolStorage[i].inUse)
        {
            pPool = &pDevice->commandPoolStorage[i];
            break;
        }
    }
    if (pPool == nullptr)
    {
        return nullptr;
    }
    zeroBytes(pPool, sizeof(GfxCommandPool));

    VkCommandPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.queueFamilyIndex = pDevice->queueFamilyIndex;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;

    if (vkCreateCommandPool(pDevice->hDevice, &poolInfo, nullptr, &pPool->hPool) != VK_SUCCESS)
    {
        return nullptr;
    }

    VkCommandBuffer vkBuffers[MaxCommandBuffersPerPool];
    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool = pPool->hPool;
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = MaxCommandBuffersPerPool;

    if (vkAllocateCommandBuffers(pDevice->hDevice, &allocInfo, vkBuffers) != VK_SUCCESS)
    {
        vkDestroyCommandPool(pDevice->hDevice, pPool->hPool, nullptr);
        pPool->hPool = VK_NULL_HANDLE;
        return nullptr;
    }

    pPool->pDevice = pDevice;
    pPool->nextBufferIndex = 0u;
    pPool->inUse = true;
    for (u32 i = 0u; i < MaxCommandBuffersPerPool; i += 1u)
    {
        pPool->buffers[i].pDevice = pDevice;
        pPool->buffers[i].hCommandBuffer = vkBuffers[i];
        pPool->buffers[i].swapchainImageIndex = MaxSwapchainImages;
        pPool->buffers[i].hasAcquiredSwapchain = false;
        pPool->buffers[i].isRecording = false;
    }

    return pPool;
}

void gfxDestroyCommandPool(GfxCommandPool *pPool)
{
    if (pPool == nullptr)
    {
        return;
    }

    if ((pPool->pDevice != nullptr) && (pPool->hPool != VK_NULL_HANDLE))
    {
        vkDestroyCommandPool(pPool->pDevice->hDevice, pPool->hPool, nullptr);
    }

    zeroBytes(pPool, sizeof(GfxCommandPool));
}

void gfxResetCommandPool(GfxCommandPool *pPool)
{
    if ((pPool == nullptr) || (pPool->pDevice == nullptr))
    {
        return;
    }

    vkResetCommandPool(pPool->pDevice->hDevice, pPool->hPool, 0u);
    pPool->nextBufferIndex = 0u;
    for (u32 i = 0u; i < MaxCommandBuffersPerPool; i += 1u)
    {
        pPool->buffers[i].swapchainImageIndex = MaxSwapchainImages;
        pPool->buffers[i].hasAcquiredSwapchain = false;
        pPool->buffers[i].isRecording = false;
    }
}

GfxCommandBuffer *gfxBeginCommands(GfxCommandPool *pPool)
{
    if ((pPool == nullptr) || (pPool->nextBufferIndex >= MaxCommandBuffersPerPool))
    {
        return nullptr;
    }

    GfxCommandBuffer *pCmd = &pPool->buffers[pPool->nextBufferIndex];
    pPool->nextBufferIndex += 1u;

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

    if (vkBeginCommandBuffer(pCmd->hCommandBuffer, &beginInfo) != VK_SUCCESS)
    {
        return nullptr;
    }

    const GfxDevice *pDevice = pCmd->pDevice;
    VkBindHeapInfoEXT heapInfo{};
    heapInfo.sType = VK_STRUCTURE_TYPE_BIND_HEAP_INFO_EXT;
    heapInfo.heapRange.address = pDevice->descriptorHeap.gpuAddress;
    heapInfo.heapRange.size = (pDevice->descriptorStrideBytes * MaxDescriptors) + pDevice->descriptorHeapReservedBytes;
    heapInfo.reservedRangeOffset = pDevice->descriptorStrideBytes * MaxDescriptors;
    heapInfo.reservedRangeSize = pDevice->descriptorHeapReservedBytes;
    vkCmdBindResourceHeapEXT(pCmd->hCommandBuffer, &heapInfo);

    VkBindHeapInfoEXT samplerHeapInfo{};
    samplerHeapInfo.sType = VK_STRUCTURE_TYPE_BIND_HEAP_INFO_EXT;
    samplerHeapInfo.heapRange.address = pDevice->samplerHeap.gpuAddress;
    samplerHeapInfo.heapRange.size = (pDevice->samplerStrideBytes * SamplerCount) + pDevice->samplerHeapReservedBytes;
    samplerHeapInfo.reservedRangeOffset = pDevice->samplerStrideBytes * SamplerCount;
    samplerHeapInfo.reservedRangeSize = pDevice->samplerHeapReservedBytes;
    vkCmdBindSamplerHeapEXT(pCmd->hCommandBuffer, &samplerHeapInfo);

    pCmd->swapchainImageIndex = MaxSwapchainImages;
    pCmd->hasAcquiredSwapchain = false;
    pCmd->isRecording = true;
    pCmd->pActivePso = nullptr;
    return pCmd;
}

void gfxEndCommands(GfxCommandBuffer *pCommands)
{
    if ((pCommands == nullptr) || !pCommands->isRecording)
    {
        return;
    }

    if (pCommands->hasAcquiredSwapchain)
    {
        // The dst stage must match the hRenderFinished signal stage so present waits for the layout transition.
        transitionImageLayout(
            pCommands->hCommandBuffer,
            pCommands->pDevice->swapchain.hImages[pCommands->swapchainImageIndex],
            VK_IMAGE_ASPECT_COLOR_BIT,
            VK_IMAGE_LAYOUT_GENERAL,
            VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            0u
        );
    }

    vkEndCommandBuffer(pCommands->hCommandBuffer);
    pCommands->isRecording = false;
}

GfxSwapchainFrame gfxAcquire(GfxCommandBuffer *pCommands, const PlatformNativeWindow *pNativeWindow)
{
    GfxSwapchainFrame frame{};
    if ((pCommands == nullptr) || (pCommands->pDevice == nullptr) || (pNativeWindow == nullptr))
    {
        frame.result = GfxResult::InvalidArgument;
        return frame;
    }

    GfxDevice *pDevice = pCommands->pDevice;
    GfxSwapchain *pSwapchain = &pDevice->swapchain;

    collectRetiredSwapchains(pDevice, false);

    // Wayland compositors do not always invalidate the old swapchain on resize.
    if (pNativeWindow->extent != pDevice->requestedExtent)
    {
        pDevice->requestedExtent = pNativeWindow->extent;
        pSwapchain->recreateRequired = true;
    }

    if ((pDevice->requestedExtent.x == 0u) || (pDevice->requestedExtent.y == 0u))
    {
        return frame;
    }

    for (u32 attempt = 0u; attempt < 3u; attempt += 1u)
    {
        if ((pSwapchain->hSwapchain == VK_NULL_HANDLE) || pSwapchain->recreateRequired)
        {
            frame.result = createOrRecreateSwapchain(pDevice);
            if (frame.result == GfxResult::DeviceLost)
            {
                return frame;
            }
            if (frame.result != GfxResult::Success)
            {
                pSwapchain->recreateRequired = true;
                continue;
            }
            if ((pSwapchain->hSwapchain == VK_NULL_HANDLE) ||
                (pSwapchain->extent.x == 0u) || (pSwapchain->extent.y == 0u))
            {
                return frame;
            }
        }

        const u32 contextIndex = pSwapchain->nextContextIndex;
        GfxPresentContext *pContext = &pSwapchain->contexts[contextIndex];
        if (pContext->isPending)
        {
            waitTimelineValueRaw(pDevice->hDevice, pSwapchain->hPresentTimeline, pContext->completionValue);
            pContext->isPending = false;
        }

        u32 imageIndex = 0u;
        const VkResult vkResult = vkAcquireNextImageKHR(
            pDevice->hDevice,
            pSwapchain->hSwapchain,
            InfiniteTimeoutNs,
            pContext->hImageAcquired,
            VK_NULL_HANDLE,
            &imageIndex
        );

        if (vkResult == VK_ERROR_OUT_OF_DATE_KHR)
        {
            pSwapchain->recreateRequired = true;
            continue;
        }

        if ((vkResult != VK_SUCCESS) && (vkResult != VK_SUBOPTIMAL_KHR))
        {
            frame.result = mapVkResult(vkResult);
            return frame;
        }

        if (vkResult == VK_SUBOPTIMAL_KHR)
        {
            pSwapchain->recreateRequired = true;
        }

        if (pSwapchain->imageLastSubmitValue[imageIndex] > 0u)
        {
            waitTimelineValueRaw(pDevice->hDevice, pSwapchain->hPresentTimeline,
                                 pSwapchain->imageLastSubmitValue[imageIndex]);
        }

        pSwapchain->activeContextIndex = contextIndex;
        pSwapchain->nextContextIndex = (contextIndex + 1u) % MaxPresentContexts;
        pSwapchain->acquiredImageIndex = imageIndex;
        pSwapchain->acquired = true;

        pCommands->swapchainImageIndex = imageIndex;
        pCommands->hasAcquiredSwapchain = true;

        transitionImageLayout(
            pCommands->hCommandBuffer,
            pSwapchain->hImages[imageIndex],
            VK_IMAGE_ASPECT_COLOR_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_GENERAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            0u,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT |
            VK_ACCESS_2_TRANSFER_WRITE_BIT
        );

        frame.pRenderView = &pSwapchain->views[imageIndex];
        frame.extent = pSwapchain->extent;
        return frame;
    }

    return frame;
}

static void fillCommandInfos(const GfxSubmitDesc *pDesc, VkCommandBufferSubmitInfo *pOutInfos)
{
    for (u32 i = 0u; i < pDesc->commandCount; i += 1u)
    {
        pOutInfos[i] = VkCommandBufferSubmitInfo{};
        pOutInfos[i].sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
        pOutInfos[i].commandBuffer = pDesc->ppCommands[i]->hCommandBuffer;
    }
}

static VkSemaphoreSubmitInfo toSemaphoreSubmitInfo(const GfxTimelinePoint &point)
{
    VkSemaphoreSubmitInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    info.semaphore = point.pSemaphore->hSemaphore;
    info.value = point.value;
    info.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    return info;
}

GfxResult gfxSubmit(GfxDevice *pDevice, const GfxSubmitDesc *pDesc)
{
    if ((pDevice == nullptr) || (pDesc == nullptr) || (pDesc->ppCommands == nullptr) || (pDesc->commandCount == 0u) ||
        (pDesc->commandCount > MaxCommandBuffersPerPool) || (pDesc->waitCount > MaxSubmitWaits))
    {
        return GfxResult::InvalidArgument;
    }

    VkCommandBufferSubmitInfo cmdInfos[MaxCommandBuffersPerPool];
    fillCommandInfos(pDesc, cmdInfos);

    VkSemaphoreSubmitInfo waitInfos[MaxSubmitWaits];
    u32 waitCount = 0u;
    for (u32 i = 0u; i < pDesc->waitCount; i += 1u)
    {
        if (pDesc->pWaits[i].pSemaphore != nullptr)
        {
            waitInfos[waitCount] = toSemaphoreSubmitInfo(pDesc->pWaits[i]);
            waitCount += 1u;
        }
    }

    VkSemaphoreSubmitInfo signalInfo{};
    const bool hasCompletion = pDesc->completion.pSemaphore != nullptr;
    if (hasCompletion)
    {
        signalInfo = toSemaphoreSubmitInfo(pDesc->completion);
    }

    VkSubmitInfo2 submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submitInfo.waitSemaphoreInfoCount = waitCount;
    submitInfo.pWaitSemaphoreInfos = waitInfos;
    submitInfo.commandBufferInfoCount = pDesc->commandCount;
    submitInfo.pCommandBufferInfos = cmdInfos;
    submitInfo.signalSemaphoreInfoCount = hasCompletion ? 1u : 0u;
    submitInfo.pSignalSemaphoreInfos = &signalInfo;

    const VkResult vkResult = vkQueueSubmit2(pDevice->hQueue, 1u, &submitInfo, VK_NULL_HANDLE);
    if (vkResult != VK_SUCCESS)
    {
        platformLogError("vkQueueSubmit2 failed.");
    }
    return mapVkResult(vkResult);
}

GfxResult gfxSubmitAndPresent(GfxDevice *pDevice, const GfxSubmitDesc *pDesc, bool *pOutPresented)
{
    if ((pDevice == nullptr) || (pDesc == nullptr) || (pOutPresented == nullptr))
    {
        return GfxResult::InvalidArgument;
    }

    *pOutPresented = false;

    // One wait slot is reserved for the swapchain image-acquired semaphore.
    if ((pDesc->ppCommands == nullptr) || (pDesc->commandCount == 0u) ||
        (pDesc->commandCount > MaxCommandBuffersPerPool) || (pDesc->waitCount >= MaxSubmitWaits))
    {
        return GfxResult::InvalidArgument;
    }

    GfxSwapchain *pSwapchain = &pDevice->swapchain;
    if (!pSwapchain->acquired)
    {
        return GfxResult::InvalidArgument;
    }

    const u32 imageIndex = pSwapchain->acquiredImageIndex;
    const u32 contextIndex = pSwapchain->activeContextIndex;
    GfxPresentContext *pContext = &pSwapchain->contexts[contextIndex];

    VkCommandBufferSubmitInfo cmdInfos[MaxCommandBuffersPerPool];
    fillCommandInfos(pDesc, cmdInfos);

    VkSemaphoreSubmitInfo waitInfos[MaxSubmitWaits];
    u32 waitCount = 0u;
    waitInfos[waitCount] = VkSemaphoreSubmitInfo{};
    waitInfos[waitCount].sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    waitInfos[waitCount].semaphore = pContext->hImageAcquired;
    waitInfos[waitCount].stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    waitCount += 1u;

    for (u32 i = 0u; i < pDesc->waitCount; i += 1u)
    {
        if (pDesc->pWaits[i].pSemaphore == nullptr)
        {
            continue;
        }
        waitInfos[waitCount] = toSemaphoreSubmitInfo(pDesc->pWaits[i]);
        waitCount += 1u;
    }

    const u64 presentTimelineValue = pSwapchain->nextPresentValue + 1u;

    VkSemaphoreSubmitInfo signalInfos[3];
    u32 signalCount = 0u;
    signalInfos[signalCount] = VkSemaphoreSubmitInfo{};
    signalInfos[signalCount].sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    signalInfos[signalCount].semaphore = pSwapchain->hRenderFinished[imageIndex];
    signalInfos[signalCount].stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    signalCount += 1u;

    signalInfos[signalCount] = VkSemaphoreSubmitInfo{};
    signalInfos[signalCount].sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    signalInfos[signalCount].semaphore = pSwapchain->hPresentTimeline;
    signalInfos[signalCount].value = presentTimelineValue;
    signalInfos[signalCount].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    signalCount += 1u;

    if (pDesc->completion.pSemaphore != nullptr)
    {
        signalInfos[signalCount] = toSemaphoreSubmitInfo(pDesc->completion);
        signalCount += 1u;
    }

    VkSubmitInfo2 submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submitInfo.waitSemaphoreInfoCount = waitCount;
    submitInfo.pWaitSemaphoreInfos = waitInfos;
    submitInfo.commandBufferInfoCount = pDesc->commandCount;
    submitInfo.pCommandBufferInfos = cmdInfos;
    submitInfo.signalSemaphoreInfoCount = signalCount;
    submitInfo.pSignalSemaphoreInfos = signalInfos;

    const VkResult submitResult = vkQueueSubmit2(pDevice->hQueue, 1u, &submitInfo, VK_NULL_HANDLE);
    if (submitResult != VK_SUCCESS)
    {
        platformLogError("vkQueueSubmit2 failed.");
        pSwapchain->acquired = false;
        return mapVkResult(submitResult);
    }

    pSwapchain->nextPresentValue = presentTimelineValue;
    pContext->completionValue = presentTimelineValue;
    pContext->isPending = true;
    pSwapchain->imageLastSubmitValue[imageIndex] = presentTimelineValue;
    pSwapchain->frameCounter += 1u;

    VkSwapchainPresentFenceInfoKHR presentFenceInfo{};
    const VkFence hPresentFence = pSwapchain->hImagePresentFence[imageIndex];
    const bool usePresentFence = pDevice->hasSwapchainMaintenance1 && (hPresentFence != VK_NULL_HANDLE);
    if (usePresentFence)
    {
        if (pSwapchain->imagePresented[imageIndex])
        {
            vkWaitForFences(pDevice->hDevice, 1u, &hPresentFence, VK_TRUE, InfiniteTimeoutNs);
            vkResetFences(pDevice->hDevice, 1u, &hPresentFence);
            pSwapchain->imagePresented[imageIndex] = false;
        }
        presentFenceInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_KHR;
        presentFenceInfo.swapchainCount = 1u;
        presentFenceInfo.pFences = &hPresentFence;
    }

    VkPresentInfoKHR presentInfo{};
    presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    presentInfo.pNext = usePresentFence ? &presentFenceInfo : nullptr;
    presentInfo.waitSemaphoreCount = 1u;
    presentInfo.pWaitSemaphores = &pSwapchain->hRenderFinished[imageIndex];
    presentInfo.swapchainCount = 1u;
    presentInfo.pSwapchains = &pSwapchain->hSwapchain;
    presentInfo.pImageIndices = &imageIndex;

    const VkResult presentResult = vkQueuePresentKHR(pDevice->hQueue, &presentInfo);
    pSwapchain->acquired = false;
    pSwapchain->acquiredImageIndex = MaxSwapchainImages;

    // Out-of-date and surface-lost presents are still enqueued, so their fence and semaphore remain in use.
    const bool wasPresented = (presentResult == VK_SUCCESS) || (presentResult == VK_SUBOPTIMAL_KHR);
    const bool wasEnqueued = wasPresented || (presentResult == VK_ERROR_OUT_OF_DATE_KHR) ||
                             (presentResult == VK_ERROR_SURFACE_LOST_KHR);
    pSwapchain->imagePresented[imageIndex] = usePresentFence && wasEnqueued;

    if ((presentResult == VK_ERROR_OUT_OF_DATE_KHR) || (presentResult == VK_SUBOPTIMAL_KHR))
    {
        pSwapchain->recreateRequired = true;
    }

    *pOutPresented = wasPresented;
    if (wasPresented || (presentResult == VK_ERROR_OUT_OF_DATE_KHR))
    {
        return GfxResult::Success;
    }

    platformLogError("vkQueuePresentKHR failed.");
    return mapVkResult(presentResult);
}

void gfxBeginRendering(GfxCommandBuffer *pCommands, const GfxRenderingDesc *pDesc)
{
    if ((pCommands == nullptr) || (pDesc == nullptr) || ((pDesc->colorCount == 0u) && (pDesc->pDepth == nullptr)) ||
        ((pDesc->colorCount > 0u) && (pDesc->pColors == nullptr)))
    {
        return;
    }

    const u32 count = (pDesc->colorCount > MaxColorAttachments) ? MaxColorAttachments : pDesc->colorCount;
    VkRenderingAttachmentInfo colorAttachments[MaxColorAttachments];
    glm::uvec2 renderExtent = (count == 0u) ? pDesc->pDepth->pRenderView->extent : glm::uvec2(0u);

    for (u32 i = 0u; i < count; i += 1u)
    {
        const GfxColorAttachment *pAtt = &pDesc->pColors[i];
        colorAttachments[i] = VkRenderingAttachmentInfo{};
        colorAttachments[i].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        colorAttachments[i].imageView = pAtt->pRenderView->hImageView;
        colorAttachments[i].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        colorAttachments[i].loadOp = LoadOpLut[static_cast<u32>(pAtt->load)];
        colorAttachments[i].storeOp = StoreOpLut[static_cast<u32>(pAtt->store)];
        const bool isInteger = pAtt->pRenderView->format == GfxFormat::R32Uint;
        for (glm::length_t channel = 0; channel < 4; channel += 1)
        {
            if (isInteger)
            {
                colorAttachments[i].clearValue.color.uint32[channel] = pAtt->clearUint[channel];
            }
            else
            {
                colorAttachments[i].clearValue.color.float32[channel] = pAtt->clear[channel];
            }
        }

        if (i == 0u)
        {
            renderExtent = pAtt->pRenderView->extent;
        }
    }

    VkRenderingInfo renderingInfo{};
    renderingInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    renderingInfo.renderArea.offset.x = 0;
    renderingInfo.renderArea.offset.y = 0;
    renderingInfo.renderArea.extent.width = renderExtent.x;
    renderingInfo.renderArea.extent.height = renderExtent.y;
    renderingInfo.layerCount = 1u;
    renderingInfo.colorAttachmentCount = count;
    renderingInfo.pColorAttachments = colorAttachments;

    VkRenderingAttachmentInfo depthAttachment{};
    if ((pDesc->pDepth != nullptr) && (pDesc->pDepth->pRenderView != nullptr))
    {
        depthAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        depthAttachment.imageView = pDesc->pDepth->pRenderView->hImageView;
        depthAttachment.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        depthAttachment.loadOp = LoadOpLut[static_cast<u32>(pDesc->pDepth->load)];
        depthAttachment.storeOp = StoreOpLut[static_cast<u32>(pDesc->pDepth->store)];
        depthAttachment.clearValue.depthStencil.depth = pDesc->pDepth->clear;
        renderingInfo.pDepthAttachment = &depthAttachment;
    }

    vkCmdBeginRendering(pCommands->hCommandBuffer, &renderingInfo);
    setDefaultGraphicsDynamicState(pCommands->hCommandBuffer, renderExtent, count);
    pCommands->pActivePso = nullptr;
}

void gfxEndRendering(GfxCommandBuffer *pCommands)
{
    if (pCommands == nullptr)
    {
        return;
    }

    vkCmdEndRendering(pCommands->hCommandBuffer);
}

void gfxSetViewport(GfxCommandBuffer *pCommands, const GfxViewport *pViewport)
{
    if ((pCommands == nullptr) || (pViewport == nullptr))
    {
        return;
    }

    VkViewport vkViewport{};
    vkViewport.x = pViewport->origin.x;
    vkViewport.y = pViewport->origin.y;
    vkViewport.width = pViewport->extent.x;
    vkViewport.height = pViewport->extent.y;
    vkViewport.minDepth = pViewport->depthRange.x;
    vkViewport.maxDepth = pViewport->depthRange.y;
    vkCmdSetViewportWithCount(pCommands->hCommandBuffer, 1u, &vkViewport);
}

void gfxSetScissor(GfxCommandBuffer *pCommands, const GfxScissor *pScissor)
{
    if ((pCommands == nullptr) || (pScissor == nullptr))
    {
        return;
    }

    VkRect2D vkScissor{};
    vkScissor.offset.x = pScissor->offset.x;
    vkScissor.offset.y = pScissor->offset.y;
    vkScissor.extent.width = pScissor->extent.x;
    vkScissor.extent.height = pScissor->extent.y;
    vkCmdSetScissorWithCount(pCommands->hCommandBuffer, 1u, &vkScissor);
}

static VkShaderCreateInfoEXT makeShaderInfo(const GfxShaderStage &stage, const AssetShaderHeader &header)
{
    VkShaderCreateInfoEXT info{};
    info.sType = VK_STRUCTURE_TYPE_SHADER_CREATE_INFO_EXT;
    info.flags = VK_SHADER_CREATE_DESCRIPTOR_HEAP_BIT_EXT;
    info.stage = StageFlagLut[header.stage];
    info.codeType = VK_SHADER_CODE_TYPE_SPIRV_EXT;
    info.codeSize = static_cast<usize>(header.spvSizeBytes);
    info.pCode = stage.pBlobBytes + header.spvOffsetBytes;
    info.pName = header.entryPoint;
    return info;
}

static GfxPso *allocatePso(GfxDevice *pDevice)
{
    for (u32 i = 0u; i < MaxPsos; i += 1u)
    {
        GfxPso *pPso = &pDevice->psoPool[i];
        if (!pPso->inUse)
        {
            zeroBytes(pPso, sizeof(GfxPso));
            pPso->pDevice = pDevice;
            pPso->inUse = true;
            return pPso;
        }
    }
    platformLogError("PSO pool is full.");
    return nullptr;
}

GfxPso *gfxCreateComputePso(GfxDevice *pDevice, const GfxShaderStage *pStage)
{
    if ((pDevice == nullptr) || (pStage == nullptr))
    {
        return nullptr;
    }

    const AssetShaderHeader *pHeader = nullptr;
    if (!validateShaderBlob(pStage->pBlobBytes, pStage->blobSizeBytes, AssetShaderStage::Compute, &pHeader))
    {
        platformLogError("Invalid compute shader .shdr blob.");
        return nullptr;
    }

    GfxPso *pPso = allocatePso(pDevice);
    if (pPso == nullptr)
    {
        return nullptr;
    }

    const VkShaderCreateInfoEXT createInfo = makeShaderInfo(*pStage, *pHeader);
    if (vkCreateShadersEXT(pDevice->hDevice, 1u, &createInfo, nullptr, &pPso->hComputeShader) != VK_SUCCESS)
    {
        platformLogError("vkCreateShadersEXT failed for compute PSO.");
        gfxDestroyPso(pPso);
        return nullptr;
    }
    return pPso;
}

GfxPso *gfxCreateGraphicsPso(GfxDevice *pDevice, const GfxGraphicsPsoDesc *pDesc)
{
    if ((pDevice == nullptr) || (pDesc == nullptr))
    {
        return nullptr;
    }

    const AssetShaderHeader *pGeometryHeader = nullptr;
    const AssetShaderHeader *pFragHeader = nullptr;

    const bool usesMeshShader = (pDesc->mesh.pBlobBytes != nullptr);
    const GfxShaderStage *pGeometryStage = usesMeshShader ? &pDesc->mesh : &pDesc->vertex;
    const AssetShaderStage geometryStage = usesMeshShader ? AssetShaderStage::Mesh : AssetShaderStage::Vertex;
    if (usesMeshShader && (pDesc->vertex.pBlobBytes != nullptr))
    {
        platformLogError("A graphics PSO cannot have both a vertex and a mesh shader.");
        return nullptr;
    }

    if (!validateShaderBlob(pGeometryStage->pBlobBytes, pGeometryStage->blobSizeBytes, geometryStage,
                            &pGeometryHeader))
    {
        platformLogError(usesMeshShader ? "Invalid mesh shader .shdr blob." : "Invalid vertex shader .shdr blob.");
        return nullptr;
    }

    const bool hasFragment = (pDesc->fragment.pBlobBytes != nullptr) && (pDesc->fragment.blobSizeBytes > 0u);
    if (hasFragment && !validateShaderBlob(pDesc->fragment.pBlobBytes, pDesc->fragment.blobSizeBytes,
                                           AssetShaderStage::Fragment, &pFragHeader))
    {
        platformLogError("Invalid fragment shader .shdr blob.");
        return nullptr;
    }

    VkShaderCreateInfoEXT createInfos[2];
    u32 shaderCount = 1u;
    createInfos[0] = makeShaderInfo(*pGeometryStage, *pGeometryHeader);
    if (usesMeshShader)
    {
        createInfos[0].flags |= VK_SHADER_CREATE_NO_TASK_SHADER_BIT_EXT;
    }
    if (hasFragment)
    {
        createInfos[0].flags |= VK_SHADER_CREATE_LINK_STAGE_BIT_EXT;
        createInfos[0].nextStage = VK_SHADER_STAGE_FRAGMENT_BIT;
        createInfos[1] = makeShaderInfo(pDesc->fragment, *pFragHeader);
        createInfos[1].flags |= VK_SHADER_CREATE_LINK_STAGE_BIT_EXT;
        shaderCount = 2u;
    }

    GfxPso *pPso = allocatePso(pDevice);
    if (pPso == nullptr)
    {
        return nullptr;
    }

    VkShaderEXT shaders[2] = { VK_NULL_HANDLE, VK_NULL_HANDLE };
    const VkResult vkResult = vkCreateShadersEXT(pDevice->hDevice, shaderCount, createInfos, nullptr, shaders);
    pPso->hVertexShader = usesMeshShader ? VK_NULL_HANDLE : shaders[0];
    pPso->hMeshShader = usesMeshShader ? shaders[0] : VK_NULL_HANDLE;
    pPso->hFragmentShader = shaders[1];
    if (vkResult != VK_SUCCESS)
    {
        platformLogError("vkCreateShadersEXT failed for graphics PSO.");
        gfxDestroyPso(pPso);
        return nullptr;
    }

    pPso->depthMode = pDesc->depthMode;
    pPso->cullMode = pDesc->cullMode;
    pPso->colorTargetCount = (pDesc->colorTargetCount > MaxColorAttachments)
        ? MaxColorAttachments
        : pDesc->colorTargetCount;

    for (u32 i = 0u; i < pPso->colorTargetCount; i += 1u)
    {
        pPso->writeMasks[i] = (pDesc->pColorTargets[i].writeMask == 0u)
            ? static_cast<u8>(0x0Fu)
            : pDesc->pColorTargets[i].writeMask;
        pPso->alphaBlends[i] = pDesc->pColorTargets[i].alphaBlend;
    }

    return pPso;
}

void gfxDestroyPso(GfxPso *pPso)
{
    if (pPso == nullptr)
    {
        return;
    }

    if (pPso->pDevice != nullptr)
    {
        if (pPso->hVertexShader != VK_NULL_HANDLE)
        {
            vkDestroyShaderEXT(pPso->pDevice->hDevice, pPso->hVertexShader, nullptr);
        }
        if (pPso->hMeshShader != VK_NULL_HANDLE)
        {
            vkDestroyShaderEXT(pPso->pDevice->hDevice, pPso->hMeshShader, nullptr);
        }
        if (pPso->hFragmentShader != VK_NULL_HANDLE)
        {
            vkDestroyShaderEXT(pPso->pDevice->hDevice, pPso->hFragmentShader, nullptr);
        }
        if (pPso->hComputeShader != VK_NULL_HANDLE)
        {
            vkDestroyShaderEXT(pPso->pDevice->hDevice, pPso->hComputeShader, nullptr);
        }
    }

    zeroBytes(pPso, sizeof(GfxPso));
}

void gfxBindPso(GfxCommandBuffer *pCommands, const GfxPso *pPso)
{
    if ((pCommands == nullptr) || (pPso == nullptr))
    {
        return;
    }

    pCommands->pActivePso = pPso;
    if (pPso->hComputeShader != VK_NULL_HANDLE)
    {
        const VkShaderStageFlagBits computeStage = VK_SHADER_STAGE_COMPUTE_BIT;
        vkCmdBindShadersEXT(pCommands->hCommandBuffer, 1u, &computeStage, &pPso->hComputeShader);
        return;
    }

    // Unused stages must be bound to null explicitly for every enabled shader feature.
    const VkShaderStageFlagBits stages[4] =
    {
        VK_SHADER_STAGE_VERTEX_BIT,
        VK_SHADER_STAGE_GEOMETRY_BIT,
        VK_SHADER_STAGE_MESH_BIT_EXT,
        VK_SHADER_STAGE_FRAGMENT_BIT
    };
    const VkShaderEXT shaders[4] =
    {
        pPso->hVertexShader,
        VK_NULL_HANDLE,
        pPso->hMeshShader,
        pPso->hFragmentShader
    };

    vkCmdBindShadersEXT(pCommands->hCommandBuffer, 4u, stages, shaders);
    vkCmdSetCullMode(pCommands->hCommandBuffer, CullModeLut[static_cast<u32>(pPso->cullMode)]);
    vkCmdSetDepthTestEnable(pCommands->hCommandBuffer,
                            (pPso->depthMode != GfxDepthMode::Disabled) ? VK_TRUE : VK_FALSE);
    vkCmdSetDepthWriteEnable(pCommands->hCommandBuffer,
                             (pPso->depthMode == GfxDepthMode::ReadWrite) ? VK_TRUE : VK_FALSE);

    const u32 targetCount = (pPso->colorTargetCount > 0u) ? pPso->colorTargetCount : 1u;
    VkBool32 blendEnables[MaxColorAttachments];
    VkColorBlendEquationEXT blendEquations[MaxColorAttachments];
    VkColorComponentFlags writeMasks[MaxColorAttachments];
    for (u32 i = 0u; i < targetCount; i += 1u)
    {
        const bool blend = (i < pPso->colorTargetCount) ? pPso->alphaBlends[i] : false;
        blendEnables[i] = blend ? VK_TRUE : VK_FALSE;
        writeMasks[i] = (i < pPso->colorTargetCount)
            ? static_cast<VkColorComponentFlags>(pPso->writeMasks[i])
            : static_cast<VkColorComponentFlags>(0x0Fu);
        blendEquations[i] = VkColorBlendEquationEXT{};
        blendEquations[i].srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        blendEquations[i].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blendEquations[i].colorBlendOp = VK_BLEND_OP_ADD;
        blendEquations[i].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blendEquations[i].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blendEquations[i].alphaBlendOp = VK_BLEND_OP_ADD;
    }

    vkCmdSetColorBlendEnableEXT(pCommands->hCommandBuffer, 0u, targetCount, blendEnables);
    vkCmdSetColorBlendEquationEXT(pCommands->hCommandBuffer, 0u, targetCount, blendEquations);
    vkCmdSetColorWriteMaskEXT(pCommands->hCommandBuffer, 0u, targetCount, writeMasks);
}

static void pushRootAddress(GfxCommandBuffer *pCommands, u64 rootAddress)
{
    if (rootAddress == 0u)
    {
        return;
    }

    VkPushDataInfoEXT pushInfo{};
    pushInfo.sType = VK_STRUCTURE_TYPE_PUSH_DATA_INFO_EXT;
    pushInfo.data.address = &rootAddress;
    pushInfo.data.size = sizeof(rootAddress);
    vkCmdPushDataEXT(pCommands->hCommandBuffer, &pushInfo);
}

void gfxDraw(GfxCommandBuffer *pCommands, u64 rootAddress, u32 vertexCount,
             u32 instanceCount, u32 firstVertex, u32 firstInstance)
{
    if (pCommands == nullptr)
    {
        return;
    }

    pushRootAddress(pCommands, rootAddress);
    vkCmdDraw(pCommands->hCommandBuffer, vertexCount, instanceCount, firstVertex, firstInstance);
}

void gfxDrawMeshTasksIndirect(GfxCommandBuffer *pCommands, u64 rootAddress, const GfxGpuHeap *pArgsHeap,
                              u64 argsOffsetBytes)
{
    if ((pCommands == nullptr) || (pArgsHeap == nullptr) || (pArgsHeap->pOwner == nullptr))
    {
        return;
    }

    pushRootAddress(pCommands, rootAddress);
    vkCmdDrawMeshTasksIndirectEXT(pCommands->hCommandBuffer, pArgsHeap->pOwner->hBuffer, argsOffsetBytes, 1u,
                                  static_cast<u32>(sizeof(VkDrawMeshTasksIndirectCommandEXT)));
}

void gfxDispatch(GfxCommandBuffer *pCommands, u64 rootAddress, glm::uvec3 groupCount)
{
    if (pCommands == nullptr)
    {
        return;
    }

    pushRootAddress(pCommands, rootAddress);
    vkCmdDispatch(pCommands->hCommandBuffer, groupCount.x, groupCount.y, groupCount.z);
}

void gfxDispatchIndirect(GfxCommandBuffer *pCommands, u64 rootAddress, const GfxGpuHeap *pArgsHeap,
                         u64 argsOffsetBytes)
{
    if ((pCommands == nullptr) || (pArgsHeap == nullptr) || (pArgsHeap->pOwner == nullptr))
    {
        return;
    }

    pushRootAddress(pCommands, rootAddress);
    vkCmdDispatchIndirect(pCommands->hCommandBuffer, pArgsHeap->pOwner->hBuffer, argsOffsetBytes);
}
