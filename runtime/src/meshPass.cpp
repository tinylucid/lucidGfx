#include "runtime/src/meshPass.h"
#include "shared/gpuAbi.h"

#include <glm/common.hpp>
#include <glm/exponential.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/round.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/matrix.hpp>
#include <glm/trigonometric.hpp>


static constexpr GfxFormat VisibilityFormat = GfxFormat::R32Uint;
static constexpr GfxFormat ColorFormat = GfxFormat::Rgba16Float;
static constexpr GfxFormat PyramidFormat = GfxFormat::R32Float;
static constexpr f32 ExposedIlluminance = 10.0f; // What the brightest light is exposed to, for the tone curve.
static constexpr f32 ArtificialIlluminance = 50.0f; // Lux. The exposure does not adapt to anything darker.
static constexpr f32 LightSliceDepthRatio = 400.0f; // Between the far ends of the last and the first light slice.
static constexpr u32 MaxPyramidViewSize = GpuPyramidTileSize * GpuPyramidMaxTilesPerAxis;

// A hazy day, for meshes without a scene.
static constexpr glm::vec3 DefaultSunDirection{ 0.398f, 0.597f, 0.697f };
static constexpr glm::vec3 DefaultSunIlluminance{ 7200.0f, 6750.0f, 6075.0f };

static_assert(MeshPassFrameSlots <= SunShadowFrameSlots, "SunShadowFrameSlots must cover MeshPassFrameSlots.");
static_assert(MeshPassFrameSlots <= ShadowProbeFrameSlots, "ShadowProbeFrameSlots must cover MeshPassFrameSlots.");
static_assert(MeshPassFrameSlots <= AmbientOcclusionFrameSlots,
              "AmbientOcclusionFrameSlots must cover MeshPassFrameSlots.");
static_assert(GpuSamplerMaterial == static_cast<u32>(GfxSampler::AnisotropicRepeat), "Sampler index mismatch.");
static_assert(MeshPassMaxVisibleClusters <= GpuVisibilityMaxClusters, "Cluster indices must fit the texel.");
static_assert(GpuPyramidMaxMips <= GfxMaxTextureMips, "The depth pyramid needs more mips than textures can have.");

static constexpr f32 UnlimitedOcclusionRadius = 1.0e30f;
static constexpr f32 MinSunFadeSine = 1.0e-5f; // Keeps the shader from dividing by 0 without a fade.

// Written by the host once per frame. cullingState is the initial state, which the final one replaces for readback.
struct FrameConstants
{
    GpuMeshPassParams params[GpuCullDrawCount];
    GpuDepthPyramidParams pyramidParams;
    GpuCullingState cullingState;
    GpuEdgePixelState edgePixelState;
    GpuLight lights[MeshPassMaxLights];
    GpuInstanceData instances[MeshPassMaxInstances];
};

static bool createPsos(GfxDevice *pDevice, const MeshPassShaders &shaders, MeshPassPsos *pOutPsos);
static void destroyPsos(MeshPassPsos *pPsos);
static bool readFile(GfxDevice *pDevice, const char *pPath, GfxGpuHeap *pOutStagingHeap, u64 *pOutSizeBytes);
static bool validatePakHeader(const AssetPakHeader &header, u64 fileSizeBytes);
static bool addPakMeshes(MeshPass *pPass, const u8 *pFileBytes, const AssetPakHeader &header);
static bool readPakInstances(const MeshPass &pass, const u8 *pFileBytes, const AssetPakHeader &header,
                             u32 firstMesh, MeshPassInstance *pOutInstances);
static bool readPakLights(MeshPass *pPass, const u8 *pFileBytes, const AssetPakHeader &header);
static void writePakMaterials(MeshPass *pPass, const AssetPakMaterial *pMaterials, u32 materialCount);
static GpuMaterial makeDefaultMaterial();
static u32 getTextureIndex(const TexturePak &textures, u32 texture);
static u32 chooseCullBin(const TexturePak &textures, const AssetPakMaterial &material);
static void addMesh(MeshPass *pPass, const AssetMeshHeader &header, u64 blobAddress);
static bool validateMeshHeader(const AssetMeshHeader &header, u64 fileSizeBytes);
static bool isSectionValid(const AssetBlobHeader &blob, u64 offsetBytes, u64 count, u64 strideBytes);
static bool uploadGeometry(MeshPass *pPass, const GfxGpuHeap *pStagingHeap, u64 offsetBytes, u64 sizeBytes);
static void destroyTargets(MeshPass *pPass);
static bool createDepthPyramid(MeshPass *pPass, GfxCommandBuffer *pCommands, glm::uvec2 extent);
static bool createLightMasks(MeshPass *pPass, glm::uvec2 extent);
static u32 getSampleCount(const AntiAliasingSettings &settings);
static bool createEdgePixelList(MeshPass *pPass, glm::uvec2 extent, u32 sampleCount);
static u32 getLightClusterCount(glm::uvec2 extent);
static bool hasSunlight(const MeshPass &pass, const MeshPassDrawDesc &desc);
static u64 updateSunShadow(MeshPass *pPass, GfxCommandBuffer *pCommands, const MeshPassDrawDesc &desc, u32 frameSlot);
static void writeFrameConstants(MeshPass *pPass, const MeshPassDrawDesc &desc, u32 frameSlot, bool usesPyramid,
                                bool hasShadows, u64 sunShadowAddress, bool hasAmbientOcclusion);
static void writePyramidParams(const MeshPass &pass, const GfxGpuHeap &frameHeap, FrameConstants *pConstants);
static GpuCullingState makeInitialCullingState(const MeshPass &pass);
static GpuOcclusionView makeOcclusionView(const glm::mat4 &relativeToClip);
static void writeViewParams(const MeshPass &pass, const MeshPassDrawDesc &desc, GpuMeshPassParams *pOutParams);
static void writeLightParams(const MeshPass &pass, const MeshPassDrawDesc &desc, const GfxGpuHeap &frameHeap,
                             FrameConstants *pConstants, GpuMeshPassParams *pOutParams);
static GpuLight buildLight(const AssetPakLight &light, const glm::dvec3 &cameraPosition);
static GpuInstanceData buildInstance(const MeshPassMesh &mesh, const MeshPassInstance &instance,
                                     const glm::dvec3 &cameraPosition);
static void cullClusters(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot);
static void retestClusters(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot);
static void drawVisibility(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot, u32 phase);
static void buildDepthPyramid(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot);
static void cullLights(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot);
static void drawTransparent(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot);
static void drawBin(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot, u32 phase, u32 bin);
static u64 getParamsAddress(const MeshPass &pass, u32 frameSlot, u32 drawIndex);
static void shadeVisibility(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot);
static const AssetMeshHeader *asMeshHeader(const u8 *pBytes);
static FrameConstants *asFrameConstants(u8 *pBytes);
static const AssetPakHeader *asPakHeader(const u8 *pBytes);
static const AssetPakMesh *asPakMeshes(const u8 *pBytes);
static const AssetPakMaterial *asPakMaterials(const u8 *pBytes);
static const AssetPakInstance *asPakInstances(const u8 *pBytes);
static const AssetPakLight *asPakLights(const u8 *pBytes);
static GpuMeshData *asMeshData(u8 *pBytes);
static GpuCullTask *asCullTasks(u8 *pBytes);
static GpuMaterial *asMaterials(u8 *pBytes);
static GpuFloat4 toGpuFloat4(const glm::vec4 &value);

bool meshPassCreate(GfxDevice *pDevice, Arena *pArena, const MeshPassShaders *pShaders, MeshPass *pOutPass)
{
    if ((pDevice == nullptr) || (pArena == nullptr) || (pShaders == nullptr) || (pOutPass == nullptr))
    {
        return false;
    }

    pOutPass->pDevice = pDevice;
    bool ok = createPsos(pDevice, *pShaders, &pOutPass->psos) &&
              shadowPassCreate(pDevice, &pShaders->shadow, &pOutPass->shadows) &&
              sunShadowCreate(pDevice, &pShaders->sunShadow, &pOutPass->sunShadow) &&
              shadowProbeCreate(pDevice, &pShaders->shadowProbe, &pOutPass->shadowProbe) &&
              ambientOcclusionCreate(pDevice, &pShaders->ambientOcclusion, &pOutPass->ambientOcclusion);

    pOutPass->pMeshes = static_cast<MeshPassMesh*>(arenaAlloc(pArena, sizeof(MeshPassMesh) * MeshPassMaxMeshes,
                                                              alignof(MeshPassMesh)));
    pOutPass->pLights = static_cast<AssetPakLight*>(arenaAlloc(pArena, sizeof(AssetPakLight) * MeshPassMaxLights,
                                                               alignof(AssetPakLight)));
    pOutPass->sunDirection = DefaultSunDirection;
    pOutPass->sunIlluminance = DefaultSunIlluminance;
    ok = ok && (pOutPass->pMeshes != nullptr) && (pOutPass->pLights != nullptr);

    pOutPass->meshDataHeap = gfxCreateGpuHeap(pDevice, sizeof(GpuMeshData) * MeshPassMaxMeshes,
                                              GfxMemoryType::CpuVisible);
    pOutPass->visibleClusterHeap = gfxCreateGpuHeap(pDevice, sizeof(GpuVisibleCluster) * MeshPassMaxVisibleClusters,
                                                    GfxMemoryType::GpuOnly);
    pOutPass->cullTaskHeap = gfxCreateGpuHeap(pDevice, sizeof(GpuCullTask) * MeshPassMaxCullTasks,
                                              GfxMemoryType::CpuVisible);
    pOutPass->materialHeap = gfxCreateGpuHeap(pDevice, sizeof(GpuMaterial) * MeshPassMaxMaterials,
                                              GfxMemoryType::CpuVisible);
    pOutPass->retestClusterHeap = gfxCreateGpuHeap(pDevice, sizeof(GpuRetestCluster) * MeshPassMaxVisibleClusters,
                                                   GfxMemoryType::GpuOnly);
    pOutPass->cullingStateHeap = gfxCreateGpuHeap(pDevice, sizeof(GpuCullingState), GfxMemoryType::GpuOnly);
    pOutPass->pyramidTileHeap = gfxCreateGpuHeap(
        pDevice, sizeof(u32) * GpuPyramidMaxTilesPerAxis * GpuPyramidMaxTilesPerAxis, GfxMemoryType::GpuOnly);
    ok = ok && (pOutPass->materialHeap.pCpu != nullptr) && (pOutPass->meshDataHeap.pCpu != nullptr) &&
         (pOutPass->visibleClusterHeap.gpuAddress != 0u) &&
         (pOutPass->cullTaskHeap.pCpu != nullptr) && (pOutPass->retestClusterHeap.gpuAddress != 0u) &&
         (pOutPass->cullingStateHeap.gpuAddress != 0u) && (pOutPass->pyramidTileHeap.gpuAddress != 0u);
    for (u32 i = 0u; i < MeshPassFrameSlots; i += 1u)
    {
        pOutPass->frameHeaps[i] = gfxCreateGpuHeap(pDevice, sizeof(FrameConstants), GfxMemoryType::CpuVisible);
        ok = ok && (pOutPass->frameHeaps[i].pCpu != nullptr);
    }

    if (!ok)
    {
        meshPassDestroy(pOutPass);
        return false;
    }
    asMaterials(pOutPass->materialHeap.pCpu)[0] = makeDefaultMaterial();
    return true;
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
    psos.pClusterRetest = gfxCreateComputePso(pDevice, &shaders.clusterRetest);
    psos.pDepthPyramid = gfxCreateComputePso(pDevice, &shaders.depthPyramid);
    psos.pVisibility = gfxCreateGraphicsPso(pDevice, &visibilityDesc);
    psos.pShade = gfxCreateComputePso(pDevice, &shaders.visibilityShade);
    psos.pLightCull = gfxCreateComputePso(pDevice, &shaders.lightCull);

    GfxGraphicsPsoDesc maskedDesc = visibilityDesc;
    maskedDesc.mesh = shaders.maskedMesh;
    maskedDesc.fragment = shaders.maskedFragment;
    psos.pMasked = gfxCreateGraphicsPso(pDevice, &maskedDesc);

    GfxColorTargetDesc blendedTarget{};
    blendedTarget.format = ColorFormat;
    blendedTarget.writeMask = 0x0Fu;
    blendedTarget.alphaBlend = true;
    GfxGraphicsPsoDesc transparentDesc = visibilityDesc;
    transparentDesc.fragment = shaders.transparentFragment;
    transparentDesc.pColorTargets = &blendedTarget;
    transparentDesc.depthMode = GfxDepthMode::ReadOnly;
    psos.pTransparent = gfxCreateGraphicsPso(pDevice, &transparentDesc);

    GfxGraphicsPsoDesc msaaMaskedDesc = maskedDesc;
    msaaMaskedDesc.fragment = shaders.msaaMaskedFragment;
    GfxGraphicsPsoDesc msaaTransparentDesc = transparentDesc;
    msaaTransparentDesc.fragment = shaders.msaaTransparentFragment;
    msaaTransparentDesc.depthMode = GfxDepthMode::Disabled; // The shader tests the depth.
    psos.pMsaaDepthPyramid = gfxCreateComputePso(pDevice, &shaders.msaaDepthPyramid);
    psos.pMsaaMasked = gfxCreateGraphicsPso(pDevice, &msaaMaskedDesc);
    psos.pMsaaShade = gfxCreateComputePso(pDevice, &shaders.msaaShade);
    psos.pMsaaShadeEdges = gfxCreateComputePso(pDevice, &shaders.msaaShadeEdges);
    psos.pMsaaTransparent = gfxCreateGraphicsPso(pDevice, &msaaTransparentDesc);
    if ((psos.pClusterCull == nullptr) || (psos.pClusterRetest == nullptr) || (psos.pDepthPyramid == nullptr) ||
        (psos.pVisibility == nullptr) || (psos.pMasked == nullptr) || (psos.pShade == nullptr) ||
        (psos.pTransparent == nullptr) || (psos.pLightCull == nullptr) || (psos.pMsaaDepthPyramid == nullptr) ||
        (psos.pMsaaMasked == nullptr) || (psos.pMsaaShade == nullptr) || (psos.pMsaaShadeEdges == nullptr) ||
        (psos.pMsaaTransparent == nullptr))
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
    gfxDestroyPso(pPsos->pClusterRetest);
    gfxDestroyPso(pPsos->pDepthPyramid);
    gfxDestroyPso(pPsos->pVisibility);
    gfxDestroyPso(pPsos->pMasked);
    gfxDestroyPso(pPsos->pShade);
    gfxDestroyPso(pPsos->pTransparent);
    gfxDestroyPso(pPsos->pLightCull);
    gfxDestroyPso(pPsos->pMsaaDepthPyramid);
    gfxDestroyPso(pPsos->pMsaaMasked);
    gfxDestroyPso(pPsos->pMsaaShade);
    gfxDestroyPso(pPsos->pMsaaShadeEdges);
    gfxDestroyPso(pPsos->pMsaaTransparent);
    *pPsos = MeshPassPsos{};
}

void meshPassDestroy(MeshPass *pPass)
{
    if (pPass == nullptr)
    {
        return;
    }

    destroyTargets(pPass);
    shadowPassDestroy(&pPass->shadows);
    sunShadowDestroy(&pPass->sunShadow);
    shadowProbeDestroy(&pPass->shadowProbe);
    ambientOcclusionDestroy(&pPass->ambientOcclusion);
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
    gfxDestroyGpuHeap(&pPass->pyramidTileHeap);
    gfxDestroyGpuHeap(&pPass->cullingStateHeap);
    gfxDestroyGpuHeap(&pPass->retestClusterHeap);
    gfxDestroyGpuHeap(&pPass->visibleClusterHeap);
    texturePakDestroy(&pPass->textures);
    gfxDestroyGpuHeap(&pPass->materialHeap);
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

bool meshPassAddScene(MeshPass *pPass, Arena *pArena, const char *pPakPath, const char *pTexturePakPath,
                      MeshPassInstance *pOutInstances, u32 *pOutInstanceCount, MeshPassScene *pOutScene)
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
         addPakMeshes(pPass, pFileBytes, header);
    if (ok)
    {
        // The scene is still usable without textures.
        if ((header.textureCount > 0u) &&
            !texturePakLoad(pPass->pDevice, pArena, pTexturePakPath, header.textureCount, &pPass->textures))
        {
            platformLogError("Drawing the scene without textures.");
        }
        writePakMaterials(pPass, asPakMaterials(pFileBytes + header.materialsOffsetBytes), header.materialCount);
        ok = readPakInstances(*pPass, pFileBytes, header, firstMesh, pOutInstances) &&
             readPakLights(pPass, pFileBytes, header);
    }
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
    pPass->sceneCenter = pOutScene->boundsCenter;
    pPass->sceneRadius = header.boundsRadius;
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
           (header.materialCount > 0u) && (header.materialCount <= MeshPassMaxMaterials) &&
           isSectionValid(header.blob, header.meshesOffsetBytes, header.meshCount, sizeof(AssetPakMesh)) &&
           isSectionValid(header.blob, header.materialsOffsetBytes, header.materialCount,
                          sizeof(AssetPakMaterial)) &&
           isSectionValid(header.blob, header.instancesOffsetBytes, header.instanceCount,
                          sizeof(AssetPakInstance)) &&
           (header.lightCount <= MeshPassMaxLights) &&
           isSectionValid(header.blob, header.lightsOffsetBytes, header.lightCount, sizeof(AssetPakLight)) &&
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

        const AssetPakMaterial material = pMaterials[source.materialIndex];
        const bool isDoubleSided = (material.flags & AssetMaterialFlagDoubleSided) != 0u;
        // Bulbs would enclose the light they stand for.
        const bool isEmissive = (material.emissive[0] > 0.0f) || (material.emissive[1] > 0.0f) ||
                                (material.emissive[2] > 0.0f);
        MeshPassInstance instance{};
        instance.position = glm::dvec3(source.position[0], source.position[1], source.position[2]);
        instance.rotation = glm::mat3_cast(glm::quat(source.rotation[3], source.rotation[0], source.rotation[1],
                                                     source.rotation[2]));
        instance.scale = source.scale;
        instance.meshIndex = firstMesh + source.meshIndex;
        instance.materialIndex = source.materialIndex;
        instance.flags = isDoubleSided ? GpuInstanceFlagDoubleSided : 0u;
        instance.flags |= isEmissive ? GpuInstanceFlagNoShadow : 0u;
        instance.cullBin = chooseCullBin(pass.textures, material);
        pOutInstances[i] = instance;
    }
    return true;
}

static bool readPakLights(MeshPass *pPass, const u8 *pFileBytes, const AssetPakHeader &header)
{
    const AssetPakLight *pSources = asPakLights(pFileBytes + header.lightsOffsetBytes);
    for (u32 i = 0u; i < header.lightCount; i += 1u)
    {
        const AssetPakLight source = pSources[i];
        if (!(source.range > 0.0f))
        {
            return false;
        }
        pPass->pLights[i] = source;
    }
    pPass->lightCount = header.lightCount;

    // Scenes without any light keep the default sun.
    if ((header.hasSun != 0u) || (header.lightCount > 0u))
    {
        pPass->sunDirection = -glm::vec3(header.sunDirection[0], header.sunDirection[1], header.sunDirection[2]);
        pPass->sunIlluminance = glm::vec3(header.sunIlluminance[0], header.sunIlluminance[1],
                                          header.sunIlluminance[2]);
    }
    return true;
}

static void writePakMaterials(MeshPass *pPass, const AssetPakMaterial *pMaterials, u32 materialCount)
{
    GpuMaterial *pOutMaterials = asMaterials(pPass->materialHeap.pCpu);
    for (u32 i = 0u; i < materialCount; i += 1u)
    {
        const AssetPakMaterial source = pMaterials[i];
        GpuMaterial material{};
        material.diffuseAndAlpha = GpuFloat4{ source.diffuse[0], source.diffuse[1], source.diffuse[2], source.alpha };
        material.specularAndGlossiness = GpuFloat4{ source.specular[0], source.specular[1], source.specular[2],
                                                    source.glossiness };
        material.emissiveR = source.emissive[0];
        material.emissiveG = source.emissive[1];
        material.emissiveB = source.emissive[2];
        material.alphaCutoff = source.alphaCutoff;
        material.transmission = source.transmission;
        material.diffuseTextureIndex = getTextureIndex(pPass->textures, source.diffuseTexture);
        material.specularTextureIndex = getTextureIndex(pPass->textures, source.specularTexture);
        material.normalTextureIndex = getTextureIndex(pPass->textures, source.normalTexture);
        material.emissiveTextureIndex = getTextureIndex(pPass->textures, source.emissiveTexture);
        pOutMaterials[i] = material;
    }
}

// Neutral grey for single meshes, which have no materials.
static GpuMaterial makeDefaultMaterial()
{
    GpuMaterial material{};
    material.diffuseAndAlpha = GpuFloat4{ 0.5f, 0.5f, 0.5f, 1.0f };
    material.specularAndGlossiness = GpuFloat4{ 0.04f, 0.04f, 0.04f, 0.4f };
    material.diffuseTextureIndex = GpuInvalidTexture;
    material.specularTextureIndex = GpuInvalidTexture;
    material.normalTextureIndex = GpuInvalidTexture;
    material.emissiveTextureIndex = GpuInvalidTexture;
    return material;
}

// Also invalid if the textures have not been loaded.
static u32 getTextureIndex(const TexturePak &textures, u32 texture)
{
    return (texture < textures.textureCount) ? gfxGetSampledIndex(textures.ppTextures[texture]) : GpuInvalidTexture;
}

static u32 chooseCullBin(const TexturePak &textures, const AssetPakMaterial &material)
{
    if (((material.flags & AssetMaterialFlagAlphaBlend) != 0u) || (material.transmission > 0.0f))
    {
        return GpuCullBinTransparent;
    }

    const bool isMasked = ((material.flags & AssetMaterialFlagAlphaMask) != 0u) &&
                          (material.diffuseTexture < textures.textureCount);
    return isMasked ? GpuCullBinMasked : GpuCullBinOpaque;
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
    u32 binClusterCounts[GpuCullBinCount]{};
    u32 taskCount = 0u;
    for (u32 i = 0u; i < instanceCount; i += 1u)
    {
        if ((pInstances[i].meshIndex >= pPass->meshCount) || (pInstances[i].cullBin >= GpuCullBinCount))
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
        binClusterCounts[pInstances[i].cullBin] += mesh.meshletCount;
        totals.sourceTriangleCount += mesh.sourceTriangleCount;
        totals.lodLevelCount = glm::max(totals.lodLevelCount, mesh.lodLevelCount);
    }

    u32 firstCluster = 0u;
    for (u32 i = 0u; i < GpuCullBinCount; i += 1u)
    {
        pPass->firstClusters[i] = firstCluster;
        pPass->hasClusters[i] = binClusterCounts[i] > 0u;
        firstCluster += binClusterCounts[i];
    }

    pPass->pyramidView.isValid = false;
    pPass->totals = totals;
    pPass->instanceCount = instanceCount;
    pPass->cullTaskCount = taskCount;

    ShadowPassSceneDesc shadowDesc{};
    shadowDesc.lightCount = pPass->lightCount;
    shadowDesc.cullTaskCount = taskCount;
    shadowDesc.binClusterCounts[GpuCullBinOpaque] = binClusterCounts[GpuCullBinOpaque];
    shadowDesc.binClusterCounts[GpuCullBinMasked] = binClusterCounts[GpuCullBinMasked];

    SunShadowSceneDesc sunDesc{};
    sunDesc.boundsCenter = pPass->sceneCenter;
    sunDesc.boundsRadius = static_cast<f64>(pPass->sceneRadius);
    sunDesc.cullTaskCount = taskCount;
    sunDesc.binClusterCounts[GpuCullBinOpaque] = binClusterCounts[GpuCullBinOpaque];
    sunDesc.binClusterCounts[GpuCullBinMasked] = binClusterCounts[GpuCullBinMasked];
    if (!shadowPassSetScene(&pPass->shadows, &shadowDesc) ||
        !sunShadowSetScene(&pPass->sunShadow, (pPass->sceneRadius > 0.0f) ? &sunDesc : nullptr))
    {
        platformLogError("Not enough memory for shadows.");
    }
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
    if (!shadowPassSetShaders(&pPass->shadows, &pShaders->shadow) ||
        !sunShadowSetShaders(&pPass->sunShadow, &pShaders->sunShadow) ||
        !shadowProbeSetShader(&pPass->shadowProbe, &pShaders->shadowProbe) ||
        !ambientOcclusionSetShaders(&pPass->ambientOcclusion, &pShaders->ambientOcclusion))
    {
        destroyPsos(&newPsos);
        return false;
    }

    destroyPsos(&pPass->psos);
    pPass->psos = newPsos;
    return true;
}

bool meshPassHasTargets(const MeshPass *pPass, glm::uvec2 extent, const AntiAliasingSettings *pAntiAliasing)
{
    return (pPass != nullptr) && (pAntiAliasing != nullptr) && (pPass->targetExtent == extent) &&
           (pPass->sampleCount == getSampleCount(*pAntiAliasing));
}

static u32 getSampleCount(const AntiAliasingSettings &settings)
{
    return (settings.mode == AntiAliasingMode::Msaa) ? settings.msaaSampleCount : 1u;
}

bool meshPassResize(MeshPass *pPass, GfxCommandBuffer *pCommands, glm::uvec2 extent,
                    const AntiAliasingSettings *pAntiAliasing)
{
    if ((pPass == nullptr) || (pCommands == nullptr) || (pAntiAliasing == nullptr))
    {
        return false;
    }

    destroyTargets(pPass);
    const u32 sampleCount = getSampleCount(*pAntiAliasing);
    ASSERT(sampleCount <= GpuMaxSampleCount);

    GfxTextureDesc visibilityDesc{};
    visibilityDesc.format = VisibilityFormat;
    visibilityDesc.extent = extent;
    visibilityDesc.sampleCount = sampleCount;
    visibilityDesc.usage = GfxTextureUsageColorTarget | GfxTextureUsageSampled;
    pPass->pVisibilityTarget = gfxCreateTexture(pPass->pDevice, pCommands, &visibilityDesc);

    // Sampled to build the depth pyramid from it.
    GfxTextureDesc depthDesc{};
    depthDesc.format = GfxFormat::D32Float;
    depthDesc.extent = extent;
    depthDesc.sampleCount = sampleCount;
    depthDesc.usage = GfxTextureUsageDepthTarget | GfxTextureUsageSampled;
    pPass->pDepthTarget = gfxCreateTexture(pPass->pDevice, pCommands, &depthDesc);

    GfxTextureDesc colorDesc{};
    colorDesc.format = ColorFormat;
    colorDesc.extent = extent;
    colorDesc.usage = GfxTextureUsageColorTarget | GfxTextureUsageStorage | GfxTextureUsageBlitSource;
    pPass->pColorTarget = gfxCreateTexture(pPass->pDevice, pCommands, &colorDesc);

    if ((pPass->pVisibilityTarget == nullptr) || (pPass->pDepthTarget == nullptr) ||
        (pPass->pColorTarget == nullptr) || !createDepthPyramid(pPass, pCommands, extent) ||
        !createLightMasks(pPass, extent) || !createEdgePixelList(pPass, extent, sampleCount) ||
        !ambientOcclusionResize(&pPass->ambientOcclusion, pCommands, extent))
    {
        platformLogError("Failed to create the mesh pass render targets.");
        destroyTargets(pPass);
        return false;
    }
    pPass->targetExtent = extent;
    pPass->sampleCount = sampleCount;
    return true;
}

// Has room for all pixels, so that appending needs no check.
static bool createEdgePixelList(MeshPass *pPass, glm::uvec2 extent, u32 sampleCount)
{
    if (sampleCount == 1u)
    {
        return true;
    }

    const u64 listSizeBytes = static_cast<u64>(extent.x) * extent.y * sizeof(u32);
    pPass->edgePixelHeap = gfxCreateGpuHeap(pPass->pDevice, sizeof(GpuEdgePixelState) + listSizeBytes,
                                            GfxMemoryType::GpuOnly);
    return pPass->edgePixelHeap.gpuAddress != 0u;
}

// Every texel covers exactly 2x2 texels of the mip below, because rounding up to powers of two leaves no remainder.
static bool createDepthPyramid(MeshPass *pPass, GfxCommandBuffer *pCommands, glm::uvec2 extent)
{
    if ((extent.x > MaxPyramidViewSize) || (extent.y > MaxPyramidViewSize))
    {
        platformLogInfo("The window is too large for occlusion culling.");
        return true;
    }

    const u32 firstTexelSize = 1u << GpuPyramidFirstShift;
    const glm::uvec2 pyramidExtent = glm::ceilPowerOfTwo((extent + (firstTexelSize - 1u)) / firstTexelSize);
    u32 mipCount = 1u;
    while ((glm::max(pyramidExtent.x, pyramidExtent.y) >> mipCount) > 0u)
    {
        mipCount += 1u;
    }

    GfxTextureDesc pyramidDesc{};
    pyramidDesc.format = PyramidFormat;
    pyramidDesc.extent = pyramidExtent;
    pyramidDesc.mipCount = mipCount;
    pyramidDesc.usage = GfxTextureUsageSampled | GfxTextureUsageStorage;
    pPass->pDepthPyramid = gfxCreateTexture(pPass->pDevice, pCommands, &pyramidDesc);
    pPass->pyramidMipCount = mipCount;
    return pPass->pDepthPyramid != nullptr;
}

static bool createLightMasks(MeshPass *pPass, glm::uvec2 extent)
{
    if (pPass->lightCount == 0u)
    {
        return true;
    }

    const u64 wordCount = (pPass->lightCount + 31u) / 32u;
    pPass->lightMaskHeap = gfxCreateGpuHeap(pPass->pDevice, getLightClusterCount(extent) * wordCount * sizeof(u32),
                                            GfxMemoryType::GpuOnly);
    return pPass->lightMaskHeap.gpuAddress != 0u;
}

static u32 getLightClusterCount(glm::uvec2 extent)
{
    const glm::uvec2 tileCount = (extent + (GpuLightTileSize - 1u)) / GpuLightTileSize;
    return tileCount.x * tileCount.y * GpuLightSliceCount;
}

static void destroyTargets(MeshPass *pPass)
{
    ambientOcclusionDestroyTargets(&pPass->ambientOcclusion);
    gfxDestroyGpuHeap(&pPass->lightMaskHeap);
    gfxDestroyGpuHeap(&pPass->edgePixelHeap);
    gfxDestroyTexture(pPass->pDepthPyramid);
    pPass->pDepthPyramid = nullptr;
    pPass->pyramidMipCount = 0u;
    pPass->hasPyramid = false;
    pPass->pyramidView.isValid = false;
    gfxDestroyTexture(pPass->pVisibilityTarget);
    gfxDestroyTexture(pPass->pDepthTarget);
    gfxDestroyTexture(pPass->pColorTarget);
    pPass->pVisibilityTarget = nullptr;
    pPass->pDepthTarget = nullptr;
    pPass->pColorTarget = nullptr;
    pPass->targetExtent = glm::uvec2(0u);
}

const GfxRenderView *meshPassRender(MeshPass *pPass, FramePassRecorder *pRecorder, const MeshPassDrawDesc *pDesc)
{
    if ((pPass == nullptr) || (pRecorder == nullptr) || (pDesc == nullptr) || (pPass->pColorTarget == nullptr) ||
        (pRecorder->frameSlot >= MeshPassFrameSlots) || (pDesc->pInstances == nullptr))
    {
        return nullptr;
    }

    // While culling is frozen, the lists and draw arguments of the last frame stay in VRAM and are drawn again.
    const bool isFrozen = pDesc->isCullingFrozen;
    const bool usesPyramid = pDesc->isOcclusionEnabled && !isFrozen && (pPass->pDepthPyramid != nullptr);
    const u32 slot = pRecorder->frameSlot;
    const u64 stateOffset = offsetof(FrameConstants, cullingState);
    GfxCommandBuffer *pCommands = pRecorder->pCommands;
    const bool hasShadows = pDesc->areLampShadowsEnabled && shadowPassPrepare(&pPass->shadows, pCommands);
    const u64 sunShadowAddress = updateSunShadow(pPass, pCommands, *pDesc, slot);
    // It only dims the sky. The view shows it even at night.
    const bool hasAmbientOcclusion = pDesc->ambientOcclusion.isEnabled &&
                                     (hasSunlight(*pPass, *pDesc) ||
                                      (pDesc->shadingMode == GpuShadingModeAmbientOcclusion));
    writeFrameConstants(pPass, *pDesc, slot, usesPyramid, hasShadows, sunShadowAddress, hasAmbientOcclusion);

    if (!isFrozen)
    {
        framePassBegin(pRecorder, FramePass::CullFirst);
        gfxCopyGpuHeap(pCommands, &pPass->cullingStateHeap, 0u, &pPass->frameHeaps[slot], stateOffset,
                       sizeof(GpuCullingState));
        cullClusters(*pPass, pCommands, slot);
        framePassEnd(pRecorder);
    }

    framePassBegin(pRecorder, FramePass::DrawFirst);
    gfxBarrier(pCommands, GfxStageCompute, GfxStageIndirect | GfxStageGeometry | GfxStageFragment);
    drawVisibility(*pPass, pCommands, slot, 0u);
    framePassEnd(pRecorder);

    if (usesPyramid)
    {
        // Also waits for the first culling pass, which reads the pyramid that is overwritten here.
        framePassBegin(pRecorder, FramePass::DepthPyramid);
        gfxBarrier(pCommands, GfxStageCompute | GfxStageRaster, GfxStageCompute);
        buildDepthPyramid(*pPass, pCommands, slot);
        framePassEnd(pRecorder);

        framePassBegin(pRecorder, FramePass::CullSecond);
        gfxBarrier(pCommands, GfxStageCompute, GfxStageCompute | GfxStageIndirect);
        retestClusters(*pPass, pCommands, slot);
        framePassEnd(pRecorder);
    }

    if (usesPyramid || isFrozen)
    {
        framePassBegin(pRecorder, FramePass::DrawSecond);
        gfxBarrier(pCommands, GfxStageCompute | GfxStageRaster,
                   GfxStageIndirect | GfxStageGeometry | GfxStageFragment | GfxStageRaster);
        drawVisibility(*pPass, pCommands, slot, 1u);
        framePassEnd(pRecorder);
    }

    if (hasShadows && !pPass->shadows.isValid)
    {
        framePassBegin(pRecorder, FramePass::LocalShadows);
        shadowPassRender(&pPass->shadows, pCommands, getParamsAddress(*pPass, slot, 0u));
        framePassEnd(pRecorder);
    }

    if ((sunShadowAddress != 0u) && !pPass->sunShadow.isValid)
    {
        // Waits for earlier frames that sample the map or draw from the list, too.
        framePassBegin(pRecorder, FramePass::SunShadow);
        gfxBarrier(pCommands, GfxStageCompute | GfxStageGeometry | GfxStageRaster | GfxStageFragment,
                   GfxStageCompute | GfxStageRaster);
        sunShadowRender(&pPass->sunShadow, pCommands, slot);
        framePassEnd(pRecorder);
    }

    if (hasAmbientOcclusion)
    {
        AmbientOcclusionDrawDesc occlusionDesc{};
        occlusionDesc.settings = pDesc->ambientOcclusion;
        // Single meshes have no common scale, so only the size on screen limits the radius there.
        occlusionDesc.settings.radius = (pPass->sceneRadius > 0.0f) ? pDesc->ambientOcclusion.radius
                                                                           : UnlimitedOcclusionRadius;
        occlusionDesc.relativeToClip = pDesc->relativeToClip;
        occlusionDesc.cameraPosition = pDesc->cameraPosition;
        occlusionDesc.meshPassParamsAddress = getParamsAddress(*pPass, slot, 0u);
        framePassBegin(pRecorder, FramePass::AmbientOcclusion);
        ambientOcclusionRecord(&pPass->ambientOcclusion, pCommands, slot, &occlusionDesc);
        framePassEnd(pRecorder);
    }
    else
    {
        ambientOcclusionDiscardHistory(&pPass->ambientOcclusion);
    }

    if (pDesc->isLightCullingEnabled && (pPass->lightCount > 0u))
    {
        // Needs no barrier, as it only reads what the host has written.
        framePassBegin(pRecorder, FramePass::LightCull);
        cullLights(*pPass, pCommands, slot);
        framePassEnd(pRecorder);
    }

    framePassBegin(pRecorder, FramePass::Shade);
    gfxBarrier(pCommands, GfxStageCompute | GfxStageRaster, GfxStageCompute);
    if (pPass->sampleCount > 1u)
    {
        gfxCopyGpuHeap(pCommands, &pPass->edgePixelHeap, 0u, &pPass->frameHeaps[slot],
                       offsetof(FrameConstants, edgePixelState), sizeof(GpuEdgePixelState));
    }
    shadeVisibility(*pPass, pCommands, slot);
    framePassEnd(pRecorder);

    if (pPass->sampleCount > 1u)
    {
        framePassBegin(pRecorder, FramePass::ShadeEdges);
        gfxBarrier(pCommands, GfxStageCompute, GfxStageCompute | GfxStageIndirect);
        gfxBindPso(pCommands, pPass->psos.pMsaaShadeEdges);
        gfxDispatchIndirect(pCommands, getParamsAddress(*pPass, slot, 0u), &pPass->edgePixelHeap,
                            offsetof(GpuEdgePixelState, groupCountX));
        framePassEnd(pRecorder);
    }

    if (pPass->hasClusters[GpuCullBinTransparent])
    {
        framePassBegin(pRecorder, FramePass::Transparent);
        gfxBarrier(pCommands, GfxStageCompute | GfxStageRaster,
                   GfxStageIndirect | GfxStageGeometry | GfxStageFragment | GfxStageRaster);
        drawTransparent(*pPass, pCommands, slot);
        framePassEnd(pRecorder);
    }

    if (pDesc->pProbeRequest != nullptr)
    {
        ShadowProbeDrawDesc probeDesc{};
        probeDesc.pRequest = pDesc->pProbeRequest;
        probeDesc.cameraPosition = pDesc->cameraPosition;
        probeDesc.meshPassParamsAddress = getParamsAddress(*pPass, slot, 0u);
        probeDesc.pLampAtlas = hasShadows ? pPass->shadows.pAtlas : nullptr;
        probeDesc.pSunAtlas = (sunShadowAddress != 0u) ? pPass->sunShadow.pAtlas : nullptr;
        framePassBegin(pRecorder, FramePass::ShadowProbe);
        shadowProbeRecord(&pPass->shadowProbe, pCommands, slot, &probeDesc);
        framePassEnd(pRecorder);
    }

    framePassBegin(pRecorder, FramePass::Readback);
    gfxBarrier(pCommands, GfxStageCompute, GfxStageCopy);
    gfxCopyGpuHeap(pCommands, &pPass->frameHeaps[slot], stateOffset, &pPass->cullingStateHeap, 0u,
                   sizeof(GpuCullingState));
    gfxBarrier(pCommands, GfxStageCopy, GfxStageHost);
    framePassEnd(pRecorder);

    pPass->pyramidView.view = makeOcclusionView(pDesc->relativeToClip);
    pPass->pyramidView.cameraPosition = pDesc->cameraPosition;
    pPass->pyramidView.isValid = usesPyramid;
    pPass->hasPyramid = isFrozen ? pPass->hasPyramid : usesPyramid;
    return pPass->pColorTarget;
}

static bool hasSunlight(const MeshPass &pass, const MeshPassDrawDesc &desc)
{
    return (pass.sunIlluminance != glm::vec3(0.0f)) && (desc.sunScale > 0.0f);
}

// Returns the address of the parameters of the sun shadow, or 0 without one.
static u64 updateSunShadow(MeshPass *pPass, GfxCommandBuffer *pCommands, const MeshPassDrawDesc &desc, u32 frameSlot)
{
    if (!desc.isSunShadowEnabled || !hasSunlight(*pPass, desc))
    {
        return 0u;
    }

    SunShadowView view{};
    view.cameraPosition = desc.cameraPosition;
    view.relativeToClip = desc.relativeToClip;
    view.sunDirection = desc.sunDirection;
    return sunShadowUpdate(&pPass->sunShadow, pCommands, &view, frameSlot, getParamsAddress(*pPass, frameSlot, 0u));
}

// The frame heap is write-combined, so it is only written: reading anything back stalls for microseconds.
static void writeFrameConstants(MeshPass *pPass, const MeshPassDrawDesc &desc, u32 frameSlot, bool usesPyramid,
                                bool hasShadows, u64 sunShadowAddress, bool hasAmbientOcclusion)
{
    const GfxGpuHeap &frameHeap = pPass->frameHeaps[frameSlot];
    FrameConstants *pConstants = asFrameConstants(frameHeap.pCpu);
    for (u32 i = 0u; i < pPass->instanceCount; i += 1u)
    {
        const MeshPassInstance &instance = desc.pInstances[i];
        pConstants->instances[i] = buildInstance(pPass->pMeshes[instance.meshIndex], instance, desc.cameraPosition);
    }

    pConstants->cullingState = makeInitialCullingState(*pPass);
    GpuEdgePixelState edgePixelState{};
    edgePixelState.groupCountY = 1u;
    edgePixelState.groupCountZ = 1u;
    pConstants->edgePixelState = edgePixelState;

    GpuMeshPassParams params{};
    params.instancesBda = frameHeap.gpuAddress + offsetof(FrameConstants, instances);
    params.visibleClustersBda = pPass->visibleClusterHeap.gpuAddress;
    params.shadingMode = desc.shadingMode;
    params.visibilityTextureIndex = gfxGetSampledIndex(pPass->pVisibilityTarget);
    params.outputTextureIndex = gfxGetStorageIndex(pPass->pColorTarget, 0u);
    params.depthTextureIndex = gfxGetSampledIndex(pPass->pDepthTarget);
    params.sampleCount = pPass->sampleCount;
    params.edgePixelStateBda = pPass->edgePixelHeap.gpuAddress;
    params.edgePixelsBda = pPass->edgePixelHeap.gpuAddress + sizeof(GpuEdgePixelState);
    params.flags |= desc.antiAliasing.shadesTriangles ? GpuMeshPassFlagShadeTriangles : 0u;
    params.cullTasksBda = pPass->cullTaskHeap.gpuAddress;
    params.cullingStateBda = pPass->cullingStateHeap.gpuAddress;
    params.retestClustersBda = pPass->retestClusterHeap.gpuAddress;
    params.materialsBda = pPass->materialHeap.gpuAddress;
    writeViewParams(*pPass, desc, &params);
    writeLightParams(*pPass, desc, frameHeap, pConstants, &params);
    params.sunShadowBda = sunShadowAddress;
    params.sunShadowBias = pPass->sunShadow.settings.bias;
    params.sunShadowFadeSine = glm::max(glm::sin(glm::radians(pPass->sunShadow.settings.fadeAngle)), MinSunFadeSine);
    params.sunShadowKernelSize = pPass->sunShadow.settings.kernelSize;
    params.shadowLodErrorTexels = pPass->shadows.settings.lodErrorTexels;
    params.shadowNearPlaneShare = pPass->shadows.settings.nearPlaneShare;
    params.shadowBias = pPass->shadows.settings.bias;
    params.shadowKernelSize = pPass->shadows.settings.kernelSize;
    params.inspectedLight = desc.inspectedLight;
    params.ambientOcclusionTextureIndex = hasAmbientOcclusion ? gfxGetSampledIndex(pPass->ambientOcclusion.pOutput)
                                                              : GpuInvalidTexture;
    if (hasShadows)
    {
        params.flags |= GpuMeshPassFlagShadows;
        params.shadowTextureIndex = gfxGetSampledIndex(pPass->shadows.pAtlas);
        params.shadowFaceSize = pPass->shadows.faceSize;
        params.shadowAtlasWidth = pPass->shadows.atlasExtent.x;
        params.shadowAtlasHeight = pPass->shadows.atlasExtent.y;
    }

    // Frozen culling keeps showing the pyramid that it has last used.
    if (usesPyramid || (desc.isCullingFrozen && pPass->hasPyramid))
    {
        params.pyramidTextureIndex = gfxGetSampledIndex(pPass->pDepthPyramid);
        params.pyramidMipCount = pPass->pyramidMipCount;
        params.debugPyramidMip = desc.debugPyramidMip;
    }
    if (usesPyramid)
    {
        params.flags |= pPass->pyramidView.isValid ? GpuMeshPassFlagTestPreviousPyramid : 0u;
        params.previousView = pPass->pyramidView.view;
        params.previousView.cameraOffset = toGpuFloat4(
            glm::vec4(glm::vec3(desc.cameraPosition - pPass->pyramidView.cameraPosition), 0.0f));
        writePyramidParams(*pPass, frameHeap, pConstants);
    }

    for (u32 i = 0u; i < GpuCullDrawCount; i += 1u)
    {
        params.drawArgsBda = pPass->cullingStateHeap.gpuAddress + offsetof(GpuCullingState, drawArgs) +
                             (i * sizeof(GpuClusterDrawArgs));
        pConstants->params[i] = params;
    }
}

static void writePyramidParams(const MeshPass &pass, const GfxGpuHeap &frameHeap, FrameConstants *pConstants)
{
    const glm::uvec2 groupCount = (pass.targetExtent + (GpuPyramidTileSize - 1u)) / GpuPyramidTileSize;
    GpuDepthPyramidParams params{};
    params.depthTextureIndex = gfxGetSampledIndex(pass.pDepthTarget);
    params.firstMipTextureIndex = gfxGetStorageIndex(pass.pDepthPyramid, 0u);
    params.mipCount = pass.pyramidMipCount;
    params.groupCount = groupCount.x * groupCount.y;
    params.viewportWidth = pass.targetExtent.x;
    params.viewportHeight = pass.targetExtent.y;
    params.sampleCount = pass.sampleCount;
    params.tileDepthsBda = pass.pyramidTileHeap.gpuAddress;
    params.finishedGroupCountBda = pass.cullingStateHeap.gpuAddress +
                                   offsetof(GpuCullingState, finishedPyramidGroupCount);
    pConstants->pyramidParams = params;
}

static GpuCullingState makeInitialCullingState(const MeshPass &pass)
{
    GpuCullingState state{};
    for (u32 i = 0u; i < GpuCullDrawCount; i += 1u)
    {
        state.drawArgs[i].groupCountX = GpuClusterGridWidth;
        state.drawArgs[i].groupCountZ = 1u;
        state.drawArgs[i].firstCluster = pass.firstClusters[i % GpuCullBinCount];
    }
    state.retestGroupCountY = 1u;
    state.retestGroupCountZ = 1u;
    return state;
}

// Takes the camera axes and projection scales apart again. The rotation keeps lengths, and w is the distance along the
// view direction, so the rows of x and y are scaled axes and the row of w is the view direction itself.
static GpuOcclusionView makeOcclusionView(const glm::mat4 &relativeToClip)
{
    const glm::mat4 rows = glm::transpose(relativeToClip);
    const f32 scaleX = glm::length(glm::vec3(rows[0]));
    const f32 scaleY = glm::length(glm::vec3(rows[1]));
    GpuOcclusionView view{};
    view.right = toGpuFloat4(glm::vec4(glm::vec3(rows[0]) / scaleX, scaleX));
    view.down = toGpuFloat4(glm::vec4(glm::vec3(rows[1]) / scaleY, scaleY));
    view.forward = toGpuFloat4(glm::vec4(glm::vec3(rows[3]), rows[2].w));
    return view;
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
    pOutParams->currentView = makeOcclusionView(desc.relativeToClip);
}

// Also needs the view parameters.
static void writeLightParams(const MeshPass &pass, const MeshPassDrawDesc &desc, const GfxGpuHeap &frameHeap,
                             FrameConstants *pConstants, GpuMeshPassParams *pOutParams)
{
    const GpuFloat4 &viewDirection = pOutParams->currentView.forward;
    const glm::vec3 forward(viewDirection.x, viewDirection.y, viewDirection.z);
    f32 maxDepth = pOutParams->nearPlaneDistance * LightSliceDepthRatio;
    for (u32 i = 0u; i < pass.lightCount; i += 1u)
    {
        const GpuLight light = buildLight(pass.pLights[i], desc.cameraPosition);
        const glm::vec3 position(light.positionAndRange.x, light.positionAndRange.y, light.positionAndRange.z);
        maxDepth = glm::max(maxDepth, glm::dot(position, forward) + light.positionAndRange.w);
        pConstants->lights[i] = light;
    }
    pOutParams->lightsBda = frameHeap.gpuAddress + offsetof(FrameConstants, lights);
    pOutParams->lightMasksBda = pass.lightMaskHeap.gpuAddress;
    pOutParams->lightCount = pass.lightCount;
    pOutParams->flags |= desc.isLightCullingEnabled ? 0u : GpuMeshPassFlagTestAllLights;

    // The slices end where the light that reaches furthest does, and the first one covers everything up close.
    const f32 firstSliceEnd = maxDepth / LightSliceDepthRatio;
    pOutParams->lightSliceScale = static_cast<f32>(GpuLightSliceCount - 1u) / glm::log2(LightSliceDepthRatio);
    pOutParams->lightSliceBias = 1.0f - (glm::log2(firstSliceEnd) * pOutParams->lightSliceScale);

    const glm::vec3 sunIlluminance = pass.sunIlluminance * desc.sunScale;
    const f32 skyIlluminance = glm::dot(sunIlluminance, glm::vec3(0.2126f, 0.7152f, 0.0722f));
    pOutParams->sunDirection = toGpuFloat4(glm::vec4(desc.sunDirection, 0.0f));
    pOutParams->sunIlluminance = toGpuFloat4(glm::vec4(sunIlluminance, skyIlluminance));
    pOutParams->exposure = glm::exp2(desc.exposureStops) * ExposedIlluminance /
                           glm::max(skyIlluminance, ArtificialIlluminance);
}

static GpuLight buildLight(const AssetPakLight &light, const glm::dvec3 &cameraPosition)
{
    const glm::dvec3 position(light.position[0], light.position[1], light.position[2]);
    GpuLight data{};
    data.positionAndRange = toGpuFloat4(glm::vec4(glm::vec3(position - cameraPosition), light.range));
    data.intensityAndSpotScale = GpuFloat4{ light.intensity[0], light.intensity[1], light.intensity[2],
                                            light.spotScale };
    data.directionAndSpotOffset = GpuFloat4{ light.direction[0], light.direction[1], light.direction[2],
                                             light.spotOffset };
    return data;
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
    data.cullBin = instance.cullBin;
    return data;
}

static void cullClusters(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot)
{
    gfxBindPso(pCommands, pass.psos.pClusterCull);
    gfxDispatch(pCommands, getParamsAddress(pass, frameSlot, 0u), glm::uvec3(pass.cullTaskCount, 1u, 1u));
}

static void retestClusters(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot)
{
    gfxBindPso(pCommands, pass.psos.pClusterRetest);
    gfxDispatchIndirect(pCommands, getParamsAddress(pass, frameSlot, 0u), &pass.cullingStateHeap,
                        offsetof(GpuCullingState, retestGroupCountX));
}

static void buildDepthPyramid(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot)
{
    const glm::uvec2 groupCount = (pass.targetExtent + (GpuPyramidTileSize - 1u)) / GpuPyramidTileSize;
    gfxBindPso(pCommands, (pass.sampleCount > 1u) ? pass.psos.pMsaaDepthPyramid : pass.psos.pDepthPyramid);
    gfxDispatch(pCommands, pass.frameHeaps[frameSlot].gpuAddress + offsetof(FrameConstants, pyramidParams),
                glm::uvec3(groupCount, 1u));
}

// The parameters of all draws only differ in drawArgsBda, which other passes ignore.
static u64 getParamsAddress(const MeshPass &pass, u32 frameSlot, u32 drawIndex)
{
    return pass.frameHeaps[frameSlot].gpuAddress + offsetof(FrameConstants, params) +
           (drawIndex * sizeof(GpuMeshPassParams));
}

// The first culling phase of a frame clears the targets; later phases load them and add to the same image.
static void drawVisibility(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot, u32 phase)
{
    const GfxLoadOp loadOp = (phase == 0u) ? GfxLoadOp::Clear : GfxLoadOp::Load;
    GfxColorAttachment visibilityAttachment{};
    visibilityAttachment.pRenderView = pass.pVisibilityTarget;
    visibilityAttachment.load = loadOp;
    visibilityAttachment.store = GfxStoreOp::Store;
    visibilityAttachment.clearUint = glm::uvec4(GpuInvalidVisibility);

    GfxDepthAttachment depthAttachment{};
    depthAttachment.pRenderView = pass.pDepthTarget;
    depthAttachment.load = loadOp;
    depthAttachment.store = GfxStoreOp::Store;
    depthAttachment.clear = 0.0f;

    GfxRenderingDesc renderingDesc{};
    renderingDesc.pColors = &visibilityAttachment;
    renderingDesc.colorCount = 1u;
    renderingDesc.pDepth = &depthAttachment;

    gfxBeginRendering(pCommands, &renderingDesc);
    gfxBindPso(pCommands, pass.psos.pVisibility);
    drawBin(pass, pCommands, frameSlot, phase, GpuCullBinOpaque);
    if (pass.hasClusters[GpuCullBinMasked])
    {
        gfxBindPso(pCommands, (pass.sampleCount > 1u) ? pass.psos.pMsaaMasked : pass.psos.pMasked);
        drawBin(pass, pCommands, frameSlot, phase, GpuCullBinMasked);
    }
    gfxEndRendering(pCommands);
}

static void cullLights(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot)
{
    const u32 groupCount = (getLightClusterCount(pass.targetExtent) + GpuLightCullGroupSize - 1u) /
                           GpuLightCullGroupSize;
    gfxBindPso(pCommands, pass.psos.pLightCull);
    gfxDispatch(pCommands, getParamsAddress(pass, frameSlot, 0u), glm::uvec3(groupCount, 1u, 1u));
}

static void drawTransparent(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot)
{
    // The color has a single sample, so a depth with several cannot be attached.
    const bool isMultisampled = pass.sampleCount > 1u;
    GfxColorAttachment colorAttachment{};
    colorAttachment.pRenderView = pass.pColorTarget;
    colorAttachment.load = GfxLoadOp::Load;
    colorAttachment.store = GfxStoreOp::Store;

    GfxDepthAttachment depthAttachment{};
    depthAttachment.pRenderView = pass.pDepthTarget;
    depthAttachment.load = GfxLoadOp::Load;
    depthAttachment.store = GfxStoreOp::Store;

    GfxRenderingDesc renderingDesc{};
    renderingDesc.pColors = &colorAttachment;
    renderingDesc.colorCount = 1u;
    renderingDesc.pDepth = isMultisampled ? nullptr : &depthAttachment;

    gfxBeginRendering(pCommands, &renderingDesc);
    gfxBindPso(pCommands, isMultisampled ? pass.psos.pMsaaTransparent : pass.psos.pTransparent);
    for (u32 phase = 0u; phase < GpuCullPhaseCount; phase += 1u)
    {
        drawBin(pass, pCommands, frameSlot, phase, GpuCullBinTransparent);
    }
    gfxEndRendering(pCommands);
}

static void drawBin(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot, u32 phase, u32 bin)
{
    const u32 drawIndex = (phase * GpuCullBinCount) + bin;
    gfxDrawMeshTasksIndirect(pCommands, getParamsAddress(pass, frameSlot, drawIndex), &pass.cullingStateHeap,
                             offsetof(GpuCullingState, drawArgs) + (drawIndex * sizeof(GpuClusterDrawArgs)));
}

static void shadeVisibility(const MeshPass &pass, GfxCommandBuffer *pCommands, u32 frameSlot)
{
    const glm::uvec2 tileCount = (pass.targetExtent + (GpuShadeTileSize - 1u)) / GpuShadeTileSize;
    gfxBindPso(pCommands, (pass.sampleCount > 1u) ? pass.psos.pMsaaShade : pass.psos.pShade);
    gfxDispatch(pCommands, getParamsAddress(pass, frameSlot, 0u), glm::uvec3(tileCount, 1u));
}

MeshPassCounters meshPassReadCounters(const MeshPass *pPass, u32 frameSlot)
{
    if ((pPass == nullptr) || (frameSlot >= MeshPassFrameSlots) || (pPass->frameHeaps[frameSlot].pCpu == nullptr))
    {
        return MeshPassCounters{};
    }

    const GpuCullingState state = asFrameConstants(pPass->frameHeaps[frameSlot].pCpu)->cullingState;
    MeshPassCounters counters{};
    for (u32 i = 0u; i < GpuCullDrawCount; i += 1u)
    {
        counters.clusterCount += state.drawArgs[i].clusterCount;
        counters.triangleCount += state.drawArgs[i].triangleCount;
        counters.secondPhaseClusterCount += (i >= GpuCullBinCount) ? state.drawArgs[i].clusterCount : 0u;
    }
    counters.occludedClusterCount = state.retestClusterCount - counters.secondPhaseClusterCount;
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

static const AssetPakLight *asPakLights(const u8 *pBytes)
{
    return reinterpret_cast<const AssetPakLight*>(pBytes);
}

static GpuCullTask *asCullTasks(u8 *pBytes)
{
    return reinterpret_cast<GpuCullTask*>(pBytes);
}

static GpuMaterial *asMaterials(u8 *pBytes)
{
    return reinterpret_cast<GpuMaterial*>(pBytes);
}

static GpuMeshData *asMeshData(u8 *pBytes)
{
    return reinterpret_cast<GpuMeshData*>(pBytes);
}

static GpuFloat4 toGpuFloat4(const glm::vec4 &value)
{
    return GpuFloat4{ value.x, value.y, value.z, value.w };
}
