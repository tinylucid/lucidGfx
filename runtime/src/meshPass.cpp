#include "runtime/src/meshPass.h"
#include "shared/gpuAbi.h"


struct FrameConstants
{
    GpuMeshPassParams params;
    GpuInstanceData instance;
};

static GfxPso *createMeshPso(GfxDevice *pDevice, const GfxShaderStage *pMeshShader,
                             const GfxShaderStage *pFragmentShader, GfxFormat colorFormat);
static bool loadMesh(MeshPass *pPass, const char *pMeshPath);
static bool validateMeshHeader(const AssetMeshHeader &header, u64 fileSizeBytes);
static bool isSectionValid(const AssetBlobHeader &blob, u64 offsetBytes, u64 count, u64 strideBytes);
static bool uploadPayload(MeshPass *pPass, const GfxGpuHeap *pStagingHeap, const AssetBlobHeader &blob);
static const AssetMeshHeader *asMeshHeader(const u8 *pBytes);
static FrameConstants *asFrameConstants(u8 *pBytes);
static GpuFloat4 getMatrixRow(const glm::mat4 &matrix, u32 row);

bool meshPassCreate(GfxDevice *pDevice,
                    const char *pMeshPath,
                    const GfxShaderStage *pMeshShader,
                    const GfxShaderStage *pFragmentShader,
                    GfxFormat colorFormat,
                    MeshPass *pOutPass)
{
    if ((pDevice == nullptr) || (pMeshPath == nullptr) || (pMeshShader == nullptr) || (pFragmentShader == nullptr) ||
        (pOutPass == nullptr))
    {
        return false;
    }

    pOutPass->pDevice = pDevice;
    pOutPass->pPso = createMeshPso(pDevice, pMeshShader, pFragmentShader, colorFormat);
    if ((pOutPass->pPso == nullptr) || !loadMesh(pOutPass, pMeshPath))
    {
        meshPassDestroy(pOutPass);
        return false;
    }

    for (u32 i = 0u; i < MeshPassFrameSlots; i += 1u)
    {
        pOutPass->frameHeaps[i] = gfxCreateGpuHeap(pDevice, sizeof(FrameConstants), GfxMemoryType::CpuVisible);
        if (pOutPass->frameHeaps[i].pCpu == nullptr)
        {
            meshPassDestroy(pOutPass);
            return false;
        }
    }

    return true;
}

static GfxPso *createMeshPso(GfxDevice *pDevice, const GfxShaderStage *pMeshShader,
                             const GfxShaderStage *pFragmentShader, GfxFormat colorFormat)
{
    GfxColorTargetDesc colorTarget{};
    colorTarget.format = colorFormat;
    colorTarget.writeMask = 0x0Fu;

    GfxGraphicsPsoDesc psoDesc{};
    psoDesc.mesh = *pMeshShader;
    psoDesc.fragment = *pFragmentShader;
    psoDesc.pColorTargets = &colorTarget;
    psoDesc.colorTargetCount = 1u;
    psoDesc.depthMode = GfxDepthMode::ReadWrite;
    psoDesc.cullMode = GfxCullMode::Clockwise;
    psoDesc.pushDataSizeBytes = static_cast<u32>(sizeof(u64));
    return gfxCreateGraphicsPso(pDevice, &psoDesc);
}

static bool loadMesh(MeshPass *pPass, const char *pMeshPath)
{
    u64 fileSizeBytes = 0u;
    if ((platformGetFileSize(pMeshPath, &fileSizeBytes) != PlatformResult::Success) ||
        (fileSizeBytes < sizeof(AssetMeshHeader)))
    {
        platformLogError("Cannot read the cooked mesh file.");
        return false;
    }

    // Reading straight into staging memory avoids an extra copy of the whole mesh.
    GfxGpuHeap stagingHeap = gfxCreateGpuHeap(pPass->pDevice, fileSizeBytes, GfxMemoryType::CpuVisible);
    if (stagingHeap.pCpu == nullptr)
    {
        platformLogError("Failed to allocate mesh staging memory.");
        return false;
    }

    u8 *pFileBytes = nullptr;
    u64 readSizeBytes = 0u;
    bool ok = platformReadEntireFile(pMeshPath, stagingHeap.pCpu, stagingHeap.sizeBytes, 1u, &pFileBytes,
                                     &readSizeBytes) == PlatformResult::Success;
    if (ok && (readSizeBytes >= sizeof(AssetMeshHeader)))
    {
        const AssetMeshHeader header = *asMeshHeader(pFileBytes);
        ok = validateMeshHeader(header, readSizeBytes);
        if (!ok)
        {
            platformLogError("Invalid or outdated .meshbin; recook it with meshcook.");
        }
        else if (header.meshletCount > gfxGetDeviceCaps(pPass->pDevice)->maxMeshTaskGroupCount)
        {
            platformLogError("The mesh has more meshlets than one draw supports.");
            ok = false;
        }
        else
        {
            ok = uploadPayload(pPass, &stagingHeap, header.blob);
        }

        if (ok)
        {
            const u64 payloadAddress = pPass->geometryHeap.gpuAddress;
            pPass->verticesAddress = payloadAddress + (header.verticesOffsetBytes - header.blob.payloadOffsetBytes);
            pPass->meshletVerticesAddress = payloadAddress +
                                            (header.meshletVerticesOffsetBytes - header.blob.payloadOffsetBytes);
            pPass->meshletTrianglesAddress = payloadAddress +
                                             (header.meshletTrianglesOffsetBytes - header.blob.payloadOffsetBytes);
            pPass->meshletsAddress = payloadAddress + (header.meshletsOffsetBytes - header.blob.payloadOffsetBytes);
            pPass->meshletCount = header.meshletCount;
            pPass->boundsCenter = glm::vec3(header.boundsCenter[0], header.boundsCenter[1], header.boundsCenter[2]);
            pPass->boundsRadius = header.boundsRadius;
        }
    }
    else
    {
        platformLogError("Failed to read the cooked mesh file.");
        ok = false;
    }

    gfxDestroyGpuHeap(&stagingHeap);
    return ok;
}

// Checks sizes and offsets only; meshcook has already validated every index.
static bool validateMeshHeader(const AssetMeshHeader &header, u64 fileSizeBytes)
{
    return assetValidateBlobHeader(&header.blob, AssetMagicMesh, AssetFormatVersionMesh,
                                   static_cast<u32>(sizeof(AssetMeshHeader)), fileSizeBytes) &&
           (header.meshletCount > 0u) &&
           isSectionValid(header.blob, header.verticesOffsetBytes, header.vertexCount, sizeof(GpuVertex)) &&
           isSectionValid(header.blob, header.meshletVerticesOffsetBytes, header.meshletVertexCount, sizeof(u32)) &&
           isSectionValid(header.blob, header.meshletTrianglesOffsetBytes, header.meshletTriangleCount, sizeof(u32)) &&
           isSectionValid(header.blob, header.meshletsOffsetBytes, header.meshletCount, sizeof(GpuMeshlet));
}

static bool isSectionValid(const AssetBlobHeader &blob, u64 offsetBytes, u64 count, u64 strideBytes)
{
    const u64 payloadEndBytes = blob.payloadOffsetBytes + blob.payloadSizeBytes;
    return ((offsetBytes % AssetGpuAlignmentBytes) == 0u) &&
           (offsetBytes >= blob.payloadOffsetBytes) &&
           (offsetBytes <= payloadEndBytes) &&
           ((count * strideBytes) <= (payloadEndBytes - offsetBytes));
}

static bool uploadPayload(MeshPass *pPass, const GfxGpuHeap *pStagingHeap, const AssetBlobHeader &blob)
{
    pPass->geometryHeap = gfxCreateGpuHeap(pPass->pDevice, blob.payloadSizeBytes, GfxMemoryType::GpuOnly);
    GfxCommandPool *pPool = gfxCreateCommandPool(pPass->pDevice);
    GfxTimelineSemaphore *pTimeline = gfxCreateTimelineSemaphore(pPass->pDevice, 0u);
    GfxCommandBuffer *pCommands = gfxBeginCommands(pPool);

    bool ok = (pPass->geometryHeap.gpuAddress != 0u) && (pTimeline != nullptr) && (pCommands != nullptr);
    if (ok)
    {
        gfxCopyGpuHeap(pCommands, &pPass->geometryHeap, 0u, pStagingHeap, blob.payloadOffsetBytes,
                       blob.payloadSizeBytes);
        gfxEndCommands(pCommands);

        GfxSubmitDesc submitDesc{};
        submitDesc.ppCommands = &pCommands;
        submitDesc.commandCount = 1u;
        submitDesc.completion.pSemaphore = pTimeline;
        submitDesc.completion.value = 1u;
        ok = gfxSubmit(pPass->pDevice, &submitDesc) == GfxResult::Success;
        if (ok)
        {
            gfxWaitTimeline(submitDesc.completion);
        }
    }

    if (!ok)
    {
        platformLogError("Failed to upload the mesh to VRAM.");
    }
    gfxDestroyTimelineSemaphore(pTimeline);
    gfxDestroyCommandPool(pPool);
    return ok;
}

bool meshPassSetShaders(MeshPass *pPass,
                        const GfxShaderStage *pMeshShader,
                        const GfxShaderStage *pFragmentShader,
                        GfxFormat colorFormat)
{
    if ((pPass == nullptr) || (pMeshShader == nullptr) || (pFragmentShader == nullptr))
    {
        return false;
    }

    GfxPso *pNewPso = createMeshPso(pPass->pDevice, pMeshShader, pFragmentShader, colorFormat);
    if (pNewPso == nullptr)
    {
        return false;
    }

    gfxDestroyPso(pPass->pPso);
    pPass->pPso = pNewPso;
    return true;
}

void meshPassDestroy(MeshPass *pPass)
{
    if (pPass == nullptr)
    {
        return;
    }

    for (u32 i = 0u; i < MeshPassFrameSlots; i += 1u)
    {
        gfxDestroyGpuHeap(&pPass->frameHeaps[i]);
    }
    gfxDestroyGpuHeap(&pPass->geometryHeap);
    gfxDestroyPso(pPass->pPso);
    pPass->pPso = nullptr;
    pPass->pDevice = nullptr;
    pPass->meshletCount = 0u;
}

void meshPassDraw(MeshPass *pPass, GfxCommandBuffer *pCommands, const MeshPassDrawDesc *pDesc)
{
    if ((pPass == nullptr) || (pCommands == nullptr) || (pDesc == nullptr) || (pPass->pPso == nullptr) ||
        (pDesc->frameSlot >= MeshPassFrameSlots))
    {
        return;
    }

    const GfxGpuHeap *pFrameHeap = &pPass->frameHeaps[pDesc->frameSlot];

    FrameConstants constants{};
    constants.params.verticesBda = pPass->verticesAddress;
    constants.params.meshletVerticesBda = pPass->meshletVerticesAddress;
    constants.params.meshletTrianglesBda = pPass->meshletTrianglesAddress;
    constants.params.meshletsBda = pPass->meshletsAddress;
    constants.params.instancesBda = pFrameHeap->gpuAddress + offsetof(FrameConstants, instance);
    for (u32 row = 0u; row < 4u; row += 1u)
    {
        constants.params.relativeToClip[row] = getMatrixRow(pDesc->relativeToClip, row);
    }

    // Subtracting in double precision keeps vertices stable far away from the world origin.
    const glm::vec3 relativePosition = glm::vec3(pDesc->instancePosition - pDesc->cameraPosition);
    glm::mat4 localToRelative = glm::mat4(pDesc->instanceRotation);
    localToRelative[3] = glm::vec4(relativePosition, 1.0f);
    for (u32 row = 0u; row < 3u; row += 1u)
    {
        constants.instance.localToRelative[row] = getMatrixRow(localToRelative, row);
    }

    *asFrameConstants(pFrameHeap->pCpu) = constants;

    gfxBindPso(pCommands, pPass->pPso);
    gfxDrawMeshTasks(pCommands, pFrameHeap->gpuAddress, pPass->meshletCount);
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

static GpuFloat4 getMatrixRow(const glm::mat4 &matrix, u32 row)
{
    const glm::length_t rowIndex = static_cast<glm::length_t>(row);
    return GpuFloat4{ matrix[0][rowIndex], matrix[1][rowIndex], matrix[2][rowIndex], matrix[3][rowIndex] };
}
