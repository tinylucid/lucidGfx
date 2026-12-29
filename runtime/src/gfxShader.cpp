#include "runtime/src/gfxShader.h"

#include <assert.h>


static constexpr VkShaderStageFlagBits StageFlagLut[static_cast<u32>(AssetShaderStage::Count)] =
{
    VK_SHADER_STAGE_COMPUTE_BIT,
    VK_SHADER_STAGE_TASK_BIT_EXT,
    VK_SHADER_STAGE_MESH_BIT_EXT,
    VK_SHADER_STAGE_FRAGMENT_BIT
};

static bool validateShaderBlob(const u8 *pBytes, u64 byteCount, const AssetShaderHeader **ppOutHeader)
{
    if ((pBytes == nullptr) || (byteCount < sizeof(AssetShaderHeader)))
    {
        return false;
    }

    // Reinterpret caller-provided aligned asset bytes as the cooked binary header.
    const uptr address = reinterpret_cast<uptr>(pBytes);
    if ((address % alignof(AssetShaderHeader)) != 0u)
    {
        return false;
    }

    // Binary file layout starts directly with AssetShaderHeader.
    const AssetShaderHeader *pHeader = reinterpret_cast<const AssetShaderHeader*>(pBytes);
    const bool blobValid = assetValidateBlobHeader(&pHeader->blob, AssetMagicShdr, AssetFormatVersionShdr,
                                                   static_cast<u32>(sizeof(AssetShaderHeader)), byteCount);

    if (!blobValid)
    {
        return false;
    }

    if (pHeader->stage >= static_cast<u32>(AssetShaderStage::Count))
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
static VkShaderStageFlagBits mapShaderStage(AssetShaderStage stage)
{
    const u32 index = static_cast<u32>(stage);
    assert(index < ARRAY_COUNT(StageFlagLut));
    return StageFlagLut[index];
}

GfxResult gfxCreateShader(VkDevice hDevice, const GfxShaderCreateDesc *pDesc, GfxShader *pOutShader)
{
    if ((hDevice == VK_NULL_HANDLE) || (pDesc == nullptr) || (pOutShader == nullptr))
    {
        return GfxResult::InvalidArgument;
    }

    const AssetShaderHeader *pHeader = nullptr;
    if (!validateShaderBlob(pDesc->pBlobBytes, pDesc->blobSizeBytes, &pHeader))
    {
        return GfxResult::InvalidAsset;
    }

    const AssetShaderStage stage = static_cast<AssetShaderStage>(pHeader->stage);
    const u8 *pSpvBytes = pDesc->pBlobBytes + pHeader->spvOffsetBytes;

    VkShaderCreateInfoEXT createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_SHADER_CREATE_INFO_EXT;
    createInfo.flags = pDesc->createFlags | VK_SHADER_CREATE_DESCRIPTOR_HEAP_BIT_EXT;
    createInfo.stage = mapShaderStage(stage);
    createInfo.pCode = pSpvBytes;
    createInfo.pName = pHeader->entryPoint;
    createInfo.nextStage = pDesc->nextStageFlags;
    createInfo.codeType = VK_SHADER_CODE_TYPE_SPIRV_EXT;
    createInfo.codeSize = static_cast<usize>(pHeader->spvSizeBytes);

    VkShaderEXT hShader = VK_NULL_HANDLE;
    const VkResult vkResult = vkCreateShadersEXT(hDevice, 1u, &createInfo, nullptr, &hShader);
    if (vkResult != VK_SUCCESS)
    {
        return GfxResult::VulkanError;
    }

    pOutShader->hShader = hShader;
    pOutShader->stage = stage;
    pOutShader->workgroupSizeX = pHeader->workgroupSizeX;
    pOutShader->workgroupSizeY = pHeader->workgroupSizeY;
    pOutShader->workgroupSizeZ = pHeader->workgroupSizeZ;
    pOutShader->pushDataSizeBytes = pHeader->pushDataSizeBytes;

    return GfxResult::Success;
}

void gfxDestroyShader(VkDevice hDevice, GfxShader *pShader)
{
    if ((hDevice == VK_NULL_HANDLE) || (pShader == nullptr))
    {
        return;
    }

    if (pShader->hShader != VK_NULL_HANDLE)
    {
        vkDestroyShaderEXT(hDevice, pShader->hShader, nullptr);
        pShader->hShader = VK_NULL_HANDLE;
    }
}