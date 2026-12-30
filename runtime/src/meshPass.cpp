#include "runtime/src/meshPass.h"
#include "shared/gpuAbi.h"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/matrix.hpp>


static constexpr GfxFormat VisibilityFormat = GfxFormat::Rg32Uint;
static constexpr GfxFormat ColorFormat = GfxFormat::Rgba16Float;

struct FrameConstants
{
    GpuMeshPassParams params;
    GpuClusterDrawArgs drawArgs;
    GpuInstanceData instances[MeshPassMaxInstances];
};

static bool createPsos(GfxDevice *pDevice, const MeshPassShaders &shaders, MeshPassPsos *pOutPsos);
static void destroyPsos(MeshPassPsos *pPsos);
static bool readFile(GfxDevice *pDevice, const char *pPath, GfxGpuHeap *pOutStagingHeap, u64 *pOutSizeBytes);
static bool validatePakHeader(const AssetPakHeader &header, u64 fileSizeBytes);
static bool addPakMeshes(MeshPass *pPass, const u8 *pFileBytes, const AssetPakHeader &header);
static bool readPakInstances(const MeshPass &pass, const u8 *pFileBytes, const AssetPakHeader &header,
                             u32 firstMesh, MeshPassInstance *pOutInstances);
static void addMesh(MeshPass *pPass, const AssetMeshHeader &header, u64 blobAddress);
static bool validateMeshHeader(const AssetMeshHeader &header, u64 fileSizeBytes);
static bool isSectionValid(const AssetBlobHeader &blob, u64 offsetBytes, u64 count, u64 strideBytes);
static bool uploadGeometry(MeshPass *pPass, const GfxGpuHeap *pStagingHeap, u64 offsetBytes, u64 sizeBytes);
static void destroyTargets(MeshPass *pPass);
static void writeFrameConstants(MeshPass *pPass, const MeshPassDrawDesc &desc);
static void writeViewParams(const MeshPass &pass, const MeshPassDrawDesc &desc, GpuMeshPassParams *pOutParams);
static GpuInstanceData buildInstance(const MeshPassMesh &mesh, const MeshPassInstance &instance,
                                     const glm::dvec3 &cameraPosition);
static void cullClusters(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot);
static void drawVisibility(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot, GfxLoadOp loadOp);
static void shadeVisibility(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot);
static const AssetMeshHeader *asMeshHeader(const u8 *pBytes);
static FrameConstants *asFrameConstants(u8 *pBytes);
static const AssetPakHeader *asPakHeader(const u8 *pBytes);
static const AssetPakMesh *asPakMeshes(const u8 *pBytes);
static const AssetPakMaterial *asPakMaterials(const u8 *pBytes);
static const AssetPakInstance *asPakInstances(const u8 *pBytes);
static GpuMeshData *asMeshData(u8 *pBytes);
static GpuCullTask *asCullTasks(u8 *pBytes);
static GpuFloat4 toGpuFloat4(const glm::vec4 &value);

bool meshPassCreate(GfxDevice *pDevice, Arena *pArena, const MeshPassShaders *pShaders, MeshPass *pOutPass)
{
    if ((pDevice == nullptr) || (pArena == nullptr) || (pShaders == nullptr) || (pOutPass == nullptr))
    {
        return false;
    }

    pOutPass->pDevice = pDevice;
    bool ok = createPsos(pDevice, *pShaders, &pOutPass->psos);

    pOutPass->pMeshes = static_cast<MeshPassMesh*>(arenaAlloc(pArena, sizeof(MeshPassMesh) * MeshPassMaxMeshes,
                                                              alignof(MeshPassMesh)));
    ok = ok && (pOutPass->pMeshes != nullptr);

    pOutPass->meshDataHeap = gfxCreateGpuHeap(pDevice, sizeof(GpuMeshData) * MeshPassMaxMeshes,
                                              GfxMemoryType::CpuVisible);
    pOutPass->visibleClusterHeap = gfxCreateGpuHeap(pDevice, sizeof(GpuVisibleCluster) * MeshPassMaxVisibleClusters,
                                                    GfxMemoryType::GpuOnly);
    pOutPass->cullTaskHeap = gfxCreateGpuHeap(pDevice, sizeof(GpuCullTask) * MeshPassMaxCullTasks,
                                              GfxMemoryType::CpuVisible);
    ok = ok && (pOutPass->meshDataHeap.pCpu != nullptr) && (pOutPass->visibleClusterHeap.gpuAddress != 0u) &&
         (pOutPass->cullTaskHeap.pCpu != nullptr);
    for (u32 i = 0u; i < MeshPassFrameSlots; i += 1u)
    {
        pOutPass->frameHeaps[i] = gfxCreateGpuHeap(pDevice, sizeof(FrameConstants), GfxMemoryType::CpuVisible);
        ok = ok && (pOutPass->frameHeaps[i].pCpu != nullptr);
    }

    if (!ok)
    {
        meshPassDestroy(pOutPass);
    }
    return ok;
}

static bool createPsos(GfxDevice *pDevice, const MeshPassShaders &shaders, MeshPassPsos *pOutPsos)
{
    GfxColorTargetDesc visibilityTarget{};
    visibilityTarget.format = VisibilityFormat;
    visibilityTarget.writeMask = 0x0Fu;

    GfxGraphicsPsoDesc visibilityDesc{};
    visibilityDesc.mesh = shaders.visibilityMesh;
    visibilityDesc.fragment = shaders.visibilityFragment;
    visibilityDesc.pColorTargets = &visibilityTarget;
    visibilityDesc.colorTargetCount = 1u;
    visibilityDesc.depthMode = GfxDepthMode::ReadWrite;
    visibilityDesc.cullMode = GfxCullMode::Clockwise;

    MeshPassPsos psos{};
    psos.pClusterCull = gfxCreateComputePso(pDevice, &shaders.clusterCull);
    psos.pVisibility = gfxCreateGraphicsPso(pDevice, &visibilityDesc);
    psos.pShade = gfxCreateComputePso(pDevice, &shaders.visibilityShade);
    if ((psos.pClusterCull == nullptr) || (psos.pVisibility == nullptr) || (psos.pShade == nullptr))
    {
        destroyPsos(&psos);
        return false;
    }

    *pOutPsos = psos;
    return true;
}

static void destroyPsos(MeshPassPsos *pPsos)
{
    gfxDestroyPso(pPsos->pClusterCull);
    gfxDestroyPso(pPsos->pVisibility);
    gfxDestroyPso(pPsos->pShade);
    *pPsos = MeshPassPsos{};
}

void meshPassDestroy(MeshPass *pPass)
{
    if (pPass == nullptr)
    {
        return;
    }

    destroyTargets(pPass);
    for (u32 i = 0u; i < MeshPassMaxFiles; i += 1u)
    {
        gfxDestroyGpuHeap(&pPass->geometryHeaps[i]);
    }
    pPass->fileCount = 0u;
    pPass->meshCount = 0u;
    pPass->instanceCount = 0u;
    pPass->cullTaskCount = 0u;
    pPass->totals = MeshPassTotals{};
    for (u32 i = 0u; i < MeshPassFrameSlots; i += 1u)
    {
        gfxDestroyGpuHeap(&pPass->frameHeaps[i]);
    }
    gfxDestroyGpuHeap(&pPass->visibleClusterHeap);
    gfxDestroyGpuHeap(&pPass->cullTaskHeap);
    gfxDestroyGpuHeap(&pPass->meshDataHeap);
    destroyPsos(&pPass->psos);
    pPass->pDevice = nullptr;
}

bool meshPassAddMesh(MeshPass *pPass, const char *pMeshPath)
{
    if ((pPass == nullptr) || (pPass->pDevice == nullptr) || (pMeshPath == nullptr))
    {
        return false;
    }
    if ((pPass->fileCount >= MeshPassMaxFiles) || (pPass->meshCount >= MeshPassMaxMeshes))
    {
        platformLogError("Too many meshes.");
        return false;
    }

    GfxGpuHeap stagingHeap{};
    u64 fileSizeBytes = 0u;
    bool ok = readFile(pPass->pDevice, pMeshPath, &stagingHeap, &fileSizeBytes);
    if (ok)
    {
        const AssetMeshHeader header = *asMeshHeader(stagingHeap.pCpu);
        ok = validateMeshHeader(header, fileSizeBytes);
        if (!ok)
        {
            platformLogError("Invalid or outdated .meshbin; recook it with meshcook.");
        }

        ok = ok && uploadGeometry(pPass, &stagingHeap, 0u, fileSizeBytes);
        if (ok)
        {
            addMesh(pPass, header, pPass->geometryHeaps[pPass->fileCount - 1u].gpuAddress);
        }
    }
    gfxDestroyGpuHeap(&stagingHeap);
    return ok;
}

bool meshPassAddScene(MeshPass *pPass, const char *pPakPath, MeshPassInstance *pOutInstances, u32 *pOutInstanceCount,
                      MeshPassScene *pOutScene)
{
    if ((pPass == nullptr) || (pPass->pDevice == nullptr) || (pPakPath == nullptr) || (pOutInstances == nullptr) ||
        (pOutInstanceCount == nullptr) || (pOutScene == nullptr) || (pPass->fileCount >= MeshPassMaxFiles))
    {
        return false;
    }

    GfxGpuHeap stagingHeap{};
    u64 fileSizeBytes = 0u;
    if (!readFile(pPass->pDevice, pPakPath, &stagingHeap, &fileSizeBytes))
    {
        gfxDestroyGpuHeap(&stagingHeap);
        return false;
    }

    const u8 *pFileBytes = stagingHeap.pCpu;
    const u32 firstMesh = pPass->meshCount;
    AssetPakHeader header{};
    bool ok = fileSizeBytes >= sizeof(AssetPakHeader);
    if (ok)
    {
        header = *asPakHeader(pFileBytes);
        ok = validatePakHeader(header, fileSizeBytes);
    }
    ok = ok && uploadGeometry(pPass, &stagingHeap, header.meshBlobsOffsetBytes,
                              fileSizeBytes - header.meshBlobsOffsetBytes) &&
         addPakMeshes(pPass, pFileBytes, header) &&
         readPakInstances(*pPass, pFileBytes, header, firstMesh, pOutInstances);
    gfxDestroyGpuHeap(&stagingHeap);
    if (!ok)
    {
        platformLogError("Invalid, outdated or too large .pak; recook it with meshcook.");
        pPass->meshCount = firstMesh;
        return false;
    }

    const glm::quat cameraRotation(header.cameraRotation[3], header.cameraRotation[0], header.cameraRotation[1],
                                   header.cameraRotation[2]);
    pOutScene->boundsCenter = glm::dvec3(header.boundsCenter[0], header.boundsCenter[1], header.boundsCenter[2]);
    pOutScene->boundsRadius = header.boundsRadius;
    pOutScene->hasCamera = header.hasCamera != 0u;
    pOutScene->cameraPosition = glm::dvec3(header.cameraPosition[0], header.cameraPosition[1],
                                           header.cameraPosition[2]);
    pOutScene->cameraBackward = cameraRotation * glm::vec3(0.0f, 0.0f, 1.0f);
    *pOutInstanceCount = header.instanceCount;
    return true;
}

// Reads straight into staging memory, which avoids an extra copy of the whole file. Destroy the heap in any case.
static bool readFile(GfxDevice *pDevice, const char *pPath, GfxGpuHeap *pOutStagingHeap, u64 *pOutSizeBytes)
{
    u64 fileSizeBytes = 0u;
    if ((platformGetFileSize(pPath, &fileSizeBytes) != PlatformResult::Success) ||
        (fileSizeBytes < sizeof(AssetMeshHeader)))
    {
        platformLogError("Cannot read the cooked mesh file.");
        return false;
    }

    *pOutStagingHeap = gfxCreateGpuHeap(pDevice, fileSizeBytes, GfxMemoryType::CpuVisible);
    if (pOutStagingHeap->pCpu == nullptr)
    {
        platformLogError("Failed to allocate mesh staging memory.");
        return false;
    }

    u8 *pFileBytes = nullptr;
    if ((platformReadEntireFile(pPath, pOutStagingHeap->pCpu, pOutStagingHeap->sizeBytes, 1u, &pFileBytes,
                                pOutSizeBytes) != PlatformResult::Success) ||
        (*pOutSizeBytes != fileSizeBytes))
    {
        platformLogError("Failed to read the cooked mesh file.");
        return false;
    }
    return true;
}

static bool validatePakHeader(const AssetPakHeader &header, u64 fileSizeBytes)
{
    return assetValidateBlobHeader(&header.blob, AssetMagicPak, AssetFormatVersionPak,
                                   static_cast<u32>(sizeof(AssetPakHeader)), fileSizeBytes) &&
           (header.meshCount > 0u) && (header.meshCount <= MeshPassMaxMeshes) &&
           (header.instanceCount > 0u) && (header.instanceCount <= MeshPassMaxInstances) &&
           (header.materialCount > 0u) &&
           isSectionValid(header.blob, header.meshesOffsetBytes, header.meshCount, sizeof(AssetPakMesh)) &&
           isSectionValid(header.blob, header.materialsOffsetBytes, header.materialCount,
                          sizeof(AssetPakMaterial)) &&
           isSectionValid(header.blob, header.instancesOffsetBytes, header.instanceCount,
                          sizeof(AssetPakInstance)) &&
           (header.meshBlobsOffsetBytes < fileSizeBytes);
}

static bool addPakMeshes(MeshPass *pPass, const u8 *pFileBytes, const AssetPakHeader &header)
{
    if (header.meshCount > (MeshPassMaxMeshes - pPass->meshCount))
    {
        return false;
    }

    const u64 fileSizeBytes = header.blob.payloadOffsetBytes + header.blob.payloadSizeBytes;
    const u64 geometryAddress = pPass->geometryHeaps[pPass->fileCount - 1u].gpuAddress;
    const AssetPakMesh *pPakMeshes = asPakMeshes(pFileBytes + header.meshesOffsetBytes);
    for (u32 i = 0u; i < header.meshCount; i += 1u)
    {
        const AssetPakMesh pakMesh = pPakMeshes[i];
        if ((pakMesh.offsetBytes < header.meshBlobsOffsetBytes) || (pakMesh.offsetBytes > fileSizeBytes) ||
            ((pakMesh.offsetBytes % AssetDiskAlignmentBytes) != 0u) || (pakMesh.sizeBytes < sizeof(AssetMeshHeader)) ||
            (pakMesh.sizeBytes > (fileSizeBytes - pakMesh.offsetBytes)))
        {
            return false;
        }

        const AssetMeshHeader meshHeader = *asMeshHeader(pFileBytes + pakMesh.offsetBytes);
        if (!validateMeshHeader(meshHeader, pakMesh.sizeBytes))
        {
            return false;
        }
        addMesh(pPass, meshHeader, geometryAddress + (pakMesh.offsetBytes - header.meshBlobsOffsetBytes));
    }
    return true;
}

static bool readPakInstances(const MeshPass &pass, const u8 *pFileBytes, const AssetPakHeader &header,
                             u32 firstMesh, MeshPassInstance *pOutInstances)
{
    const AssetPakInstance *pSources = asPakInstances(pFileBytes + header.instancesOffsetBytes);
    const AssetPakMaterial *pMaterials = asPakMaterials(pFileBytes + header.materialsOffsetBytes);
    for (u32 i = 0u; i < header.instanceCount; i += 1u)
    {
        const AssetPakInstance source = pSources[i];
        if ((source.meshIndex >= header.meshCount) || (source.materialIndex >= header.materialCount) ||
            !(source.scale > 0.0f))
        {
            return false;
        }

        const bool isDoubleSided = (pMaterials[source.materialIndex].flags & AssetMaterialFlagDoubleSided) != 0u;
        MeshPassInstance instance{};
        instance.position = glm::dvec3(source.position[0], source.position[1], source.position[2]);
        instance.rotation = glm::mat3_cast(glm::quat(source.rotation[3], source.rotation[0], source.rotation[1],
                                                     source.rotation[2]));
        instance.scale = source.scale;
        instance.meshIndex = firstMesh + source.meshIndex;
        instance.materialIndex = source.materialIndex;
        instance.flags = isDoubleSided ? GpuInstanceFlagDoubleSided : 0u;
        pOutInstances[i] = instance;
    }
    return true;
}

// blobAddress is where the start of the .meshbin blob is, or would be, in VRAM.
static void addMesh(MeshPass *pPass, const AssetMeshHeader &header, u64 blobAddress)
{
    GpuMeshData meshData{};
    meshData.verticesBda = blobAddress + header.verticesOffsetBytes;
    meshData.meshletVerticesBda = blobAddress + header.meshletVerticesOffsetBytes;
    meshData.meshletTrianglesBda = blobAddress + header.meshletTrianglesOffsetBytes;
    meshData.meshletsBda = blobAddress + header.meshletsOffsetBytes;
    meshData.clusterLodsBda = blobAddress + header.clusterLodsOffsetBytes;
    meshData.lodGroupsBda = blobAddress + header.lodGroupsOffsetBytes;
    meshData.boundsCenterX = header.boundsCenter[0];
    meshData.boundsCenterY = header.boundsCenter[1];
    meshData.boundsCenterZ = header.boundsCenter[2];
    meshData.boundsRadius = header.boundsRadius;
    asMeshData(pPass->meshDataHeap.pCpu)[pPass->meshCount] = meshData;

    MeshPassMesh mesh{};
    mesh.meshDataAddress = pPass->meshDataHeap.gpuAddress + (pPass->meshCount * sizeof(GpuMeshData));
    mesh.meshletCount = header.meshletCount;
    mesh.sourceTriangleCount = header.sourceTriangleCount;
    mesh.lodLevelCount = header.lodLevelCount;
    mesh.boundsCenter = glm::vec3(header.boundsCenter[0], header.boundsCenter[1], header.boundsCenter[2]);
    mesh.boundsRadius = header.boundsRadius;
    pPass->pMeshes[pPass->meshCount] = mesh;
    pPass->meshCount += 1u;
}

// Checks sizes and offsets only; meshcook has already validated every index.
static bool validateMeshHeader(const AssetMeshHeader &header, u64 fileSizeBytes)
{
    return assetValidateBlobHeader(&header.blob, AssetMagicMesh, AssetFormatVersionMesh,
                                   static_cast<u32>(sizeof(AssetMeshHeader)), fileSizeBytes) &&
           (header.meshletCount > 0u) && (header.lodGroupCount > 0u) &&
           isSectionValid(header.blob, header.verticesOffsetBytes, header.vertexCount, sizeof(GpuVertex)) &&
           isSectionValid(header.blob, header.meshletVerticesOffsetBytes, header.meshletVertexCount, sizeof(u32)) &&
           isSectionValid(header.blob, header.meshletTrianglesOffsetBytes, header.meshletTriangleCount, sizeof(u32)) &&
           isSectionValid(header.blob, header.meshletsOffsetBytes, header.meshletCount, sizeof(GpuMeshlet)) &&
           isSectionValid(header.blob, header.clusterLodsOffsetBytes, header.meshletCount, sizeof(GpuClusterLod)) &&
           isSectionValid(header.blob, header.lodGroupsOffsetBytes, header.lodGroupCount, sizeof(GpuLodGroup));
}

static bool isSectionValid(const AssetBlobHeader &blob, u64 offsetBytes, u64 count, u64 strideBytes)
{
    const u64 payloadEndBytes = blob.payloadOffsetBytes + blob.payloadSizeBytes;
    return ((offsetBytes % AssetGpuAlignmentBytes) == 0u) &&
           (offsetBytes >= blob.payloadOffsetBytes) &&
           (offsetBytes <= payloadEndBytes) &&
           ((count * strideBytes) <= (payloadEndBytes - offsetBytes));
}

// Copies a part of the file into a new geometry heap, the last one of the pass.
static bool uploadGeometry(MeshPass *pPass, const GfxGpuHeap *pStagingHeap, u64 offsetBytes, u64 sizeBytes)
{
    GfxDevice *pDevice = pPass->pDevice;
    GfxGpuHeap *pOutHeap = &pPass->geometryHeaps[pPass->fileCount];
    *pOutHeap = gfxCreateGpuHeap(pDevice, sizeBytes, GfxMemoryType::GpuOnly);
    GfxCommandPool *pPool = gfxCreateCommandPool(pDevice);
    GfxTimelineSemaphore *pTimeline = gfxCreateTimelineSemaphore(pDevice, 0u);
    GfxCommandBuffer *pCommands = gfxBeginCommands(pPool);

    bool ok = (pOutHeap->gpuAddress != 0u) && (pTimeline != nullptr) && (pCommands != nullptr);
    if (ok)
    {
        gfxCopyGpuHeap(pCommands, pOutHeap, 0u, pStagingHeap, offsetBytes, sizeBytes);
        gfxEndCommands(pCommands);

        GfxSubmitDesc submitDesc{};
        submitDesc.ppCommands = &pCommands;
        submitDesc.commandCount = 1u;
        submitDesc.completion.pSemaphore = pTimeline;
        submitDesc.completion.value = 1u;
        ok = gfxSubmit(pDevice, &submitDesc) == GfxResult::Success;
        if (ok)
        {
            gfxWaitTimeline(submitDesc.completion);
        }
    }

    if (ok)
    {
        pPass->fileCount += 1u;
    }
    else
    {
        platformLogError("Failed to upload the mesh to VRAM.");
        gfxDestroyGpuHeap(pOutHeap);
    }
    gfxDestroyTimelineSemaphore(pTimeline);
    gfxDestroyCommandPool(pPool);
    return ok;
}

bool meshPassSetInstances(MeshPass *pPass, const MeshPassInstance *pInstances, u32 instanceCount)
{
    if ((pPass == nullptr) || (pInstances == nullptr) || (instanceCount > MeshPassMaxInstances))
    {
        return false;
    }

    GpuCullTask *pTasks = asCullTasks(pPass->cullTaskHeap.pCpu);
    MeshPassTotals totals{};
    u32 taskCount = 0u;
    for (u32 i = 0u; i < instanceCount; i += 1u)
    {
        if (pInstances[i].meshIndex >= pPass->meshCount)
        {
            return false;
        }

        // Culling appends without a bounds check, so the visible cluster list must be able to hold every cluster.
        const MeshPassMesh &mesh = pPass->pMeshes[pInstances[i].meshIndex];
        const u32 instanceTaskCount = (mesh.meshletCount + GpuCullGroupSize - 1u) / GpuCullGroupSize;
        if ((mesh.meshletCount > (MeshPassMaxVisibleClusters - totals.clusterCount)) ||
            (instanceTaskCount > (MeshPassMaxCullTasks - taskCount)))
        {
            platformLogError("The scene has too many clusters.");
            return false;
        }

        for (u32 j = 0u; j < instanceTaskCount; j += 1u)
        {
            GpuCullTask task{};
            task.instanceId = i;
            task.firstMeshlet = j * GpuCullGroupSize;
            task.meshletCount = glm::min(mesh.meshletCount - task.firstMeshlet, GpuCullGroupSize);
            pTasks[taskCount + j] = task;
        }
        taskCount += instanceTaskCount;
        totals.clusterCount += mesh.meshletCount;
        totals.sourceTriangleCount += mesh.sourceTriangleCount;
        totals.lodLevelCount = glm::max(totals.lodLevelCount, mesh.lodLevelCount);
    }

    pPass->totals = totals;
    pPass->instanceCount = instanceCount;
    pPass->cullTaskCount = taskCount;
    return true;
}

bool meshPassSetShaders(MeshPass *pPass, const MeshPassShaders *pShaders)
{
    if ((pPass == nullptr) || (pShaders == nullptr))
    {
        return false;
    }

    MeshPassPsos newPsos{};
    if (!createPsos(pPass->pDevice, *pShaders, &newPsos))
    {
        return false;
    }

    destroyPsos(&pPass->psos);
    pPass->psos = newPsos;
    return true;
}

bool meshPassResize(MeshPass *pPass, GfxCommandBuffer *pCommands, glm::uvec2 extent)
{
    if ((pPass == nullptr) || (pCommands == nullptr))
    {
        return false;
    }

    destroyTargets(pPass);

    GfxTextureDesc visibilityDesc{};
    visibilityDesc.format = VisibilityFormat;
    visibilityDesc.extent = extent;
    visibilityDesc.usage = GfxTextureUsageColorTarget | GfxTextureUsageSampled;
    pPass->pVisibilityTarget = gfxCreateTexture(pPass->pDevice, pCommands, &visibilityDesc);

    // Sampled so that the depth pyramid for occlusion culling can be built from it.
    GfxTextureDesc depthDesc{};
    depthDesc.format = GfxFormat::D32Float;
    depthDesc.extent = extent;
    depthDesc.usage = GfxTextureUsageDepthTarget | GfxTextureUsageSampled;
    pPass->pDepthTarget = gfxCreateTexture(pPass->pDevice, pCommands, &depthDesc);

    GfxTextureDesc colorDesc{};
    colorDesc.format = ColorFormat;
    colorDesc.extent = extent;
    colorDesc.usage = GfxTextureUsageStorage | GfxTextureUsageBlitSource;
    pPass->pColorTarget = gfxCreateTexture(pPass->pDevice, pCommands, &colorDesc);

    if ((pPass->pVisibilityTarget == nullptr) || (pPass->pDepthTarget == nullptr) || (pPass->pColorTarget == nullptr))
    {
        platformLogError("Failed to create the mesh pass render targets.");
        destroyTargets(pPass);
        return false;
    }
    pPass->targetExtent = extent;
    return true;
}

static void destroyTargets(MeshPass *pPass)
{
    gfxDestroyTexture(pPass->pVisibilityTarget);
    gfxDestroyTexture(pPass->pDepthTarget);
    gfxDestroyTexture(pPass->pColorTarget);
    pPass->pVisibilityTarget = nullptr;
    pPass->pDepthTarget = nullptr;
    pPass->pColorTarget = nullptr;
    pPass->targetExtent = glm::uvec2(0u);
}

const GfxRenderView *meshPassRender(MeshPass *pPass, GfxCommandBuffer *pCommands, const MeshPassDrawDesc *pDesc)
{
    if ((pPass == nullptr) || (pCommands == nullptr) || (pDesc == nullptr) || (pPass->pColorTarget == nullptr) ||
        (pDesc->frameSlot >= MeshPassFrameSlots) || (pDesc->pInstances == nullptr))
    {
        return nullptr;
    }

    writeFrameConstants(pPass, *pDesc);
    cullClusters(*pPass, pCommands, pDesc->frameSlot);
    gfxWriteTimestamp(pCommands, pDesc->frameSlot, pDesc->firstTimestamp);
    gfxBarrier(pCommands, GfxStageCompute, GfxStageIndirect | GfxStageGeometry | GfxStageCompute);
    drawVisibility(*pPass, pCommands, pDesc->frameSlot, GfxLoadOp::Clear);
    gfxWriteTimestamp(pCommands, pDesc->frameSlot, pDesc->firstTimestamp + 1u);
    gfxBarrier(pCommands, GfxStageRaster, GfxStageCompute);
    shadeVisibility(*pPass, pCommands, pDesc->frameSlot);
    gfxWriteTimestamp(pCommands, pDesc->frameSlot, pDesc->firstTimestamp + 2u);
    gfxBarrier(pCommands, GfxStageCompute, GfxStageBlit | GfxStageHost);
    return pPass->pColorTarget;
}

// The frame heap is write-combined, so it is only written: reading anything back stalls for microseconds.
static void writeFrameConstants(MeshPass *pPass, const MeshPassDrawDesc &desc)
{
    const GfxGpuHeap &frameHeap = pPass->frameHeaps[desc.frameSlot];
    FrameConstants *pConstants = asFrameConstants(frameHeap.pCpu);
    for (u32 i = 0u; i < pPass->instanceCount; i += 1u)
    {
        const MeshPassInstance &instance = desc.pInstances[i];
        pConstants->instances[i] = buildInstance(pPass->pMeshes[instance.meshIndex], instance, desc.cameraPosition);
    }

    GpuClusterDrawArgs drawArgs{};
    drawArgs.groupCountX = GpuClusterGridWidth;
    drawArgs.groupCountZ = 1u;
    pConstants->drawArgs = drawArgs;

    GpuMeshPassParams params{};
    params.instancesBda = frameHeap.gpuAddress + offsetof(FrameConstants, instances);
    params.visibleClustersBda = pPass->visibleClusterHeap.gpuAddress;
    params.drawArgsBda = frameHeap.gpuAddress + offsetof(FrameConstants, drawArgs);
    params.shadingMode = desc.shadingMode;
    params.visibilityTextureIndex = gfxGetSampledIndex(pPass->pVisibilityTarget);
    params.outputTextureIndex = gfxGetStorageIndex(pPass->pColorTarget);
    params.cullTasksBda = pPass->cullTaskHeap.gpuAddress;
    writeViewParams(*pPass, desc, &params);
    pConstants->params = params;
}

static void writeViewParams(const MeshPass &pass, const MeshPassDrawDesc &desc, GpuMeshPassParams *pOutParams)
{
    const glm::mat4 rows = glm::transpose(desc.relativeToClip);
    for (glm::length_t row = 0; row < 4; row += 1)
    {
        pOutParams->relativeToClip[row] = toGpuFloat4(rows[row]);
    }

    // Gribb-Hartmann planes. Reverse-Z puts the near plane at z = w, and there is no far plane.
    const glm::vec4 planes[] = { rows[3] + rows[0], rows[3] - rows[0], rows[3] + rows[1], rows[3] - rows[1],
                                 rows[3] - rows[2] };
    static_assert(ARRAY_COUNT(planes) == ARRAY_COUNT(pOutParams->frustumPlanes), "Frustum plane count mismatch.");
    for (u32 i = 0u; i < ARRAY_COUNT(planes); i += 1u)
    {
        pOutParams->frustumPlanes[i] = toGpuFloat4(planes[i] / glm::length(glm::vec3(planes[i])));
    }

    // Unprojecting (x, y, 1, 1) gives a point on the near plane, whose xyz is the view ray scaled by a constant.
    const glm::dmat4 clipToRelative = glm::inverse(glm::dmat4(desc.relativeToClip));
    const glm::dvec4 rayPerPixelX = clipToRelative[0] * (2.0 / static_cast<f64>(pass.targetExtent.x));
    const glm::dvec4 rayPerPixelY = clipToRelative[1] * (2.0 / static_cast<f64>(pass.targetExtent.y));
    const glm::dvec4 rayAtOrigin = clipToRelative[2] + clipToRelative[3] - clipToRelative[0] - clipToRelative[1];
    pOutParams->pixelToRelative[0] = toGpuFloat4(glm::vec4(rayPerPixelX));
    pOutParams->pixelToRelative[1] = toGpuFloat4(glm::vec4(rayPerPixelY));
    pOutParams->pixelToRelative[2] = toGpuFloat4(glm::vec4(rayAtOrigin));

    pOutParams->viewportWidth = pass.targetExtent.x;
    pOutParams->viewportHeight = pass.targetExtent.y;

    // The view rotation keeps lengths, so the second row still has the length of the projection's y scale. The third
    // row holds only the near plane distance.
    const f32 projectionScaleY = glm::length(glm::vec3(rows[1]));
    const f32 pixelsAtUnitDistance = projectionScaleY * 0.5f * static_cast<f32>(pass.targetExtent.y);
    pOutParams->lodErrorPerDistance = desc.lodErrorPixels / pixelsAtUnitDistance;
    pOutParams->nearPlaneDistance = rows[2].w;
}

static GpuInstanceData buildInstance(const MeshPassMesh &mesh, const MeshPassInstance &instance,
                                     const glm::dvec3 &cameraPosition)
{
    // Subtracting in double precision keeps vertices stable far away from the world origin.
    const glm::vec3 relativePosition = glm::vec3(instance.position - cameraPosition);
    glm::mat4 localToRelative = glm::mat4(instance.rotation * instance.scale);
    localToRelative[3] = glm::vec4(relativePosition, 1.0f);
    const glm::mat4 rows = glm::transpose(localToRelative);

    GpuInstanceData data{};
    for (glm::length_t row = 0; row < 3; row += 1)
    {
        data.localToRelative[row] = toGpuFloat4(rows[row]);
    }
    data.meshBda = mesh.meshDataAddress;
    data.scale = instance.scale;
    data.materialId = instance.materialIndex;
    data.flags = instance.flags;
    return data;
}

static void cullClusters(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot)
{
    gfxBeginLabel(pCommands, "clusterCull");
    gfxBindPso(pCommands, pass.psos.pClusterCull);
    gfxDispatch(pCommands, pass.frameHeaps[frameSlot].gpuAddress + offsetof(FrameConstants, params),
                glm::uvec3(pass.cullTaskCount, 1u, 1u));
    gfxEndLabel(pCommands);
}

// The first culling phase of a frame clears the targets; later phases load them and add to the same image.
static void drawVisibility(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot, GfxLoadOp loadOp)
{
    GfxColorAttachment visibilityAttachment{};
    visibilityAttachment.pRenderView = pass.pVisibilityTarget;
    visibilityAttachment.load = loadOp;
    visibilityAttachment.store = GfxStoreOp::Store;
    visibilityAttachment.clearUint = glm::uvec4(GpuInvalidCluster);

    GfxDepthAttachment depthAttachment{};
    depthAttachment.pRenderView = pass.pDepthTarget;
    depthAttachment.load = loadOp;
    depthAttachment.store = GfxStoreOp::Store;
    depthAttachment.clear = 0.0f;

    GfxRenderingDesc renderingDesc{};
    renderingDesc.pColors = &visibilityAttachment;
    renderingDesc.colorCount = 1u;
    renderingDesc.pDepth = &depthAttachment;

    const GfxGpuHeap &frameHeap = pass.frameHeaps[frameSlot];
    gfxBeginLabel(pCommands, "visibility");
    gfxBeginRendering(pCommands, &renderingDesc);
    gfxBindPso(pCommands, pass.psos.pVisibility);
    gfxDrawMeshTasksIndirect(pCommands, frameHeap.gpuAddress + offsetof(FrameConstants, params), &frameHeap,
                             offsetof(FrameConstants, drawArgs));
    gfxEndRendering(pCommands);
    gfxEndLabel(pCommands);
}

static void shadeVisibility(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot)
{
    const glm::uvec2 tileCount = (pass.targetExtent + (GpuShadeTileSize - 1u)) / GpuShadeTileSize;
    gfxBeginLabel(pCommands, "visibilityShade");
    gfxBindPso(pCommands, pass.psos.pShade);
    gfxDispatch(pCommands, pass.frameHeaps[frameSlot].gpuAddress + offsetof(FrameConstants, params),
                glm::uvec3(tileCount, 1u));
    gfxEndLabel(pCommands);
}

MeshPassCounters meshPassReadCounters(const MeshPass *pPass, u32 frameSlot)
{
    if ((pPass == nullptr) || (frameSlot >= MeshPassFrameSlots) || (pPass->frameHeaps[frameSlot].pCpu == nullptr))
    {
        return MeshPassCounters{};
    }

    const GpuClusterDrawArgs drawArgs = asFrameConstants(pPass->frameHeaps[frameSlot].pCpu)->drawArgs;
    MeshPassCounters counters{};
    counters.clusterCount = drawArgs.clusterCount;
    counters.triangleCount = drawArgs.triangleCount;
    return counters;
}

// Reinterpret file and mapped GPU heap bytes as typed ABI structs.
static const AssetMeshHeader *asMeshHeader(const u8 *pBytes)
{
    return reinterpret_cast<const AssetMeshHeader*>(pBytes);
}

static FrameConstants *asFrameConstants(u8 *pBytes)
{
    return reinterpret_cast<FrameConstants*>(pBytes);
}

static const AssetPakHeader *asPakHeader(const u8 *pBytes)
{
    return reinterpret_cast<const AssetPakHeader*>(pBytes);
}

static const AssetPakMesh *asPakMeshes(const u8 *pBytes)
{
    return reinterpret_cast<const AssetPakMesh*>(pBytes);
}

static const AssetPakMaterial *asPakMaterials(const u8 *pBytes)
{
    return reinterpret_cast<const AssetPakMaterial*>(pBytes);
}

static const AssetPakInstance *asPakInstances(const u8 *pBytes)
{
    return reinterpret_cast<const AssetPakInstance*>(pBytes);
}

static GpuCullTask *asCullTasks(u8 *pBytes)
{
    return reinterpret_cast<GpuCullTask*>(pBytes);
}

static GpuMeshData *asMeshData(u8 *pBytes)
{
    return reinterpret_cast<GpuMeshData*>(pBytes);
}

static GpuFloat4 toGpuFloat4(const glm::vec4 &value)
{
    return GpuFloat4{ value.x, value.y, value.z, value.w };
}
