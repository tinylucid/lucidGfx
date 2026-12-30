#include "runtime/src/texturePak.h"
#include "runtime/src/platform.h"


static constexpr u64 StagingSizeBytes = 64ull * 1024ull * 1024ull; // Must hold the largest texture.

static constexpr GfxFormat FormatLut[static_cast<u32>(AssetTextureFormat::Count)] =
{
    GfxFormat::Bc7Unorm,
    GfxFormat::Bc7Srgb
};

// Collects copies until the staging heap is full, then submits and waits.
struct Uploader
{
    GfxDevice *pDevice;
    GfxGpuHeap stagingHeap;
    GfxCommandPool *pPool;
    GfxTimelineSemaphore *pTimeline;
    GfxCommandBuffer *pCommands;
    u64 submitCount;
    u64 usedBytes;
};

static bool readTextureTable(Arena *pArena, const char *pPath, u32 expectedCount, u64 *pOutFileSizeBytes,
                             const AssetTexture **ppOutTextures);
static bool validateTexture(const AssetTexture &texture, u64 fileSizeBytes);
static bool createUploader(GfxDevice *pDevice, Uploader *pOutUploader);
static void destroyUploader(Uploader *pUploader);
static bool uploadTexture(Uploader *pUploader, const char *pPath, const AssetTexture &texture,
                          GfxRenderView **ppOutTexture);
static bool flushUploader(Uploader *pUploader);

bool texturePakLoad(GfxDevice *pDevice, Arena *pArena, const char *pPath, u32 expectedCount, TexturePak *pOutPak)
{
    if ((pDevice == nullptr) || (pArena == nullptr) || (pPath == nullptr) || (pOutPak == nullptr) ||
        (expectedCount == 0u))
    {
        return false;
    }

    u64 fileSizeBytes = 0u;
    const AssetTexture *pTextures = nullptr;
    if (!readTextureTable(pArena, pPath, expectedCount, &fileSizeBytes, &pTextures))
    {
        platformLogError("Missing, invalid or outdated .texpak; cook it with texcook.");
        return false;
    }

    TexturePak pak{};
    pak.ppTextures = static_cast<GfxRenderView**>(arenaAlloc(pArena, sizeof(GfxRenderView*) * expectedCount,
                                                             alignof(GfxRenderView*)));
    Uploader uploader{};
    bool ok = (pak.ppTextures != nullptr) && createUploader(pDevice, &uploader);
    for (u32 i = 0u; ok && (i < expectedCount); i += 1u)
    {
        ok = validateTexture(pTextures[i], fileSizeBytes) &&
             uploadTexture(&uploader, pPath, pTextures[i], &pak.ppTextures[i]);
        pak.textureCount += ok ? 1u : 0u;
        pak.sizeBytes += pTextures[i].sizeBytes;
    }
    ok = ok && flushUploader(&uploader);
    destroyUploader(&uploader);

    if (!ok)
    {
        platformLogError("Failed to load the textures.");
        texturePakDestroy(&pak);
        return false;
    }
    *pOutPak = pak;
    return true;
}

void texturePakDestroy(TexturePak *pPak)
{
    if (pPak == nullptr)
    {
        return;
    }

    for (u32 i = 0u; i < pPak->textureCount; i += 1u)
    {
        gfxDestroyTexture(pPak->ppTextures[i]);
    }
    *pPak = TexturePak{};
}

static bool readTextureTable(Arena *pArena, const char *pPath, u32 expectedCount, u64 *pOutFileSizeBytes,
                             const AssetTexture **ppOutTextures)
{
    AssetTexturePakHeader header{};
    if ((platformGetFileSize(pPath, pOutFileSizeBytes) != PlatformResult::Success) ||
        (platformReadFileRange(pPath, 0u, &header, sizeof(header)) != PlatformResult::Success) ||
        !assetValidateBlobHeader(&header.blob, AssetMagicTexturePak, AssetFormatVersionTexturePak,
                                 static_cast<u32>(sizeof(AssetTexturePakHeader)), *pOutFileSizeBytes) ||
        (header.textureCount != expectedCount))
    {
        return false;
    }

    const u64 tableSizeBytes = static_cast<u64>(expectedCount) * sizeof(AssetTexture);
    AssetTexture *pTextures = static_cast<AssetTexture*>(arenaAlloc(pArena, tableSizeBytes, alignof(AssetTexture)));
    *ppOutTextures = pTextures;
    return (pTextures != nullptr) &&
           (platformReadFileRange(pPath, header.texturesOffsetBytes, pTextures, tableSizeBytes) ==
            PlatformResult::Success);
}

static bool validateTexture(const AssetTexture &texture, u64 fileSizeBytes)
{
    if ((texture.width == 0u) || (texture.height == 0u) || (texture.mipCount == 0u) ||
        (texture.mipCount > GfxMaxTextureMips) ||
        (texture.format >= static_cast<u32>(AssetTextureFormat::Count)))
    {
        return false;
    }

    u64 sizeBytes = 0u;
    for (u32 mip = 0u; mip < texture.mipCount; mip += 1u)
    {
        sizeBytes += assetGetTextureMipSizeBytes(texture.width, texture.height, mip);
    }
    return (sizeBytes == texture.sizeBytes) && (texture.offsetBytes <= fileSizeBytes) &&
           (texture.sizeBytes <= (fileSizeBytes - texture.offsetBytes));
}

static bool createUploader(GfxDevice *pDevice, Uploader *pOutUploader)
{
    pOutUploader->pDevice = pDevice;
    pOutUploader->stagingHeap = gfxCreateGpuHeap(pDevice, StagingSizeBytes, GfxMemoryType::CpuVisible);
    pOutUploader->pPool = gfxCreateCommandPool(pDevice);
    pOutUploader->pTimeline = gfxCreateTimelineSemaphore(pDevice, 0u);
    pOutUploader->pCommands = gfxBeginCommands(pOutUploader->pPool);
    return (pOutUploader->stagingHeap.pCpu != nullptr) && (pOutUploader->pTimeline != nullptr) &&
           (pOutUploader->pCommands != nullptr);
}

static void destroyUploader(Uploader *pUploader)
{
    gfxDestroyTimelineSemaphore(pUploader->pTimeline);
    gfxDestroyCommandPool(pUploader->pPool);
    gfxDestroyGpuHeap(&pUploader->stagingHeap);
}

static bool uploadTexture(Uploader *pUploader, const char *pPath, const AssetTexture &texture,
                          GfxRenderView **ppOutTexture)
{
    if (texture.sizeBytes > StagingSizeBytes)
    {
        platformLogError("A texture is larger than the staging heap.");
        return false;
    }
    if ((texture.sizeBytes > (StagingSizeBytes - pUploader->usedBytes)) && !flushUploader(pUploader))
    {
        return false;
    }

    // Reading straight into the staging heap avoids an extra copy.
    if (platformReadFileRange(pPath, texture.offsetBytes, pUploader->stagingHeap.pCpu + pUploader->usedBytes,
                              texture.sizeBytes) != PlatformResult::Success)
    {
        return false;
    }

    GfxTextureDesc desc{};
    desc.format = FormatLut[texture.format];
    desc.extent = glm::uvec2(texture.width, texture.height);
    desc.mipCount = texture.mipCount;
    desc.usage = GfxTextureUsageSampled | GfxTextureUsageCopyTarget;
    GfxRenderView *pTexture = gfxCreateTexture(pUploader->pDevice, pUploader->pCommands, &desc);
    if (pTexture == nullptr)
    {
        return false;
    }

    for (u32 mip = 0u; mip < texture.mipCount; mip += 1u)
    {
        gfxCopyHeapToTexture(pUploader->pCommands, pTexture, mip, &pUploader->stagingHeap, pUploader->usedBytes);
        pUploader->usedBytes += assetGetTextureMipSizeBytes(texture.width, texture.height, mip);
    }
    *ppOutTexture = pTexture;
    return true;
}

// Submits the recorded copies, waits for them and starts over with an empty staging heap.
static bool flushUploader(Uploader *pUploader)
{
    gfxBarrier(pUploader->pCommands, GfxStageCopy, GfxStageAll);
    gfxEndCommands(pUploader->pCommands);

    GfxSubmitDesc submitDesc{};
    submitDesc.ppCommands = &pUploader->pCommands;
    submitDesc.commandCount = 1u;
    submitDesc.completion.pSemaphore = pUploader->pTimeline;
    submitDesc.completion.value = pUploader->submitCount + 1u;
    if (gfxSubmit(pUploader->pDevice, &submitDesc) != GfxResult::Success)
    {
        return false;
    }
    gfxWaitTimeline(submitDesc.completion);

    pUploader->submitCount += 1u;
    pUploader->usedBytes = 0u;
    gfxResetCommandPool(pUploader->pPool);
    pUploader->pCommands = gfxBeginCommands(pUploader->pPool);
    return pUploader->pCommands != nullptr;
}
