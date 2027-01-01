#include "runtime/src/shadowProbe.h"


struct FrameConstants
{
    GpuShadowProbeParams params;
    GpuShadowProbeResult emptyResult;
};

static GpuShadowProbeParams makeParams(const ShadowProbe &probe, const ShadowProbeDrawDesc &desc);
static FrameConstants *asFrameConstants(u8 *pBytes);
static const GpuShadowProbeResult *asResult(const u8 *pBytes);

bool shadowProbeCreate(GfxDevice *pDevice, const GfxShaderStage *pShader, ShadowProbe *pOutProbe)
{
    if ((pDevice == nullptr) || (pShader == nullptr) || (pOutProbe == nullptr))
    {
        return false;
    }

    pOutProbe->pDevice = pDevice;
    pOutProbe->pPso = gfxCreateComputePso(pDevice, pShader);
    pOutProbe->resultHeap = gfxCreateGpuHeap(pDevice, sizeof(GpuShadowProbeResult), GfxMemoryType::GpuOnly);
    bool ok = (pOutProbe->pPso != nullptr) && (pOutProbe->resultHeap.gpuAddress != 0u);
    for (u32 i = 0u; i < ShadowProbeFrameSlots; i += 1u)
    {
        pOutProbe->paramsHeaps[i] = gfxCreateGpuHeap(pDevice, sizeof(FrameConstants), GfxMemoryType::CpuVisible);
        pOutProbe->readbackHeaps[i] = gfxCreateGpuHeap(pDevice, sizeof(GpuShadowProbeResult),
                                                       GfxMemoryType::CpuCached);
        ok = ok && (pOutProbe->paramsHeaps[i].pCpu != nullptr) && (pOutProbe->readbackHeaps[i].pCpu != nullptr);
    }
    if (!ok)
    {
        shadowProbeDestroy(pOutProbe);
        return false;
    }
    return true;
}

void shadowProbeDestroy(ShadowProbe *pProbe)
{
    if (pProbe == nullptr)
    {
        return;
    }

    gfxDestroyPso(pProbe->pPso);
    pProbe->pPso = nullptr;
    gfxDestroyGpuHeap(&pProbe->resultHeap);
    for (u32 i = 0u; i < ShadowProbeFrameSlots; i += 1u)
    {
        gfxDestroyGpuHeap(&pProbe->paramsHeaps[i]);
        gfxDestroyGpuHeap(&pProbe->readbackHeaps[i]);
        pProbe->isPending[i] = false;
    }
}

bool shadowProbeSetShader(ShadowProbe *pProbe, const GfxShaderStage *pShader)
{
    if ((pProbe == nullptr) || (pShader == nullptr))
    {
        return false;
    }

    GfxPso *pNewPso = gfxCreateComputePso(pProbe->pDevice, pShader);
    if (pNewPso == nullptr)
    {
        return false;
    }
    gfxDestroyPso(pProbe->pPso);
    pProbe->pPso = pNewPso;
    return true;
}

void shadowProbeRecord(ShadowProbe *pProbe, GfxCommandBuffer *pCommands, u32 frameSlot,
                       const ShadowProbeDrawDesc *pDesc)
{
    if ((pProbe == nullptr) || (pCommands == nullptr) || (pDesc == nullptr) || (pDesc->pRequest == nullptr) ||
        (pProbe->pPso == nullptr) || (frameSlot >= ShadowProbeFrameSlots))
    {
        return;
    }

    const GfxGpuHeap &paramsHeap = pProbe->paramsHeaps[frameSlot];
    FrameConstants *pConstants = asFrameConstants(paramsHeap.pCpu);
    pConstants->params = makeParams(*pProbe, *pDesc);
    GpuShadowProbeResult emptyResult{};
    emptyResult.minHeight = 0xFFFFFFFFu;
    pConstants->emptyResult = emptyResult;
    gfxCopyGpuHeap(pCommands, &pProbe->resultHeap, 0u, &paramsHeap, offsetof(FrameConstants, emptyResult),
                   sizeof(GpuShadowProbeResult));

    const u32 groupsPerAxis = pDesc->pRequest->needsSunRange ? (GpuShadowProbeRangeSize / GpuShadowProbeGroupSize) : 1u;
    gfxBarrier(pCommands, GfxStageCompute | GfxStageRaster, GfxStageCompute);
    gfxBindPso(pCommands, pProbe->pPso);
    gfxDispatch(pCommands, paramsHeap.gpuAddress + offsetof(FrameConstants, params),
                glm::uvec3(groupsPerAxis, groupsPerAxis, 1u));
    gfxBarrier(pCommands, GfxStageCompute, GfxStageCopy);
    gfxCopyGpuHeap(pCommands, &pProbe->readbackHeaps[frameSlot], 0u, &pProbe->resultHeap, 0u,
                   sizeof(GpuShadowProbeResult));
    gfxBarrier(pCommands, GfxStageCopy, GfxStageHost);

    pProbe->requests[frameSlot] = *pDesc->pRequest;
    pProbe->cameraPositions[frameSlot] = pDesc->cameraPosition;
    pProbe->isPending[frameSlot] = true;
}

static GpuShadowProbeParams makeParams(const ShadowProbe &probe, const ShadowProbeDrawDesc &desc)
{
    const ShadowProbeRequest &request = *desc.pRequest;
    const GfxRenderView *pMap = (request.map == ShadowMapKind::Sun) ? desc.pSunAtlas : desc.pLampAtlas;
    const glm::vec3 position = glm::vec3(request.receiverPosition - desc.cameraPosition);
    GpuShadowProbeParams params{};
    params.meshPassBda = desc.meshPassParamsAddress;
    params.resultBda = probe.resultHeap.gpuAddress;
    params.receiverPosition = GpuFloat4{ position.x, position.y, position.z, 1.0f };
    params.receiverNormal = GpuFloat4{ request.receiverNormal.x, request.receiverNormal.y, request.receiverNormal.z,
                                       0.0f };
    params.pixelX = request.pixel.x;
    params.pixelY = request.pixel.y;
    params.flags |= request.hasPixel ? GpuShadowProbeFlagPixel : 0u;
    params.flags |= request.hasReceiver ? GpuShadowProbeFlagReceiver : 0u;
    params.flags |= request.needsSunRange ? GpuShadowProbeFlagSunRange : 0u;
    if (request.hasMapTexel && (pMap != nullptr))
    {
        params.flags |= GpuShadowProbeFlagMapTexel;
        params.mapTextureIndex = gfxGetSampledIndex(pMap);
        params.mapTexelX = request.mapTexel.x;
        params.mapTexelY = request.mapTexel.y;
    }
    return params;
}

ShadowProbeResult shadowProbeRead(ShadowProbe *pProbe, u32 frameSlot)
{
    ShadowProbeResult result{};
    if ((pProbe == nullptr) || (frameSlot >= ShadowProbeFrameSlots) || !pProbe->isPending[frameSlot])
    {
        return result;
    }

    result.request = pProbe->requests[frameSlot];
    result.cameraPosition = pProbe->cameraPositions[frameSlot];
    result.data = *asResult(pProbe->readbackHeaps[frameSlot].pCpu);
    result.isValid = true;
    pProbe->isPending[frameSlot] = false;
    return result;
}

static FrameConstants *asFrameConstants(u8 *pBytes)
{
    return reinterpret_cast<FrameConstants*>(pBytes);
}

static const GpuShadowProbeResult *asResult(const u8 *pBytes)
{
    return reinterpret_cast<const GpuShadowProbeResult*>(pBytes);
}
