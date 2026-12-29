#include "runtime/src/gfx.h"

#include <volk.h>


static constexpr u32 MaxSwapchainImages = 8u;
static constexpr u32 MaxRetiredSwapchains = 8u;
static constexpr u32 MaxPresentContexts = 4u;
static constexpr u32 MaxCommandBuffersPerPool = 8u;
static constexpr u32 MaxColorAttachments = 8u;
static constexpr u32 MaxTimestampSlots = 4u;
static constexpr u32 MaxGpuHeaps = 64u;
static constexpr u32 MaxTimelineSemaphores = 16u;
static constexpr u32 MaxCommandPools = 16u;
static constexpr u32 MaxPsos = 64u;
static constexpr u32 MaxDeviceExtensions = 512u;
static constexpr u32 MaxInstanceExtensions = 128u;
static constexpr u32 MaxInstanceLayers = 64u;
static constexpr u32 MaxPhysicalDevices = 16u;
static constexpr u32 MaxQueueFamilies = 32u;
static constexpr u32 MaxSurfaceFormats = 256u;
static constexpr u32 MaxPresentModes = 16u;

static constexpr VkShaderStageFlagBits StageFlagLut[static_cast<u32>(AssetShaderStage::Count)] =
{
    VK_SHADER_STAGE_VERTEX_BIT,
    VK_SHADER_STAGE_MESH_BIT_EXT,
    VK_SHADER_STAGE_FRAGMENT_BIT,
    VK_SHADER_STAGE_COMPUTE_BIT
};

struct GfxRenderView
{
    VkImage hImage = VK_NULL_HANDLE;
    VkImageView hImageView = VK_NULL_HANDLE;
    GfxFormat format = GfxFormat::Undefined;
    u32 width = 0u;
    u32 height = 0u;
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
    VkShaderEXT hFragmentShader = VK_NULL_HANDLE;
    VkPipelineLayout hPipelineLayout = VK_NULL_HANDLE;
    u32 pushDataSizeBytes = 0u;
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
    u32 width = 0u;
    u32 height = 0u;
    u32 imageCount = 0u;
    u32 desiredImageCount = 3u;
    u32 acquiredImageIndex = MaxSwapchainImages;
    u32 activeContextIndex = 0u;
    u32 nextContextIndex = 0u;
    bool vsync = true;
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
    GfxUint2 requestedExtent{};
    GfxUint2 activeRenderExtent{};
    VkQueryPool hTimestampQueryPool = VK_NULL_HANDLE;
    bool timestampValid[MaxTimestampSlots];

    GfxGpuHeapOwner gpuHeapPool[MaxGpuHeaps];
    GfxTimelineSemaphore timelinePool[MaxTimelineSemaphores];
    GfxCommandPool commandPoolStorage[MaxCommandPools];
    GfxPso psoPool[MaxPsos];
};

static bool stringsEqual(const char *pA, const char *pB)
{
    if ((pA == nullptr) || (pB == nullptr))
    {
        return false;
    }

    u32 index = 0u;
    while ((pA[index] != '\0') && (pB[index] != '\0'))
    {
        if (pA[index] != pB[index])
        {
            return false;
        }
        index += 1u;
    }

    return pA[index] == pB[index];
}

static void copyStringBounded(char *pDst, u32 dstCapacity, const char *pSrc)
{
    if ((pDst == nullptr) || (dstCapacity == 0u))
    {
        return;
    }

    if (pSrc == nullptr)
    {
        pDst[0] = '\0';
        return;
    }

    u32 index = 0u;
    while ((index + 1u < dstCapacity) && (pSrc[index] != '\0'))
    {
        pDst[index] = pSrc[index];
        index += 1u;
    }
    pDst[index] = '\0';
}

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
        if (stringsEqual(pExts[i].extensionName, pName))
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
        if (stringsEqual(pLayers[i].layerName, pName))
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
        if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
        {
            platformLogError(pCallbackData->pMessage);
        }
        else if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT)
        {
            platformLogError(pCallbackData->pMessage);
        }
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
    switch (format)
    {
        case GfxFormat::Bgra8Srgb:
            return VK_FORMAT_B8G8R8A8_SRGB;
        case GfxFormat::Bgra8Unorm:
            return VK_FORMAT_B8G8R8A8_UNORM;
        case GfxFormat::Rgba8Srgb:
            return VK_FORMAT_R8G8B8A8_SRGB;
        case GfxFormat::Rgba8Unorm:
            return VK_FORMAT_R8G8B8A8_UNORM;
        case GfxFormat::D32Float:
            return VK_FORMAT_D32_SFLOAT;
        case GfxFormat::Rg32Uint:
            return VK_FORMAT_R32G32_UINT;
        case GfxFormat::Undefined:
            return VK_FORMAT_UNDEFINED;
    }
    return VK_FORMAT_UNDEFINED;
}

static GfxFormat fromVkFormat(VkFormat format)
{
    switch (format)
    {
        case VK_FORMAT_B8G8R8A8_SRGB:
            return GfxFormat::Bgra8Srgb;
        case VK_FORMAT_B8G8R8A8_UNORM:
            return GfxFormat::Bgra8Unorm;
        case VK_FORMAT_R8G8B8A8_SRGB:
            return GfxFormat::Rgba8Srgb;
        case VK_FORMAT_R8G8B8A8_UNORM:
            return GfxFormat::Rgba8Unorm;
        case VK_FORMAT_D32_SFLOAT:
            return GfxFormat::D32Float;
        case VK_FORMAT_R32G32_UINT:
            return GfxFormat::Rg32Uint;
        default:
            return GfxFormat::Undefined;
    }
}

static VkAttachmentLoadOp toVkLoadOp(GfxLoadOp op)
{
    switch (op)
    {
        case GfxLoadOp::Load:
            return VK_ATTACHMENT_LOAD_OP_LOAD;
        case GfxLoadOp::Clear:
            return VK_ATTACHMENT_LOAD_OP_CLEAR;
        case GfxLoadOp::Discard:
            return VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    }
    return VK_ATTACHMENT_LOAD_OP_LOAD;
}

static VkAttachmentStoreOp toVkStoreOp(GfxStoreOp op)
{
    switch (op)
    {
        case GfxStoreOp::Store:
            return VK_ATTACHMENT_STORE_OP_STORE;
        case GfxStoreOp::Discard:
            return VK_ATTACHMENT_STORE_OP_DONT_CARE;
    }
    return VK_ATTACHMENT_STORE_OP_STORE;
}

static VkCullModeFlags toVkCullMode(GfxCullMode mode)
{
    // Front face is VK_FRONT_FACE_COUNTER_CLOCKWISE, so CW faces are back and CCW faces are front.
    switch (mode)
    {
        case GfxCullMode::None:
            return VK_CULL_MODE_NONE;
        case GfxCullMode::Clockwise:
            return VK_CULL_MODE_BACK_BIT;
        case GfxCullMode::CounterClockwise:
            return VK_CULL_MODE_FRONT_BIT;
    }
    return VK_CULL_MODE_NONE;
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

static void waitTimelineValueRaw(VkDevice hDevice, VkSemaphore hSemaphore, u64 value);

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

static bool isRetiredSwapchainComplete(const GfxDevice *pDevice, const GfxRetiredSwapchain *pRetired, u64 completedValue)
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
            vkWaitForFences(pDevice->hDevice, pendingCount, pendingFences, VK_TRUE, 0xFFFFFFFFFFFFFFFFull);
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
    if (forceWaitAll && (pDevice->hDevice != VK_NULL_HANDLE))
    {
        vkDeviceWaitIdle(pDevice->hDevice);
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

        if (forceWaitAll || isRetiredSwapchainComplete(pDevice, pRetired, completedValue))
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
    if (pDevice->hDevice != VK_NULL_HANDLE)
    {
        vkDeviceWaitIdle(pDevice->hDevice);
    }

    GfxSwapchain *pSwapchain = &pDevice->swapchain;

    for (u32 i = 0u; i < pSwapchain->imageCount; i += 1u)
    {
        if (pSwapchain->views[i].hImageView != VK_NULL_HANDLE)
        {
            vkDestroyImageView(pDevice->hDevice, pSwapchain->views[i].hImageView, nullptr);
            pSwapchain->views[i].hImageView = VK_NULL_HANDLE;
        }
        if (pSwapchain->hRenderFinished[i] != VK_NULL_HANDLE)
        {
            vkDestroySemaphore(pDevice->hDevice, pSwapchain->hRenderFinished[i], nullptr);
            pSwapchain->hRenderFinished[i] = VK_NULL_HANDLE;
        }
        if (pSwapchain->hImagePresentFence[i] != VK_NULL_HANDLE)
        {
            vkDestroyFence(pDevice->hDevice, pSwapchain->hImagePresentFence[i], nullptr);
            pSwapchain->hImagePresentFence[i] = VK_NULL_HANDLE;
        }
        pSwapchain->imagePresented[i] = false;
        pSwapchain->hImages[i] = VK_NULL_HANDLE;
        pSwapchain->imageLastSubmitValue[i] = 0u;
    }
    pSwapchain->imageCount = 0u;

    if (pSwapchain->hSwapchain != VK_NULL_HANDLE)
    {
        vkDestroySwapchainKHR(pDevice->hDevice, pSwapchain->hSwapchain, nullptr);
        pSwapchain->hSwapchain = VK_NULL_HANDLE;
    }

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
    if (requested == GfxPresentMode::Vsync)
    {
        return VK_PRESENT_MODE_FIFO_KHR;
    }

    if (requested == GfxPresentMode::Immediate)
    {
        for (u32 i = 0u; i < modeCount; i += 1u)
        {
            if (pModes[i] == VK_PRESENT_MODE_IMMEDIATE_KHR)
            {
                return VK_PRESENT_MODE_IMMEDIATE_KHR;
            }
        }
        for (u32 i = 0u; i < modeCount; i += 1u)
        {
            if (pModes[i] == VK_PRESENT_MODE_MAILBOX_KHR)
            {
                return VK_PRESENT_MODE_MAILBOX_KHR;
            }
        }
        return VK_PRESENT_MODE_FIFO_KHR;
    }

    for (u32 i = 0u; i < modeCount; i += 1u)
    {
        if (pModes[i] == VK_PRESENT_MODE_MAILBOX_KHR)
        {
            return VK_PRESENT_MODE_MAILBOX_KHR;
        }
    }

    for (u32 i = 0u; i < modeCount; i += 1u)
    {
        if (pModes[i] == VK_PRESENT_MODE_IMMEDIATE_KHR)
        {
            return VK_PRESENT_MODE_IMMEDIATE_KHR;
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
        return mapVkResult(vkResult);
    }

    // Retire the previous swapchain asynchronously to avoid stalling resize frames.
    retireCurrentSwapchain(pDevice);

    pSwapchain->hSwapchain = hNewSwapchain;
    pSwapchain->width = extent.width;
    pSwapchain->height = extent.height;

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
        pSwapchain->views[i].width = extent.width;
        pSwapchain->views[i].height = extent.height;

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

static void transitionImageLayout(VkCommandBuffer hCmd, VkImage hImage,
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
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.baseMipLevel = 0u;
    barrier.subresourceRange.levelCount = 1u;
    barrier.subresourceRange.baseArrayLayer = 0u;
    barrier.subresourceRange.layerCount = 1u;

    VkDependencyInfo depInfo{};
    depInfo.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    depInfo.imageMemoryBarrierCount = 1u;
    depInfo.pImageMemoryBarriers = &barrier;

    vkCmdPipelineBarrier2(hCmd, &depInfo);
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

    vkWaitSemaphores(hDevice, &waitInfo, 0xFFFFFFFFFFFFFFFFull);
}

static void setDefaultGraphicsDynamicState(VkCommandBuffer hCmd, u32 width, u32 height)
{
    VkViewport viewport{};
    viewport.x = 0.0f;
    viewport.y = 0.0f;
    viewport.width = static_cast<f32>(width);
    viewport.height = static_cast<f32>(height);
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;

    VkRect2D scissor{};
    scissor.offset.x = 0;
    scissor.offset.y = 0;
    scissor.extent.width = width;
    scissor.extent.height = height;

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
    vkCmdSetDepthClampEnableEXT(hCmd, VK_FALSE);
    vkCmdSetDepthBiasEnable(hCmd, VK_FALSE);
    vkCmdSetDepthBoundsTestEnable(hCmd, VK_FALSE);
    vkCmdSetStencilTestEnable(hCmd, VK_FALSE);
    vkCmdSetLogicOpEnableEXT(hCmd, VK_FALSE);

    vkCmdSetVertexInputEXT(hCmd, 0u, nullptr, 0u, nullptr);

    VkBool32 blendEnables[MaxColorAttachments];
    VkColorComponentFlags writeMasks[MaxColorAttachments];
    VkColorBlendEquationEXT blendEquations[MaxColorAttachments];
    for (u32 i = 0u; i < MaxColorAttachments; i += 1u)
    {
        blendEnables[i] = VK_FALSE;
        writeMasks[i] = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                        VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        blendEquations[i] = VkColorBlendEquationEXT{};
    }

    vkCmdSetColorBlendEnableEXT(hCmd, 0u, 1u, blendEnables);
    vkCmdSetColorBlendEquationEXT(hCmd, 0u, 1u, blendEquations);
    vkCmdSetColorWriteMaskEXT(hCmd, 0u, 1u, writeMasks);
}

GfxDeviceInit gfxCreateDevice(const GfxDeviceDesc *pDesc)
{
    GfxDeviceInit init{};
    init.pDevice = nullptr;
    init.result = GfxResult::InvalidArgument;

    if ((pDesc == nullptr) || (pDesc->pNativeWindow == nullptr))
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

        if (hasExtension(availableExts, availableExtCount, VK_EXT_DEBUG_UTILS_EXTENSION_NAME))
        {
            enabledExts[enabledExtCount] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
            enabledExtCount += 1u;
            useDebugMessenger = true;
        }
    }
#endif

    void *pRawDeviceMem = platformMemoryAlloc(sizeof(GfxDevice));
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
        platformMemoryFree(pDevice, sizeof(GfxDevice));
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
        if (!hasSwapchain || !hasShaderObject)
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
            selectedSwapchainMaint1 = hasSurfaceMaint1Instance &&
                hasExtension(devExts, devExtCount, VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME);
        }
    }

    if (selectedPhys == VK_NULL_HANDLE)
    {
        platformLogError("No suitable Vulkan 1.4 GPU with VK_KHR_swapchain and VK_EXT_shader_object found.");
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

    const char *deviceExts[4];
    u32 deviceExtCount = 0u;
    deviceExts[deviceExtCount] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    deviceExtCount += 1u;
    deviceExts[deviceExtCount] = VK_EXT_SHADER_OBJECT_EXTENSION_NAME;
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

    VkPhysicalDeviceVulkan13Features features13{};
    features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    features13.pNext = &shaderObjectFeatures;
    features13.dynamicRendering = VK_TRUE;
    features13.synchronization2 = VK_TRUE;
    features13.shaderDemoteToHelperInvocation = VK_TRUE;

    VkPhysicalDeviceVulkan12Features features12{};
    features12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    features12.pNext = &features13;
    features12.timelineSemaphore = VK_TRUE;
    features12.bufferDeviceAddress = VK_TRUE;
    features12.scalarBlockLayout = VK_TRUE;

    VkPhysicalDeviceFeatures2 features2{};
    features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    features2.pNext = &features12;
    features2.features.shaderInt64 = VK_TRUE;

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

    copyStringBounded(pDevice->caps.deviceName, static_cast<u32>(ARRAY_COUNT(pDevice->caps.deviceName)),
                      selectedProps.deviceName);
    pDevice->caps.queueCount = 1u;
    pDevice->caps.maxPushDataSize = selectedProps.limits.maxPushConstantsSize;
    pDevice->caps.timestampPeriodNs = selectedProps.limits.timestampPeriod;
    pDevice->caps.supportsShaderObject = true;
    // Advertise mesh shader and descriptor heap only once enabled on the logical device.
    pDevice->caps.supportsMeshShader = false;
    pDevice->caps.supportsDescriptorHeap = false;
    pDevice->caps.supportsIndirectMeshDraw = false;

    if (selectedProps.limits.timestampPeriod > 0.0f)
    {
        VkQueryPoolCreateInfo queryPoolInfo{};
        queryPoolInfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        queryPoolInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
        queryPoolInfo.queryCount = MaxTimestampSlots * 2u;
        if (vkCreateQueryPool(pDevice->hDevice, &queryPoolInfo, nullptr, &pDevice->hTimestampQueryPool) != VK_SUCCESS)
        {
            pDevice->hTimestampQueryPool = VK_NULL_HANDLE;
        }
    }

    pDevice->requestedExtent.x = pDesc->pNativeWindow->width;
    pDevice->requestedExtent.y = pDesc->pNativeWindow->height;

    GfxSwapchain *pSwapchain = &pDevice->swapchain;
    pSwapchain->format = (pDesc->swapchainFormat == GfxFormat::Undefined)
        ? GfxFormat::Bgra8Srgb
        : pDesc->swapchainFormat;
    pSwapchain->presentMode = VK_PRESENT_MODE_FIFO_KHR;
    pSwapchain->vsync = pDesc->vsync;
    pSwapchain->requestedPresentMode = pDesc->vsync ? GfxPresentMode::Vsync : GfxPresentMode::Mailbox;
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

    platformMemoryFree(pDevice, sizeof(GfxDevice));
}

const GfxDeviceCaps *gfxGetDeviceCaps(const GfxDevice *pDevice)
{
    if (pDevice == nullptr)
    {
        return nullptr;
    }
    return &pDevice->caps;
}

GfxUint2 gfxGetDrawableExtent(GfxDevice *pDevice, const PlatformNativeWindow *pNativeWindow)
{
    GfxUint2 out{};
    if ((pDevice == nullptr) || (pNativeWindow == nullptr))
    {
        return out;
    }

    pDevice->requestedExtent.x = pNativeWindow->width;
    pDevice->requestedExtent.y = pNativeWindow->height;

    if ((pDevice->swapchain.width != pNativeWindow->width) || (pDevice->swapchain.height != pNativeWindow->height))
    {
        pDevice->swapchain.recreateRequired = true;
    }

    out.x = pNativeWindow->width;
    out.y = pNativeWindow->height;
    return out;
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

    return 0xFFFFFFFFu;
}

GfxGpuHeap gfxCreateGpuHeap(GfxDevice *pDevice, u64 sizeBytes, GfxMemoryType memoryType)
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
    bufInfo.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                    VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                    VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                    VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bufInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VkBuffer hBuffer = VK_NULL_HANDLE;
    if (vkCreateBuffer(pDevice->hDevice, &bufInfo, nullptr, &hBuffer) != VK_SUCCESS)
    {
        return heap;
    }

    VkMemoryRequirements memReqs{};
    vkGetBufferMemoryRequirements(pDevice->hDevice, hBuffer, &memReqs);

    u32 memTypeIndex = 0xFFFFFFFFu;
    if (memoryType == GfxMemoryType::CpuVisible)
    {
        const VkMemoryPropertyFlags preferred =
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT |
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
            VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        memTypeIndex = findMemoryTypeIndex(pDevice->hPhysicalDevice, memReqs.memoryTypeBits, preferred);
        if (memTypeIndex == 0xFFFFFFFFu)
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

    if (memTypeIndex == 0xFFFFFFFFu)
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
    if (memoryType == GfxMemoryType::CpuVisible)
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

void gfxBeginGpuTimer(GfxCommandBuffer *pCommands, u32 slotIndex)
{
    if ((pCommands == nullptr) || (pCommands->pDevice == nullptr) || (slotIndex >= MaxTimestampSlots))
    {
        return;
    }

    GfxDevice *pDevice = pCommands->pDevice;
    if (pDevice->hTimestampQueryPool == VK_NULL_HANDLE)
    {
        return;
    }

    const u32 firstQuery = slotIndex * 2u;
    vkCmdResetQueryPool(pCommands->hCommandBuffer, pDevice->hTimestampQueryPool, firstQuery, 2u);
    vkCmdWriteTimestamp2(pCommands->hCommandBuffer, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                         pDevice->hTimestampQueryPool, firstQuery);
}

void gfxEndGpuTimer(GfxCommandBuffer *pCommands, u32 slotIndex)
{
    if ((pCommands == nullptr) || (pCommands->pDevice == nullptr) || (slotIndex >= MaxTimestampSlots))
    {
        return;
    }

    GfxDevice *pDevice = pCommands->pDevice;
    if (pDevice->hTimestampQueryPool == VK_NULL_HANDLE)
    {
        return;
    }

    const u32 endQuery = (slotIndex * 2u) + 1u;
    vkCmdWriteTimestamp2(pCommands->hCommandBuffer, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,
                         pDevice->hTimestampQueryPool, endQuery);
    pDevice->timestampValid[slotIndex] = true;
}

u64 gfxReadGpuTimeNs(const GfxDevice *pDevice, u32 slotIndex)
{
    if ((pDevice == nullptr) || (slotIndex >= MaxTimestampSlots) ||
        (pDevice->hTimestampQueryPool == VK_NULL_HANDLE) || !pDevice->timestampValid[slotIndex])
    {
        return 0u;
    }

    u64 results[2] = { 0u, 0u };
    const VkResult vkResult = vkGetQueryPoolResults(
        pDevice->hDevice,
        pDevice->hTimestampQueryPool,
        slotIndex * 2u,
        2u,
        sizeof(results),
        results,
        sizeof(u64),
        VK_QUERY_RESULT_64_BIT
    );

    if ((vkResult != VK_SUCCESS) || (results[1] < results[0]))
    {
        return 0u;
    }

    const f64 deltaTicks = static_cast<f64>(results[1] - results[0]);
    return static_cast<u64>(deltaTicks * static_cast<f64>(pDevice->caps.timestampPeriodNs));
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
    pDevice->swapchain.vsync = (mode == GfxPresentMode::Vsync);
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

u64 gfxTimelineCompletedValue(const GfxTimelineSemaphore *pSemaphore)
{
    if ((pSemaphore == nullptr) || (pSemaphore->pDevice == nullptr))
    {
        return 0u;
    }

    u64 value = 0u;
    vkGetSemaphoreCounterValue(pSemaphore->pDevice->hDevice, pSemaphore->hSemaphore, &value);
    return value;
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

    pCmd->swapchainImageIndex = MaxSwapchainImages;
    pCmd->hasAcquiredSwapchain = false;
    pCmd->isRecording = true;
    return pCmd;
}

void gfxEndCommands(GfxCommandBuffer *pCommands)
{
    if ((pCommands == nullptr) || !pCommands->isRecording)
    {
        return;
    }

    vkEndCommandBuffer(pCommands->hCommandBuffer);
    pCommands->isRecording = false;
}

GfxSwapchainFrame gfxAcquire(GfxCommandBuffer *pCommands, const PlatformNativeWindow *pNativeWindow)
{
    GfxSwapchainFrame frame{};
    if ((pCommands == nullptr) || (pCommands->pDevice == nullptr) || (pNativeWindow == nullptr))
    {
        return frame;
    }

    GfxDevice *pDevice = pCommands->pDevice;
    GfxSwapchain *pSwapchain = &pDevice->swapchain;

    collectRetiredSwapchains(pDevice, false);

    // Wayland compositors do not always invalidate the old swapchain on resize.
    if ((pNativeWindow->width != pDevice->requestedExtent.x) ||
        (pNativeWindow->height != pDevice->requestedExtent.y))
    {
        pDevice->requestedExtent.x = pNativeWindow->width;
        pDevice->requestedExtent.y = pNativeWindow->height;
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
            if (createOrRecreateSwapchain(pDevice) != GfxResult::Success)
            {
                return frame;
            }
            if ((pSwapchain->hSwapchain == VK_NULL_HANDLE) ||
                (pSwapchain->width == 0u) || (pSwapchain->height == 0u))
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
            0xFFFFFFFFFFFFFFFFull,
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
            VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            0u,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT
        );

        frame.pRenderView = &pSwapchain->views[imageIndex];
        frame.extent.x = pSwapchain->width;
        frame.extent.y = pSwapchain->height;
        return frame;
    }

    return frame;
}

bool gfxSubmitAndPresent(GfxDevice *pDevice, const GfxSubmitDesc *pDesc)
{
    if ((pDevice == nullptr) || (pDesc == nullptr) || (pDesc->commandCount == 0u) || (pDesc->ppCommands == nullptr))
    {
        return false;
    }

    GfxSwapchain *pSwapchain = &pDevice->swapchain;
    if (!pSwapchain->acquired)
    {
        return false;
    }

    const u32 imageIndex = pSwapchain->acquiredImageIndex;
    const u32 contextIndex = pSwapchain->activeContextIndex;
    GfxPresentContext *pContext = &pSwapchain->contexts[contextIndex];

    VkCommandBufferSubmitInfo cmdInfos[MaxCommandBuffersPerPool];
    const u32 count = (pDesc->commandCount > MaxCommandBuffersPerPool) ? MaxCommandBuffersPerPool : pDesc->commandCount;
    for (u32 i = 0u; i < count; i += 1u)
    {
        cmdInfos[i] = VkCommandBufferSubmitInfo{};
        cmdInfos[i].sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
        cmdInfos[i].commandBuffer = pDesc->ppCommands[i]->hCommandBuffer;
    }

    VkSemaphoreSubmitInfo waitInfos[8];
    u32 waitCount = 0u;
    waitInfos[waitCount] = VkSemaphoreSubmitInfo{};
    waitInfos[waitCount].sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    waitInfos[waitCount].semaphore = pContext->hImageAcquired;
    waitInfos[waitCount].stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    waitCount += 1u;

    for (u32 i = 0u; (i < pDesc->waitCount) && (waitCount < 8u); i += 1u)
    {
        if (pDesc->pWaits[i].pSemaphore == nullptr)
        {
            continue;
        }
        waitInfos[waitCount] = VkSemaphoreSubmitInfo{};
        waitInfos[waitCount].sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        waitInfos[waitCount].semaphore = pDesc->pWaits[i].pSemaphore->hSemaphore;
        waitInfos[waitCount].value = pDesc->pWaits[i].value;
        waitInfos[waitCount].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        waitCount += 1u;
    }

    pSwapchain->nextPresentValue += 1u;
    const u64 presentTimelineValue = pSwapchain->nextPresentValue;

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
        signalInfos[signalCount] = VkSemaphoreSubmitInfo{};
        signalInfos[signalCount].sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        signalInfos[signalCount].semaphore = pDesc->completion.pSemaphore->hSemaphore;
        signalInfos[signalCount].value = pDesc->completion.value;
        signalInfos[signalCount].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        signalCount += 1u;
    }

    VkSubmitInfo2 submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submitInfo.waitSemaphoreInfoCount = waitCount;
    submitInfo.pWaitSemaphoreInfos = waitInfos;
    submitInfo.commandBufferInfoCount = count;
    submitInfo.pCommandBufferInfos = cmdInfos;
    submitInfo.signalSemaphoreInfoCount = signalCount;
    submitInfo.pSignalSemaphoreInfos = signalInfos;

    const VkResult submitResult = vkQueueSubmit2(pDevice->hQueue, 1u, &submitInfo, VK_NULL_HANDLE);
    if (submitResult != VK_SUCCESS)
    {
        platformLogError("vkQueueSubmit2 failed.");
        pSwapchain->acquired = false;
        return false;
    }

    pContext->completionValue = presentTimelineValue;
    pContext->isPending = true;
    pSwapchain->imageLastSubmitValue[imageIndex] = presentTimelineValue;
    pSwapchain->frameCounter += 1u;

    VkSwapchainPresentFenceInfoKHR presentFenceInfo{};
    VkFence hPresentFence = pSwapchain->hImagePresentFence[imageIndex];
    if (pDevice->hasSwapchainMaintenance1 && (hPresentFence != VK_NULL_HANDLE))
    {
        if (pSwapchain->imagePresented[imageIndex])
        {
            vkWaitForFences(pDevice->hDevice, 1u, &hPresentFence, VK_TRUE, 0xFFFFFFFFFFFFFFFFull);
            vkResetFences(pDevice->hDevice, 1u, &hPresentFence);
            pSwapchain->imagePresented[imageIndex] = false;
        }
        presentFenceInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_KHR;
        presentFenceInfo.swapchainCount = 1u;
        presentFenceInfo.pFences = &hPresentFence;
    }

    VkPresentInfoKHR presentInfo{};
    presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    presentInfo.pNext = (pDevice->hasSwapchainMaintenance1 && (hPresentFence != VK_NULL_HANDLE))
        ? &presentFenceInfo
        : nullptr;
    presentInfo.waitSemaphoreCount = 1u;
    presentInfo.pWaitSemaphores = &pSwapchain->hRenderFinished[imageIndex];
    presentInfo.swapchainCount = 1u;
    presentInfo.pSwapchains = &pSwapchain->hSwapchain;
    presentInfo.pImageIndices = &imageIndex;

    const VkResult presentResult = vkQueuePresentKHR(pDevice->hQueue, &presentInfo);
    if ((presentResult == VK_SUCCESS) || (presentResult == VK_SUBOPTIMAL_KHR))
    {
        if (pDevice->hasSwapchainMaintenance1 && (hPresentFence != VK_NULL_HANDLE))
        {
            pSwapchain->imagePresented[imageIndex] = true;
        }
    }
    if ((presentResult == VK_ERROR_OUT_OF_DATE_KHR) || (presentResult == VK_SUBOPTIMAL_KHR))
    {
        pSwapchain->recreateRequired = true;
    }

    pSwapchain->acquired = false;
    pSwapchain->acquiredImageIndex = MaxSwapchainImages;
    return (presentResult == VK_SUCCESS) || (presentResult == VK_SUBOPTIMAL_KHR);
}

void gfxBeginRendering(GfxCommandBuffer *pCommands, const GfxRenderingDesc *pDesc)
{
    if ((pCommands == nullptr) || (pDesc == nullptr) || (pDesc->colorCount == 0u) || (pDesc->pColors == nullptr))
    {
        return;
    }

    const u32 count = (pDesc->colorCount > MaxColorAttachments) ? MaxColorAttachments : pDesc->colorCount;
    VkRenderingAttachmentInfo colorAttachments[MaxColorAttachments];
    u32 renderWidth = 0u;
    u32 renderHeight = 0u;

    for (u32 i = 0u; i < count; i += 1u)
    {
        const GfxColorAttachment *pAtt = &pDesc->pColors[i];
        colorAttachments[i] = VkRenderingAttachmentInfo{};
        colorAttachments[i].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        colorAttachments[i].imageView = pAtt->pRenderView->hImageView;
        colorAttachments[i].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        colorAttachments[i].loadOp = toVkLoadOp(pAtt->load);
        colorAttachments[i].storeOp = toVkStoreOp(pAtt->store);
        colorAttachments[i].clearValue.color.float32[0] = pAtt->clear.r;
        colorAttachments[i].clearValue.color.float32[1] = pAtt->clear.g;
        colorAttachments[i].clearValue.color.float32[2] = pAtt->clear.b;
        colorAttachments[i].clearValue.color.float32[3] = pAtt->clear.a;

        if (i == 0u)
        {
            renderWidth = pAtt->pRenderView->width;
            renderHeight = pAtt->pRenderView->height;
        }
    }

    pCommands->pDevice->activeRenderExtent.x = renderWidth;
    pCommands->pDevice->activeRenderExtent.y = renderHeight;

    VkRenderingInfo renderingInfo{};
    renderingInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    renderingInfo.renderArea.offset.x = 0;
    renderingInfo.renderArea.offset.y = 0;
    renderingInfo.renderArea.extent.width = renderWidth;
    renderingInfo.renderArea.extent.height = renderHeight;
    renderingInfo.layerCount = 1u;
    renderingInfo.colorAttachmentCount = count;
    renderingInfo.pColorAttachments = colorAttachments;

    vkCmdBeginRendering(pCommands->hCommandBuffer, &renderingInfo);
    setDefaultGraphicsDynamicState(pCommands->hCommandBuffer, renderWidth, renderHeight);
    pCommands->pActivePso = nullptr;
}

void gfxEndRendering(GfxCommandBuffer *pCommands)
{
    if (pCommands == nullptr)
    {
        return;
    }

    vkCmdEndRendering(pCommands->hCommandBuffer);

    if (pCommands->hasAcquiredSwapchain)
    {
        GfxSwapchain *pSwapchain = &pCommands->pDevice->swapchain;
        transitionImageLayout(
            pCommands->hCommandBuffer,
            pSwapchain->hImages[pCommands->swapchainImageIndex],
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_NONE,
            0u
        );
    }
}

void gfxSetViewport(GfxCommandBuffer *pCommands, const GfxViewport *pViewport)
{
    if ((pCommands == nullptr) || (pViewport == nullptr))
    {
        return;
    }

    VkViewport vkViewport{};
    vkViewport.x = pViewport->x;
    vkViewport.y = pViewport->y;
    vkViewport.width = pViewport->width;
    vkViewport.height = pViewport->height;
    vkViewport.minDepth = pViewport->minDepth;
    vkViewport.maxDepth = pViewport->maxDepth;
    vkCmdSetViewportWithCount(pCommands->hCommandBuffer, 1u, &vkViewport);
}

void gfxSetScissor(GfxCommandBuffer *pCommands, const GfxScissor *pScissor)
{
    if ((pCommands == nullptr) || (pScissor == nullptr))
    {
        return;
    }

    VkRect2D vkScissor{};
    vkScissor.offset.x = pScissor->x;
    vkScissor.offset.y = pScissor->y;
    vkScissor.extent.width = pScissor->width;
    vkScissor.extent.height = pScissor->height;
    vkCmdSetScissorWithCount(pCommands->hCommandBuffer, 1u, &vkScissor);
}

GfxPso *gfxCreateGraphicsPso(GfxDevice *pDevice, const GfxGraphicsPsoDesc *pDesc)
{
    if ((pDevice == nullptr) || (pDesc == nullptr))
    {
        return nullptr;
    }

    const AssetShaderHeader *pVertHeader = nullptr;
    const AssetShaderHeader *pFragHeader = nullptr;

    if (!validateShaderBlob(pDesc->vertex.pBlobBytes, pDesc->vertex.blobSizeBytes,
                            AssetShaderStage::Vertex, &pVertHeader))
    {
        platformLogError("Invalid vertex shader .shdr blob.");
        return nullptr;
    }

    const bool hasFragment = (pDesc->fragment.pBlobBytes != nullptr) && (pDesc->fragment.blobSizeBytes > 0u);
    if (hasFragment)
    {
        if (!validateShaderBlob(pDesc->fragment.pBlobBytes, pDesc->fragment.blobSizeBytes,
                                AssetShaderStage::Fragment, &pFragHeader))
        {
            platformLogError("Invalid fragment shader .shdr blob.");
            return nullptr;
        }
    }

    VkPushConstantRange pushRange{};
    VkPipelineLayout hPipelineLayout = VK_NULL_HANDLE;
    if (pDesc->pushDataSizeBytes > 0u)
    {
        pushRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        pushRange.offset = 0u;
        pushRange.size = pDesc->pushDataSizeBytes;

        VkPipelineLayoutCreateInfo layoutInfo{};
        layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        layoutInfo.pushConstantRangeCount = 1u;
        layoutInfo.pPushConstantRanges = &pushRange;

        if (vkCreatePipelineLayout(pDevice->hDevice, &layoutInfo, nullptr, &hPipelineLayout) != VK_SUCCESS)
        {
            platformLogError("vkCreatePipelineLayout failed for graphics PSO.");
            return nullptr;
        }
    }

    VkShaderCreateInfoEXT createInfos[2];
    u32 shaderCount = 0u;

    createInfos[shaderCount] = VkShaderCreateInfoEXT{};
    createInfos[shaderCount].sType = VK_STRUCTURE_TYPE_SHADER_CREATE_INFO_EXT;
    createInfos[shaderCount].flags = hasFragment
        ? static_cast<VkShaderCreateFlagsEXT>(VK_SHADER_CREATE_LINK_STAGE_BIT_EXT)
        : 0u;
    createInfos[shaderCount].stage = StageFlagLut[static_cast<u32>(AssetShaderStage::Vertex)];
    createInfos[shaderCount].nextStage = hasFragment
        ? static_cast<VkShaderStageFlags>(VK_SHADER_STAGE_FRAGMENT_BIT)
        : 0u;
    createInfos[shaderCount].codeType = VK_SHADER_CODE_TYPE_SPIRV_EXT;
    createInfos[shaderCount].codeSize = static_cast<usize>(pVertHeader->spvSizeBytes);
    createInfos[shaderCount].pCode = pDesc->vertex.pBlobBytes + pVertHeader->spvOffsetBytes;
    createInfos[shaderCount].pName = pVertHeader->entryPoint;
    createInfos[shaderCount].pushConstantRangeCount = (pDesc->pushDataSizeBytes > 0u) ? 1u : 0u;
    createInfos[shaderCount].pPushConstantRanges = (pDesc->pushDataSizeBytes > 0u) ? &pushRange : nullptr;
    shaderCount += 1u;

    if (hasFragment)
    {
        createInfos[shaderCount] = VkShaderCreateInfoEXT{};
        createInfos[shaderCount].sType = VK_STRUCTURE_TYPE_SHADER_CREATE_INFO_EXT;
        createInfos[shaderCount].flags = VK_SHADER_CREATE_LINK_STAGE_BIT_EXT;
        createInfos[shaderCount].stage = StageFlagLut[static_cast<u32>(AssetShaderStage::Fragment)];
        createInfos[shaderCount].nextStage = 0u;
        createInfos[shaderCount].codeType = VK_SHADER_CODE_TYPE_SPIRV_EXT;
        createInfos[shaderCount].codeSize = static_cast<usize>(pFragHeader->spvSizeBytes);
        createInfos[shaderCount].pCode = pDesc->fragment.pBlobBytes + pFragHeader->spvOffsetBytes;
        createInfos[shaderCount].pName = pFragHeader->entryPoint;
        createInfos[shaderCount].pushConstantRangeCount = (pDesc->pushDataSizeBytes > 0u) ? 1u : 0u;
        createInfos[shaderCount].pPushConstantRanges = (pDesc->pushDataSizeBytes > 0u) ? &pushRange : nullptr;
        shaderCount += 1u;
    }

    VkShaderEXT shaders[2] = { VK_NULL_HANDLE, VK_NULL_HANDLE };
    const VkResult vkResult = vkCreateShadersEXT(pDevice->hDevice, shaderCount, createInfos, nullptr, shaders);
    if (vkResult != VK_SUCCESS)
    {
        if (hPipelineLayout != VK_NULL_HANDLE)
        {
            vkDestroyPipelineLayout(pDevice->hDevice, hPipelineLayout, nullptr);
        }
        platformLogError("vkCreateShadersEXT failed for graphics PSO.");
        return nullptr;
    }

    GfxPso *pPso = nullptr;
    for (u32 i = 0u; i < MaxPsos; i += 1u)
    {
        if (!pDevice->psoPool[i].inUse)
        {
            pPso = &pDevice->psoPool[i];
            break;
        }
    }

    if (pPso == nullptr)
    {
        for (u32 i = 0u; i < shaderCount; i += 1u)
        {
            if (shaders[i] != VK_NULL_HANDLE)
            {
                vkDestroyShaderEXT(pDevice->hDevice, shaders[i], nullptr);
            }
        }
        if (hPipelineLayout != VK_NULL_HANDLE)
        {
            vkDestroyPipelineLayout(pDevice->hDevice, hPipelineLayout, nullptr);
        }
        return nullptr;
    }
    zeroBytes(pPso, sizeof(GfxPso));

    pPso->pDevice = pDevice;
    pPso->hVertexShader = shaders[0];
    pPso->hFragmentShader = hasFragment ? shaders[1] : VK_NULL_HANDLE;
    pPso->hPipelineLayout = hPipelineLayout;
    pPso->pushDataSizeBytes = pDesc->pushDataSizeBytes;
    pPso->cullMode = pDesc->cullMode;
    pPso->colorTargetCount = (pDesc->colorTargetCount > MaxColorAttachments)
        ? MaxColorAttachments
        : pDesc->colorTargetCount;
    pPso->inUse = true;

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
        if (pPso->hFragmentShader != VK_NULL_HANDLE)
        {
            vkDestroyShaderEXT(pPso->pDevice->hDevice, pPso->hFragmentShader, nullptr);
        }
        if (pPso->hPipelineLayout != VK_NULL_HANDLE)
        {
            vkDestroyPipelineLayout(pPso->pDevice->hDevice, pPso->hPipelineLayout, nullptr);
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

    const VkShaderStageFlagBits stages[2] =
    {
        VK_SHADER_STAGE_VERTEX_BIT,
        VK_SHADER_STAGE_FRAGMENT_BIT
    };
    const VkShaderEXT shaders[2] =
    {
        pPso->hVertexShader,
        pPso->hFragmentShader
    };

    vkCmdBindShadersEXT(pCommands->hCommandBuffer, 2u, stages, shaders);
    vkCmdSetCullMode(pCommands->hCommandBuffer, toVkCullMode(pPso->cullMode));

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
    pCommands->pActivePso = pPso;
}

void gfxDraw(GfxCommandBuffer *pCommands, const void *pRoot, u32 vertexCount,
             u32 instanceCount, u32 firstVertex, u32 firstInstance)
{
    if (pCommands == nullptr)
    {
        return;
    }

    if ((pRoot != nullptr) && (pCommands->pActivePso != nullptr) &&
        (pCommands->pActivePso->hPipelineLayout != VK_NULL_HANDLE) &&
        (pCommands->pActivePso->pushDataSizeBytes >= sizeof(u64)))
    {
        const u64 rootAddress = ptrToUint(pRoot);
        vkCmdPushConstants(
            pCommands->hCommandBuffer,
            pCommands->pActivePso->hPipelineLayout,
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            0u,
            static_cast<u32>(sizeof(u64)),
            &rootAddress
        );
    }

    vkCmdDraw(pCommands->hCommandBuffer, vertexCount, instanceCount, firstVertex, firstInstance);
}
