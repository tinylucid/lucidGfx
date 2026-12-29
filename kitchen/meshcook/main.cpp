#include "common/kitchenIo.h"
#include "meshcook/meshletBuild.h"
#include "meshcook/meshTypes.h"
#include "meshcook/objImport.h"

#include <stdio.h>
#include <string.h>
#include <vector>


static bool validateMeshlets(const MeshletMesh &mesh);
static std::vector<u8> buildMeshBlob(const MeshletMesh &mesh);
static u64 placeSection(u64 sizeBytes, u64 *pCursorBytes);
static void printStats(const char *pOutput, const MeshletMesh &mesh, usize blobSizeBytes);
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

static std::vector<u8> buildMeshBlob(const MeshletMesh &mesh)
{
    const u64 verticesSizeBytes = mesh.vertices.size() * sizeof(GpuVertex);
    const u64 meshletVerticesSizeBytes = mesh.meshletVertices.size() * sizeof(u32);
    const u64 meshletTrianglesSizeBytes = mesh.meshletTriangles.size() * sizeof(u32);
    const u64 meshletsSizeBytes = mesh.meshlets.size() * sizeof(GpuMeshlet);

    AssetMeshHeader header{};
    u64 cursorBytes = sizeof(AssetMeshHeader);
    header.verticesOffsetBytes = placeSection(verticesSizeBytes, &cursorBytes);
    header.meshletVerticesOffsetBytes = placeSection(meshletVerticesSizeBytes, &cursorBytes);
    header.meshletTrianglesOffsetBytes = placeSection(meshletTrianglesSizeBytes, &cursorBytes);
    header.meshletsOffsetBytes = placeSection(meshletsSizeBytes, &cursorBytes);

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

    std::vector<u8> blob(cursorBytes);
    memcpy(blob.data(), &header, sizeof(AssetMeshHeader));
    memcpy(blob.data() + header.verticesOffsetBytes, mesh.vertices.data(), verticesSizeBytes);
    memcpy(blob.data() + header.meshletVerticesOffsetBytes, mesh.meshletVertices.data(), meshletVerticesSizeBytes);
    memcpy(blob.data() + header.meshletTrianglesOffsetBytes, mesh.meshletTriangles.data(), meshletTrianglesSizeBytes);
    memcpy(blob.data() + header.meshletsOffsetBytes, mesh.meshlets.data(), meshletsSizeBytes);
    return blob;
}

static u64 placeSection(u64 sizeBytes, u64 *pCursorBytes)
{
    const u64 offsetBytes = alignUp64(*pCursorBytes, AssetGpuAlignmentBytes);
    *pCursorBytes = offsetBytes + sizeBytes;
    return offsetBytes;
}

static void printStats(const char *pOutput, const MeshletMesh &mesh, usize blobSizeBytes)
{
    const f64 meshletCount = static_cast<f64>(mesh.meshlets.size());
    printf("%s: %zu vertices, %zu triangles, %zu meshlets (avg %.1f vertices, %.1f triangles), %.2f MiB\n",
           pOutput, mesh.vertices.size(), mesh.meshletTriangles.size(), mesh.meshlets.size(),
           static_cast<f64>(mesh.meshletVertices.size()) / meshletCount,
           static_cast<f64>(mesh.meshletTriangles.size()) / meshletCount,
           static_cast<f64>(blobSizeBytes) / (1024.0 * 1024.0));
}

static void printUsage()
{
    fprintf(stderr, "Usage: meshcook --input <file.obj> --output <file.meshbin> [--stats]\n");
}
