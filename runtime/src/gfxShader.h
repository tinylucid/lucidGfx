#pragma once

#include "shared/baseTypes.h"

#include <volk.h>


enum class GfxResult : u32
{
    Success = 0u,
    InvalidArgument = 1u,
    InvalidAsset = 2u,
    VulkanError = 3u
};

struct GfxShader
{
    DISALLOW_COPY_AND_MOVE(GfxShader);

    GfxShader() = default;

    VkShaderEXT hShader = VK_NULL_HANDLE;
    AssetShaderStage stage = AssetShaderStage::Compute;
    u32 workgroupSizeX = 0u;
    u32 workgroupSizeY = 0u;
    u32 workgroupSizeZ = 0u;
    u32 pushDataSizeBytes = 0u;
};

struct GfxShaderCreateDesc
{
    const u8 *pBlobBytes;
    u64 blobSizeBytes;
    VkShaderStageFlags nextStageFlags;
    VkShaderCreateFlagsEXT createFlags;
};

[[nodiscard]] GfxResult gfxCreateShader(VkDevice hDevice, const GfxShaderCreateDesc *pDesc, GfxShader *pOutShader);
void gfxDestroyShader(VkDevice hDevice, GfxShader *pShader);