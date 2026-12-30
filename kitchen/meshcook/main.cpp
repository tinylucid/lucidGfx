#include "common/kitchenIo.h"
#include "meshcook/meshletBuild.h"
#include "meshcook/meshTypes.h"
#include "meshcook/objImport.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <vector>


static bool validateMeshlets(const MeshletMesh &mesh);
static bool validateLods(const MeshletMesh &mesh);
static bool isLodGroupNested(const GpuLodGroup &refinedGroup, const GpuLodGroup &group);
static std::vector<u8> buildMeshBlob(const MeshletMesh &mesh);
static u64 placeSection(u64 sizeBytes, u64 *pCursorBytes);
static u32 countSourceTriangles(const MeshletMesh &mesh);
static void printStats(const char *pOutput, const MeshletMesh &mesh, usize blobSizeBytes);
static void printLodStats(const MeshletMesh &mesh);
static void printUsage();

int main(int argc, char **ppArgv)
{
    const char *pInput = kitchenFindArgValue(argc, ppArgv, "--input");
    const char *pOutput = kitchenFindArgValue(argc, ppArgv, "--output");
    const bool showStats = kitchenHasArgFlag(argc, ppArgv, "--stats");

    if ((pInput == nullptr) || (pOutput == nullptr))
    {
        printUsage();
        return 1;
    }

    IndexedMesh sourceMesh;
    if (!objImport(pInput, &sourceMesh))
    {
        return 1;
    }

    MeshletMesh mesh{};
    meshletBuild(sourceMesh, &mesh);

    // The runtime trusts cooked data, so a bad index must never leave the cooker.
    if (!validateMeshlets(mesh))
    {
        fprintf(stderr, "Meshlet validation failed for '%s'.\n", pInput);
        return 1;
    }
    if (!validateLods(mesh))
    {
        fprintf(stderr, "LOD validation failed for '%s'.\n", pInput);
        return 1;
    }

    const std::vector<u8> blob = buildMeshBlob(mesh);
    if (!kitchenWriteFileAtomic(pOutput, blob.data(), blob.size()))
    {
        return 1;
    }

    if (showStats)
    {
        printStats(pOutput, mesh, blob.size());
    }

    return 0;
}

static bool validateMeshlets(const MeshletMesh &mesh)
{
    u64 expectedVertexOffset = 0u;
    u64 expectedTriangleOffset = 0u;
    for (const GpuMeshlet &meshlet : mesh.meshlets)
    {
        const u32 vertexCount = gpuGetMeshletVertexCount(meshlet.vertexAndTriCount);
        const u32 triangleCount = gpuGetMeshletTriangleCount(meshlet.vertexAndTriCount);
        const bool isLayoutValid = (vertexCount >= 3u) && (vertexCount <= GpuMeshletMaxVertices) &&
                                   (triangleCount >= 1u) && (triangleCount <= GpuMeshletMaxTriangles) &&
                                   (meshlet.vertexOffset == expectedVertexOffset) &&
                                   (meshlet.triangleOffset == expectedTriangleOffset);
        expectedVertexOffset += vertexCount;
        expectedTriangleOffset += triangleCount;
        if (!isLayoutValid || (expectedVertexOffset > mesh.meshletVertices.size()) ||
            (expectedTriangleOffset > mesh.meshletTriangles.size()))
        {
            return false;
        }

        for (u32 i = 0u; i < triangleCount; i += 1u)
        {
            const u32 packedTriangle = mesh.meshletTriangles[meshlet.triangleOffset + i];
            for (u32 corner = 0u; corner < 3u; corner += 1u)
            {
                if (gpuGetMeshletTriangleIndex(packedTriangle, corner) >= vertexCount)
                {
                    return false;
                }
            }
        }
    }

    for (const u32 vertexIndex : mesh.meshletVertices)
    {
        if (vertexIndex >= mesh.vertices.size())
        {
            return false;
        }
    }

    return (expectedVertexOffset == mesh.meshletVertices.size()) &&
           (expectedTriangleOffset == mesh.meshletTriangles.size());
}

// LOD selection is free of holes and overlaps only if the groups form a DAG with bounds and errors that never shrink
// from finer to coarser groups, and if every simplified version exists.
static bool validateLods(const MeshletMesh &mesh)
{
    if (mesh.lodGroups.empty() || (mesh.clusterLods.size() != mesh.meshlets.size()))
    {
        return false;
    }

    std::vector<bool> hasSimplifiedVersion(mesh.lodGroups.size());
    u64 expectedFirstMeshlet = 0u;
    for (usize i = 0u; i < mesh.lodGroups.size(); i += 1u)
    {
        const GpuLodGroup &group = mesh.lodGroups[i];
        const bool areBoundsValid = isfinite(group.boundsCenterX) && isfinite(group.boundsCenterY) &&
                                    isfinite(group.boundsCenterZ) && isfinite(group.boundsRadius) &&
                                    (group.boundsRadius >= 0.0f) && (group.error >= 0.0f);
        const bool isRangeValid = (group.meshletCount >= 1u) && (group.firstMeshlet == expectedFirstMeshlet);
        expectedFirstMeshlet += group.meshletCount;
        if (!areBoundsValid || !isRangeValid || (expectedFirstMeshlet > mesh.meshlets.size()))
        {
            return false;
        }

        for (u32 j = 0u; j < group.meshletCount; j += 1u)
        {
            const GpuClusterLod &clusterLod = mesh.clusterLods[group.firstMeshlet + j];
            if (clusterLod.groupIndex != i)
            {
                return false;
            }
            if (clusterLod.refinedGroupIndex == GpuInvalidLodGroup)
            {
                if (group.lodLevel != 0u)
                {
                    return false;
                }
                continue;
            }
            if ((clusterLod.refinedGroupIndex >= i) ||
                !isLodGroupNested(mesh.lodGroups[clusterLod.refinedGroupIndex], group))
            {
                return false;
            }
            hasSimplifiedVersion[clusterLod.refinedGroupIndex] = true;
        }
    }

    for (usize i = 0u; i < mesh.lodGroups.size(); i += 1u)
    {
        const bool isTerminal = mesh.lodGroups[i].error == FLT_MAX;
        if (hasSimplifiedVersion[i] == isTerminal)
        {
            return false;
        }
    }
    return expectedFirstMeshlet == mesh.meshlets.size();
}

static bool isLodGroupNested(const GpuLodGroup &refinedGroup, const GpuLodGroup &group)
{
    const f64 deltaX = static_cast<f64>(group.boundsCenterX) - static_cast<f64>(refinedGroup.boundsCenterX);
    const f64 deltaY = static_cast<f64>(group.boundsCenterY) - static_cast<f64>(refinedGroup.boundsCenterY);
    const f64 deltaZ = static_cast<f64>(group.boundsCenterZ) - static_cast<f64>(refinedGroup.boundsCenterZ);
    const f64 distance = sqrt((deltaX * deltaX) + (deltaY * deltaY) + (deltaZ * deltaZ));
    const f64 radius = static_cast<f64>(group.boundsRadius);
    const f64 tolerance = radius * 1.0e-3; // The merged spheres are computed in single precision.
    return (group.lodLevel == (refinedGroup.lodLevel + 1u)) && (group.error >= refinedGroup.error) &&
           ((distance + static_cast<f64>(refinedGroup.boundsRadius)) <= (radius + tolerance));
}

static std::vector<u8> buildMeshBlob(const MeshletMesh &mesh)
{
    const u64 verticesSizeBytes = mesh.vertices.size() * sizeof(GpuVertex);
    const u64 meshletVerticesSizeBytes = mesh.meshletVertices.size() * sizeof(u32);
    const u64 meshletTrianglesSizeBytes = mesh.meshletTriangles.size() * sizeof(u32);
    const u64 meshletsSizeBytes = mesh.meshlets.size() * sizeof(GpuMeshlet);
    const u64 clusterLodsSizeBytes = mesh.clusterLods.size() * sizeof(GpuClusterLod);
    const u64 lodGroupsSizeBytes = mesh.lodGroups.size() * sizeof(GpuLodGroup);

    AssetMeshHeader header{};
    u64 cursorBytes = sizeof(AssetMeshHeader);
    header.verticesOffsetBytes = placeSection(verticesSizeBytes, &cursorBytes);
    header.meshletVerticesOffsetBytes = placeSection(meshletVerticesSizeBytes, &cursorBytes);
    header.meshletTrianglesOffsetBytes = placeSection(meshletTrianglesSizeBytes, &cursorBytes);
    header.meshletsOffsetBytes = placeSection(meshletsSizeBytes, &cursorBytes);
    header.clusterLodsOffsetBytes = placeSection(clusterLodsSizeBytes, &cursorBytes);
    header.lodGroupsOffsetBytes = placeSection(lodGroupsSizeBytes, &cursorBytes);

    header.blob.magic = AssetMagicMesh;
    header.blob.version = AssetFormatVersionMesh;
    header.blob.headerSizeBytes = static_cast<u32>(sizeof(AssetMeshHeader));
    header.blob.payloadOffsetBytes = sizeof(AssetMeshHeader);
    header.blob.payloadSizeBytes = cursorBytes - sizeof(AssetMeshHeader);
    header.vertexCount = static_cast<u32>(mesh.vertices.size());
    header.meshletVertexCount = static_cast<u32>(mesh.meshletVertices.size());
    header.meshletTriangleCount = static_cast<u32>(mesh.meshletTriangles.size());
    header.meshletCount = static_cast<u32>(mesh.meshlets.size());
    memcpy(header.boundsCenter, mesh.boundsCenter, sizeof(header.boundsCenter));
    header.boundsRadius = mesh.boundsRadius;
    header.lodGroupCount = static_cast<u32>(mesh.lodGroups.size());
    header.lodLevelCount = mesh.lodGroups.back().lodLevel + 1u;
    header.sourceTriangleCount = countSourceTriangles(mesh);

    std::vector<u8> blob(cursorBytes);
    memcpy(blob.data(), &header, sizeof(AssetMeshHeader));
    memcpy(blob.data() + header.verticesOffsetBytes, mesh.vertices.data(), verticesSizeBytes);
    memcpy(blob.data() + header.meshletVerticesOffsetBytes, mesh.meshletVertices.data(), meshletVerticesSizeBytes);
    memcpy(blob.data() + header.meshletTrianglesOffsetBytes, mesh.meshletTriangles.data(), meshletTrianglesSizeBytes);
    memcpy(blob.data() + header.meshletsOffsetBytes, mesh.meshlets.data(), meshletsSizeBytes);
    memcpy(blob.data() + header.clusterLodsOffsetBytes, mesh.clusterLods.data(), clusterLodsSizeBytes);
    memcpy(blob.data() + header.lodGroupsOffsetBytes, mesh.lodGroups.data(), lodGroupsSizeBytes);
    return blob;
}

static u64 placeSection(u64 sizeBytes, u64 *pCursorBytes)
{
    const u64 offsetBytes = alignUp64(*pCursorBytes, AssetGpuAlignmentBytes);
    *pCursorBytes = offsetBytes + sizeBytes;
    return offsetBytes;
}

static u32 countSourceTriangles(const MeshletMesh &mesh)
{
    u32 triangleCount = 0u;
    for (usize i = 0u; i < mesh.meshlets.size(); i += 1u)
    {
        if (mesh.clusterLods[i].refinedGroupIndex == GpuInvalidLodGroup)
        {
            triangleCount += gpuGetMeshletTriangleCount(mesh.meshlets[i].vertexAndTriCount);
        }
    }
    return triangleCount;
}

static void printStats(const char *pOutput, const MeshletMesh &mesh, usize blobSizeBytes)
{
    const f64 meshletCount = static_cast<f64>(mesh.meshlets.size());
    printf("%s: %zu vertices, %zu triangles, %zu meshlets (avg %.1f vertices, %.1f triangles), %.2f MiB\n",
           pOutput, mesh.vertices.size(), mesh.meshletTriangles.size(), mesh.meshlets.size(),
           static_cast<f64>(mesh.meshletVertices.size()) / meshletCount,
           static_cast<f64>(mesh.meshletTriangles.size()) / meshletCount,
           static_cast<f64>(blobSizeBytes) / (1024.0 * 1024.0));
    printLodStats(mesh);
}

static void printLodStats(const MeshletMesh &mesh)
{
    const u32 lodLevelCount = mesh.lodGroups.back().lodLevel + 1u;
    for (u32 level = 0u; level < lodLevelCount; level += 1u)
    {
        u32 groupCount = 0u;
        u32 terminalGroupCount = 0u;
        u32 meshletCount = 0u;
        u64 triangleCount = 0u;
        for (const GpuLodGroup &group : mesh.lodGroups)
        {
            if (group.lodLevel != level)
            {
                continue;
            }
            groupCount += 1u;
            terminalGroupCount += (group.error == FLT_MAX) ? 1u : 0u;
            meshletCount += group.meshletCount;
            for (u32 i = 0u; i < group.meshletCount; i += 1u)
            {
                triangleCount += gpuGetMeshletTriangleCount(mesh.meshlets[group.firstMeshlet + i].vertexAndTriCount);
            }
        }
        printf("  LOD %u: %llu triangles, %u meshlets, %u groups (%u cannot be simplified further)\n", level,
               static_cast<unsigned long long>(triangleCount), meshletCount, groupCount, terminalGroupCount);
    }
}

static void printUsage()
{
    fprintf(stderr, "Usage: meshcook --input <file.obj> --output <file.meshbin> [--stats]\n");
}
