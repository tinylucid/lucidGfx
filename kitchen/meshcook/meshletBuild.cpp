#include "meshcook/meshletBuild.h"

#include <meshoptimizer.h>


// Trades cluster compactness for tighter normal cones. Measured on dense sculpts against 0.0: 0.5 leaves 3-4% fewer
// vertices after cone culling for ~4% larger bounds, while 1.0 culls about as well but inflates bounds by ~60%.
static constexpr f32 MeshletConeWeight = 0.5f;

static void buildMeshlets(const IndexedMesh &mesh, MeshletMesh *pOutMesh);
static u32 packNormalCone(const meshopt_Bounds &bounds);
static void reorderVerticesForFetch(const IndexedMesh &mesh, MeshletMesh *pOutMesh);

void meshletBuild(const IndexedMesh &mesh, MeshletMesh *pOutMesh)
{
    buildMeshlets(mesh, pOutMesh);
    reorderVerticesForFetch(mesh, pOutMesh);

    const meshopt_Bounds bounds = meshopt_computeSphereBounds(&pOutMesh->vertices[0].positionX,
                                                              pOutMesh->vertices.size(), sizeof(GpuVertex),
                                                              nullptr, 0u);
    pOutMesh->boundsCenter[0] = bounds.center[0];
    pOutMesh->boundsCenter[1] = bounds.center[1];
    pOutMesh->boundsCenter[2] = bounds.center[2];
    pOutMesh->boundsRadius = bounds.radius;
}

static void buildMeshlets(const IndexedMesh &mesh, MeshletMesh *pOutMesh)
{
    const usize indexCount = mesh.indices.size();
    const f32 *pPositions = &mesh.vertices[0].positionX;

    std::vector<meshopt_Meshlet> meshlets(meshopt_buildMeshletsBound(indexCount, GpuMeshletMaxVertices,
                                                                     GpuMeshletMaxTriangles));
    std::vector<u8> localIndices(indexCount);
    pOutMesh->meshletVertices.resize(indexCount);
    const usize meshletCount = meshopt_buildMeshlets(meshlets.data(), pOutMesh->meshletVertices.data(),
                                                     localIndices.data(), mesh.indices.data(), indexCount, pPositions,
                                                     mesh.vertices.size(), sizeof(GpuVertex), GpuMeshletMaxVertices,
                                                     GpuMeshletMaxTriangles, MeshletConeWeight);

    const meshopt_Meshlet &lastMeshlet = meshlets[meshletCount - 1u];
    pOutMesh->meshletVertices.resize(lastMeshlet.vertex_offset + lastMeshlet.vertex_count);
    pOutMesh->meshletTriangles.reserve(indexCount / 3u);
    pOutMesh->meshlets.reserve(meshletCount);

    for (usize i = 0u; i < meshletCount; i += 1u)
    {
        const meshopt_Meshlet &source = meshlets[i];
        u32 *pVertices = &pOutMesh->meshletVertices[source.vertex_offset];
        u8 *pIndices = &localIndices[source.triangle_offset];
        meshopt_optimizeMeshlet(pVertices, pIndices, source.triangle_count, source.vertex_count);
        const meshopt_Bounds bounds = meshopt_computeMeshletBounds(pVertices, pIndices, source.triangle_count,
                                                                   pPositions, mesh.vertices.size(),
                                                                   sizeof(GpuVertex));

        GpuMeshlet meshlet{};
        meshlet.boundsCenterX = bounds.center[0];
        meshlet.boundsCenterY = bounds.center[1];
        meshlet.boundsCenterZ = bounds.center[2];
        meshlet.boundsRadius = bounds.radius;
        meshlet.vertexOffset = source.vertex_offset;
        meshlet.triangleOffset = static_cast<u32>(pOutMesh->meshletTriangles.size());
        meshlet.vertexAndTriCount = gpuPackMeshletCounts(source.vertex_count, source.triangle_count);
        meshlet.coneAxisAndCutoff = packNormalCone(bounds);
        pOutMesh->meshlets.push_back(meshlet);

        for (u32 j = 0u; j < source.triangle_count; j += 1u)
        {
            const u8 *pTriangle = pIndices + (j * 3u);
            pOutMesh->meshletTriangles.push_back(gpuPackMeshletTriangle(pTriangle[0], pTriangle[1], pTriangle[2]));
        }
    }
}

static u32 packNormalCone(const meshopt_Bounds &bounds)
{
    const u32 axisX = static_cast<u8>(bounds.cone_axis_s8[0]);
    const u32 axisY = static_cast<u8>(bounds.cone_axis_s8[1]);
    const u32 axisZ = static_cast<u8>(bounds.cone_axis_s8[2]);
    const u32 cutoff = static_cast<u8>(bounds.cone_cutoff_s8);
    return axisX | (axisY << 8u) | (axisZ << 16u) | (cutoff << 24u);
}

// Stores vertices in the order meshlets first reference them, so each meshlet reads a mostly contiguous range.
static void reorderVerticesForFetch(const IndexedMesh &mesh, MeshletMesh *pOutMesh)
{
    std::vector<u32> remap(mesh.vertices.size());
    const usize vertexCount = meshopt_optimizeVertexFetchRemap(remap.data(), pOutMesh->meshletVertices.data(),
                                                               pOutMesh->meshletVertices.size(),
                                                               mesh.vertices.size());
    pOutMesh->vertices.resize(vertexCount);
    meshopt_remapVertexBuffer(pOutMesh->vertices.data(), mesh.vertices.data(), mesh.vertices.size(),
                              sizeof(GpuVertex), remap.data());
    for (u32 &vertexIndex : pOutMesh->meshletVertices)
    {
        vertexIndex = remap[vertexIndex];
    }
}
