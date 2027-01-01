#include "runtime/src/shadowPass.h"
#include "runtime/src/platform.h"

#include <glm/common.hpp>


static constexpr GfxFormat AtlasFormat = GfxFormat::D16Unorm;
static constexpr u32 MinFaceSize = 32u;
static constexpr u32 MaxAtlasSize = 16384u;

static_assert(GpuSamplerPoint == static_cast<u32>(GfxSampler::PointClamp), "Sampler index mismatch.");
static_assert((GpuCullBinOpaque < GpuShadowBinCount) && (GpuCullBinMasked < GpuShadowBinCount),
              "Opaque and masked clusters must come first.");

struct LightConstants
{
    GpuShadowPassParams params[GpuShadowBinCount];
    GpuClusterDrawArgs drawArgs[GpuShadowBinCount];
};

static bool createPsos(GfxDevice *pDevice, const ShadowPassShaders &shaders, ShadowPassPsos *pOutPsos);
static void destroyPsos(ShadowPassPsos *pPsos);
static void destroySceneResources(ShadowPass *pPass);
static void chooseAtlasLayout(u32 lightCount, u32 preferredFaceSize, u32 *pOutFaceSize, glm::uvec2 *pOutExtent);
static void writeConstants(const ShadowPass &pass, u64 meshPassParamsAddress);
static void cullLight(const ShadowPass &pass, GfxCommandBuffer *pCommands, u32 lightIndex);
static void drawLight(const ShadowPass &pass, GfxCommandBuffer *pCommands, u32 lightIndex);
static u64 getDrawArgsOffset(u32 lightIndex, u32 bin);
static LightConstants *asLightConstants(u8 *pBytes);

bool shadowPassCreate(GfxDevice *pDevice, const ShadowPassShaders *pShaders, ShadowPass *pOutPass)
{
    if ((pDevice == nullptr) || (pShaders == nullptr) || (pOutPass == nullptr))
    {
        return false;
    }

    pOutPass->pDevice = pDevice;
    return createPsos(pDevice, *pShaders, &pOutPass->psos);
}

static bool createPsos(GfxDevice *pDevice, const ShadowPassShaders &shaders, ShadowPassPsos *pOutPsos)
{
    // Walls without thickness must cast shadows to both sides, so nothing is culled.
    GfxGraphicsPsoDesc depthDesc{};
    depthDesc.mesh = shaders.depthMesh;
    depthDesc.depthMode = GfxDepthMode::ReadWrite;
    depthDesc.cullMode = GfxCullMode::None;
    GfxGraphicsPsoDesc maskedDesc = depthDesc;
    maskedDesc.mesh = shaders.maskedMesh;
    maskedDesc.fragment = shaders.maskedFragment;

    ShadowPassPsos psos{};
    psos.pCull = gfxCreateComputePso(pDevice, &shaders.cull);
    psos.pDepth = gfxCreateGraphicsPso(pDevice, &depthDesc);
    psos.pMasked = gfxCreateGraphicsPso(pDevice, &maskedDesc);
    if ((psos.pCull == nullptr) || (psos.pDepth == nullptr) || (psos.pMasked == nullptr))
    {
        destroyPsos(&psos);
        return false;
    }
    *pOutPsos = psos;
    return true;
}

static void destroyPsos(ShadowPassPsos *pPsos)
{
    gfxDestroyPso(pPsos->pCull);
    gfxDestroyPso(pPsos->pDepth);
    gfxDestroyPso(pPsos->pMasked);
    *pPsos = ShadowPassPsos{};
}

void shadowPassDestroy(ShadowPass *pPass)
{
    if (pPass == nullptr)
    {
        return;
    }

    destroySceneResources(pPass);
    destroyPsos(&pPass->psos);
}

static void destroySceneResources(ShadowPass *pPass)
{
    gfxDestroyTexture(pPass->pAtlas);
    pPass->pAtlas = nullptr;
    gfxDestroyGpuHeap(&pPass->paramsHeap);
    gfxDestroyGpuHeap(&pPass->drawArgsHeap);
    gfxDestroyGpuHeap(&pPass->clusterHeap);
    pPass->atlasExtent = glm::uvec2(0u);
    pPass->faceSize = 0u;
    pPass->scene = ShadowPassSceneDesc{};
    pPass->isValid = false;
}

bool shadowPassSetShaders(ShadowPass *pPass, const ShadowPassShaders *pShaders)
{
    if ((pPass == nullptr) || (pShaders == nullptr))
    {
        return false;
    }

    ShadowPassPsos newPsos{};
    if (!createPsos(pPass->pDevice, *pShaders, &newPsos))
    {
        return false;
    }
    destroyPsos(&pPass->psos);
    pPass->psos = newPsos;
    pPass->isValid = false;
    return true;
}

bool shadowPassSetScene(ShadowPass *pPass, const ShadowPassSceneDesc *pDesc)
{
    if ((pPass == nullptr) || (pDesc == nullptr))
    {
        return false;
    }

    destroySceneResources(pPass);
    u64 clusterCount = 0u;
    for (u32 i = 0u; i < GpuShadowBinCount; i += 1u)
    {
        clusterCount += pDesc->binClusterCounts[i];
    }
    if ((pDesc->lightCount == 0u) || (clusterCount == 0u))
    {
        return true;
    }

    // Culling appends without a bounds check, and a cluster may be in every face.
    pPass->clusterHeap = gfxCreateGpuHeap(pPass->pDevice, clusterCount * GpuShadowFaceCount * sizeof(GpuShadowCluster),
                                          GfxMemoryType::GpuOnly);
    const u64 constantsSizeBytes = pDesc->lightCount * sizeof(LightConstants);
    pPass->paramsHeap = gfxCreateGpuHeap(pPass->pDevice, constantsSizeBytes, GfxMemoryType::CpuVisible);
    pPass->drawArgsHeap = gfxCreateGpuHeap(pPass->pDevice, constantsSizeBytes, GfxMemoryType::GpuOnly);
    if ((pPass->clusterHeap.gpuAddress == 0u) || (pPass->paramsHeap.pCpu == nullptr) ||
        (pPass->drawArgsHeap.gpuAddress == 0u))
    {
        destroySceneResources(pPass);
        return false;
    }
    pPass->scene = *pDesc;
    return true;
}

void shadowPassSetSettings(ShadowPass *pPass, const ShadowPassSettings *pSettings)
{
    if ((pPass == nullptr) || (pSettings == nullptr))
    {
        return;
    }

    const ShadowPassSettings &current = pPass->settings;
    const bool needsNewAtlas = pSettings->faceSize != current.faceSize;
    if (needsNewAtlas || (pSettings->lodErrorTexels != current.lodErrorTexels) ||
        (pSettings->nearPlaneShare != current.nearPlaneShare))
    {
        pPass->isValid = false;
    }
    if (needsNewAtlas)
    {
        gfxDestroyTexture(pPass->pAtlas);
        pPass->pAtlas = nullptr;
        pPass->hasAtlasFailed = false;
    }
    pPass->settings = *pSettings;
}

void shadowPassInvalidate(ShadowPass *pPass)
{
    if (pPass != nullptr)
    {
        pPass->isValid = false;
    }
}

bool shadowPassPrepare(ShadowPass *pPass, GfxCommandBuffer *pCommands)
{
    if ((pPass == nullptr) || (pCommands == nullptr) || (pPass->scene.lightCount == 0u) ||
        pPass->hasAtlasFailed)
    {
        return false;
    }
    if (pPass->pAtlas != nullptr)
    {
        return true;
    }

    chooseAtlasLayout(pPass->scene.lightCount, pPass->settings.faceSize, &pPass->faceSize, &pPass->atlasExtent);
    GfxTextureDesc atlasDesc{};
    atlasDesc.format = AtlasFormat;
    atlasDesc.extent = pPass->atlasExtent;
    atlasDesc.usage = GfxTextureUsageDepthTarget | GfxTextureUsageSampled;
    pPass->pAtlas = gfxCreateTexture(pPass->pDevice, pCommands, &atlasDesc);
    if (pPass->pAtlas == nullptr)
    {
        platformLogError("Failed to create the shadow atlas; drawing without shadows.");
        pPass->hasAtlasFailed = true;
        return false;
    }
    return true;
}

// Halves the resolution until all faces fit.
static void chooseAtlasLayout(u32 lightCount, u32 preferredFaceSize, u32 *pOutFaceSize, glm::uvec2 *pOutExtent)
{
    const u32 faceCount = lightCount * GpuShadowFaceCount;
    u32 faceSize = preferredFaceSize;
    while ((faceSize > MinFaceSize) && (faceCount > ((MaxAtlasSize / faceSize) * (MaxAtlasSize / faceSize))))
    {
        faceSize /= 2u;
    }

    const u32 facesPerRow = glm::min(faceCount, MaxAtlasSize / faceSize);
    *pOutFaceSize = faceSize;
    *pOutExtent = glm::uvec2(facesPerRow, (faceCount + facesPerRow - 1u) / facesPerRow) * faceSize;
}

void shadowPassRender(ShadowPass *pPass, GfxCommandBuffer *pCommands, u64 meshPassParamsAddress)
{
    if ((pPass == nullptr) || (pCommands == nullptr) || (pPass->pAtlas == nullptr))
    {
        return;
    }

    writeConstants(*pPass, meshPassParamsAddress);
    gfxCopyGpuHeap(pCommands, &pPass->drawArgsHeap, 0u, &pPass->paramsHeap, 0u, pPass->drawArgsHeap.sizeBytes);
    for (u32 i = 0u; i < pPass->scene.lightCount; i += 1u)
    {
        // The lights share the cluster list, so each one waits for the draws of the previous one.
        gfxBarrier(pCommands, GfxStageGeometry, GfxStageCompute);
        cullLight(*pPass, pCommands, i);
        gfxBarrier(pCommands, GfxStageCompute | GfxStageRaster, GfxStageIndirect | GfxStageGeometry | GfxStageRaster);
        drawLight(*pPass, pCommands, i);
    }
    pPass->renderCount += 1u;
    pPass->isValid = true;
}

static void writeConstants(const ShadowPass &pass, u64 meshPassParamsAddress)
{
    LightConstants *pConstants = asLightConstants(pass.paramsHeap.pCpu);
    for (u32 i = 0u; i < pass.scene.lightCount; i += 1u)
    {
        u32 firstCluster = 0u;
        for (u32 bin = 0u; bin < GpuShadowBinCount; bin += 1u)
        {
            GpuShadowPassParams params{};
            params.meshPassBda = meshPassParamsAddress;
            params.clustersBda = pass.clusterHeap.gpuAddress;
            params.drawArgsBda = pass.drawArgsHeap.gpuAddress + getDrawArgsOffset(i, bin);
            params.lightIndex = i;
            pConstants[i].params[bin] = params;

            GpuClusterDrawArgs drawArgs{};
            drawArgs.groupCountX = GpuClusterGridWidth;
            drawArgs.groupCountZ = 1u;
            drawArgs.firstCluster = firstCluster;
            pConstants[i].drawArgs[bin] = drawArgs;
            firstCluster += pass.scene.binClusterCounts[bin] * GpuShadowFaceCount;
        }
    }
}

static void cullLight(const ShadowPass &pass, GfxCommandBuffer *pCommands, u32 lightIndex)
{
    gfxBindPso(pCommands, pass.psos.pCull);
    gfxDispatch(pCommands, pass.paramsHeap.gpuAddress + (lightIndex * sizeof(LightConstants)),
                glm::uvec3(pass.scene.cullTaskCount, 1u, 1u));
}

static void drawLight(const ShadowPass &pass, GfxCommandBuffer *pCommands, u32 lightIndex)
{
    GfxDepthAttachment depthAttachment{};
    depthAttachment.pRenderView = pass.pAtlas;
    depthAttachment.load = (lightIndex == 0u) ? GfxLoadOp::Clear : GfxLoadOp::Load;
    depthAttachment.store = GfxStoreOp::Store;
    depthAttachment.clear = 0.0f;
    GfxRenderingDesc renderingDesc{};
    renderingDesc.pDepth = &depthAttachment;

    const GfxPso *const ppPsos[GpuShadowBinCount] = { pass.psos.pDepth, pass.psos.pMasked };
    gfxBeginRendering(pCommands, &renderingDesc);
    for (u32 bin = 0u; bin < GpuShadowBinCount; bin += 1u)
    {
        if (pass.scene.binClusterCounts[bin] > 0u)
        {
            const u64 paramsOffset = (lightIndex * sizeof(LightConstants)) + (bin * sizeof(GpuShadowPassParams));
            gfxBindPso(pCommands, ppPsos[bin]);
            gfxDrawMeshTasksIndirect(pCommands, pass.paramsHeap.gpuAddress + paramsOffset, &pass.drawArgsHeap,
                                     getDrawArgsOffset(lightIndex, bin));
        }
    }
    gfxEndRendering(pCommands);
}

static u64 getDrawArgsOffset(u32 lightIndex, u32 bin)
{
    return (lightIndex * sizeof(LightConstants)) + offsetof(LightConstants, drawArgs) +
           (bin * sizeof(GpuClusterDrawArgs));
}

static LightConstants *asLightConstants(u8 *pBytes)
{
    return reinterpret_cast<LightConstants*>(pBytes);
}
