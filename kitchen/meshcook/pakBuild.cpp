#include "meshcook/pakBuild.h"
#include "meshcook/meshBlob.h"
#include "meshcook/meshletBuild.h"

#include <math.h>
#include <meshoptimizer.h>
#include <stdio.h>
#include <string.h>


static bool cookMeshes(const SourceScene &scene, std::vector<std::vector<u8>> *pOutBlobs,
                       std::vector<AssetMeshHeader> *pOutHeaders);
static void computeBounds(const SourceScene &scene, const std::vector<AssetMeshHeader> &meshHeaders,
                          AssetPakHeader *pOutHeader);
static void rotate(const f32 *pQuaternion, const f32 *pVector, f64 *pOutVector);
static u64 placeSection(u64 sizeBytes, u64 alignment, u64 *pCursorBytes);

bool pakBuild(const SourceScene &scene, std::vector<u8> *pOutPak, PakStats *pOutStats)
{
    std::vector<std::vector<u8>> meshBlobs;
    std::vector<AssetMeshHeader> meshHeaders;
    if (!cookMeshes(scene, &meshBlobs, &meshHeaders))
    {
        return false;
    }

    AssetPakHeader header{};
    u64 cursorBytes = sizeof(AssetPakHeader);
    header.meshesOffsetBytes = placeSection(meshBlobs.size() * sizeof(AssetPakMesh), AssetGpuAlignmentBytes,
                                            &cursorBytes);
    header.materialsOffsetBytes = placeSection(scene.materials.size() * sizeof(AssetPakMaterial),
                                               AssetGpuAlignmentBytes, &cursorBytes);
    header.instancesOffsetBytes = placeSection(scene.instances.size() * sizeof(AssetPakInstance),
                                               AssetGpuAlignmentBytes, &cursorBytes);
    header.lightsOffsetBytes = placeSection(scene.lights.size() * sizeof(AssetPakLight), AssetGpuAlignmentBytes,
                                            &cursorBytes);

    std::vector<AssetPakMesh> pakMeshes;
    for (const std::vector<u8> &blob : meshBlobs)
    {
        AssetPakMesh pakMesh{};
        pakMesh.offsetBytes = placeSection(blob.size(), AssetDiskAlignmentBytes, &cursorBytes);
        pakMesh.sizeBytes = blob.size();
        pakMeshes.push_back(pakMesh);
    }

    header.blob.magic = AssetMagicPak;
    header.blob.version = AssetFormatVersionPak;
    header.blob.headerSizeBytes = static_cast<u32>(sizeof(AssetPakHeader));
    header.blob.payloadOffsetBytes = sizeof(AssetPakHeader);
    header.blob.payloadSizeBytes = cursorBytes - sizeof(AssetPakHeader);
    header.meshBlobsOffsetBytes = pakMeshes[0].offsetBytes;
    header.meshCount = static_cast<u32>(meshBlobs.size());
    header.materialCount = static_cast<u32>(scene.materials.size());
    header.instanceCount = static_cast<u32>(scene.instances.size());
    header.hasCamera = scene.hasCamera ? 1u : 0u;
    header.textureCount = scene.textureCount;
    header.lightCount = static_cast<u32>(scene.lights.size());
    header.hasSun = scene.hasSun ? 1u : 0u;
    memcpy(header.cameraPosition, scene.cameraPosition, sizeof(header.cameraPosition));
    memcpy(header.cameraRotation, scene.cameraRotation, sizeof(header.cameraRotation));
    memcpy(header.sunDirection, scene.sunDirection, sizeof(header.sunDirection));
    memcpy(header.sunIlluminance, scene.sunIlluminance, sizeof(header.sunIlluminance));
    computeBounds(scene, meshHeaders, &header);

    pOutPak->assign(cursorBytes, 0u);
    u8 *pBytes = pOutPak->data();
    memcpy(pBytes, &header, sizeof(header));
    memcpy(pBytes + header.meshesOffsetBytes, pakMeshes.data(), pakMeshes.size() * sizeof(AssetPakMesh));
    memcpy(pBytes + header.materialsOffsetBytes, scene.materials.data(),
           scene.materials.size() * sizeof(AssetPakMaterial));
    memcpy(pBytes + header.instancesOffsetBytes, scene.instances.data(),
           scene.instances.size() * sizeof(AssetPakInstance));
    if (!scene.lights.empty())
    {
        memcpy(pBytes + header.lightsOffsetBytes, scene.lights.data(), scene.lights.size() * sizeof(AssetPakLight));
    }
    for (usize i = 0u; i < meshBlobs.size(); i += 1u)
    {
        memcpy(pBytes + pakMeshes[i].offsetBytes, meshBlobs[i].data(), meshBlobs[i].size());
        pOutStats->uniqueTriangleCount += meshHeaders[i].sourceTriangleCount;
        pOutStats->uniqueMeshletCount += meshHeaders[i].meshletCount;
    }
    for (const AssetPakInstance &instance : scene.instances)
    {
        pOutStats->instancedTriangleCount += meshHeaders[instance.meshIndex].sourceTriangleCount;
        pOutStats->instancedMeshletCount += meshHeaders[instance.meshIndex].meshletCount;
    }
    return true;
}

static bool cookMeshes(const SourceScene &scene, std::vector<std::vector<u8>> *pOutBlobs,
                       std::vector<AssetMeshHeader> *pOutHeaders)
{
    for (usize i = 0u; i < scene.meshes.size(); i += 1u)
    {
        MeshletMesh mesh{};
        meshletBuild(scene.meshes[i], &mesh);

        std::vector<u8> blob;
        if (!meshBlobBuild(mesh, &blob))
        {
            fprintf(stderr, "Failed to cook mesh %zu.\n", i);
            return false;
        }

        AssetMeshHeader header{};
        memcpy(&header, blob.data(), sizeof(header));
        pOutHeaders->push_back(header);
        pOutBlobs->push_back(blob);
    }
    return true;
}

// Sphere around the bounding spheres of all instances, relative to the first instance to keep single precision exact
// enough far away from the origin.
static void computeBounds(const SourceScene &scene, const std::vector<AssetMeshHeader> &meshHeaders,
                          AssetPakHeader *pOutHeader)
{
    const f64 *pOrigin = scene.instances[0].position;
    std::vector<f32> centers;
    std::vector<f32> radii;
    for (const AssetPakInstance &instance : scene.instances)
    {
        const AssetMeshHeader &meshHeader = meshHeaders[instance.meshIndex];
        f64 center[3];
        rotate(instance.rotation, meshHeader.boundsCenter, center);
        for (u32 i = 0u; i < 3u; i += 1u)
        {
            const f64 offset = instance.position[i] - pOrigin[i];
            centers.push_back(static_cast<f32>(offset + (center[i] * static_cast<f64>(instance.scale))));
        }
        radii.push_back(meshHeader.boundsRadius * instance.scale);
    }

    const meshopt_Bounds bounds = meshopt_computeSphereBounds(centers.data(), radii.size(), sizeof(f32) * 3u,
                                                              radii.data(), sizeof(f32));
    for (u32 i = 0u; i < 3u; i += 1u)
    {
        pOutHeader->boundsCenter[i] = pOrigin[i] + static_cast<f64>(bounds.center[i]);
    }
    pOutHeader->boundsRadius = bounds.radius;
}

// v + 2w(q x v) + 2(q x (q x v))
static void rotate(const f32 *pQuaternion, const f32 *pVector, f64 *pOutVector)
{
    const f64 q[3] = { pQuaternion[0], pQuaternion[1], pQuaternion[2] };
    const f64 v[3] = { pVector[0], pVector[1], pVector[2] };
    const f64 t[3] = { 2.0 * ((q[1] * v[2]) - (q[2] * v[1])), 2.0 * ((q[2] * v[0]) - (q[0] * v[2])),
                       2.0 * ((q[0] * v[1]) - (q[1] * v[0])) };
    const f64 w = pQuaternion[3];
    pOutVector[0] = v[0] + (w * t[0]) + ((q[1] * t[2]) - (q[2] * t[1]));
    pOutVector[1] = v[1] + (w * t[1]) + ((q[2] * t[0]) - (q[0] * t[2]));
    pOutVector[2] = v[2] + (w * t[2]) + ((q[0] * t[1]) - (q[1] * t[0]));
}

static u64 placeSection(u64 sizeBytes, u64 alignment, u64 *pCursorBytes)
{
    const u64 offsetBytes = alignUp64(*pCursorBytes, alignment);
    *pCursorBytes = offsetBytes + sizeBytes;
    return offsetBytes;
}
