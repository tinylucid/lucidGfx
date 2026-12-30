#include "meshcook/meshletBuild.h"

#include <meshoptimizer.h>
#include <stddef.h>

#define CLUSTERLOD_IMPLEMENTATION
#include <clusterlod.h>


// Weight of a unit normal difference against a position error during simplification, as in meshoptimizer's own demo.
static constexpr f32 NormalWeight = 0.5f;

static void buildLodMeshlets(const IndexedMesh &mesh, MeshletMesh *pOutMesh);
static clodConfig makeLodConfig();
static u32 addLodGroup(const IndexedMesh &mesh, const clodGroup &group, const clodCluster *pClusters,
                       usize clusterCount, MeshletMesh *pOutMesh);
static void addMeshlet(const IndexedMesh &mesh, const clodCluster &cluster, MeshletMesh *pOutMesh);
static u32 packNormalCone(const meshopt_Bounds &bounds);
static void reorderVerticesForFetch(const IndexedMesh &mesh, MeshletMesh *pOutMesh);

void meshletBuild(const IndexedMesh &mesh, MeshletMesh *pOutMesh)
{
    buildLodMeshlets(mesh, pOutMesh);
    reorderVerticesForFetch(mesh, pOutMesh);

    const meshopt_Bounds bounds = meshopt_computeSphereBounds(&pOutMesh->vertices[0].positionX,
                                                              pOutMesh->vertices.size(), sizeof(GpuVertex),
                                                              nullptr, 0u);
    pOutMesh->boundsCenter[0] = bounds.center[0];
    pOutMesh->boundsCenter[1] = bounds.center[1];
    pOutMesh->boundsCenter[2] = bounds.center[2];
    pOutMesh->boundsRadius = bounds.radius;
}

static void buildLodMeshlets(const IndexedMesh &mesh, MeshletMesh *pOutMesh)
{
    // The attributes are all floats of GpuVertex, so that both texture coordinates can be protected although they are
    // not adjacent. Attributes with zero weight do not affect simplification.
    const f32 attributeWeights[] = { 0.0f, 0.0f, 0.0f, 0.0f, NormalWeight, NormalWeight, NormalWeight, 0.0f };
    const u32 texCoordMask = (1u << (offsetof(GpuVertex, texCoordU) / sizeof(f32))) |
                             (1u << (offsetof(GpuVertex, texCoordV) / sizeof(f32)));
    static_assert(sizeof(attributeWeights) == sizeof(GpuVertex), "Every float of GpuVertex needs a weight.");
    static_assert(offsetof(GpuVertex, normalX) == (4u * sizeof(f32)), "The weights must match the normal.");

    clodMesh source{};
    source.indices = mesh.indices.data();
    source.index_count = mesh.indices.size();
    source.vertex_count = mesh.vertices.size();
    source.vertex_positions = &mesh.vertices[0].positionX;
    source.vertex_positions_stride = sizeof(GpuVertex);
    source.vertex_attributes = &mesh.vertices[0].positionX;
    source.vertex_attributes_stride = sizeof(GpuVertex);
    source.attribute_weights = attributeWeights;
    source.attribute_count = ARRAY_COUNT(attributeWeights);
    source.attribute_protect_mask = texCoordMask;

    clodBuild(makeLodConfig(), source,
              [&](const clodGroup &group, const clodCluster *pClusters, usize clusterCount) -> int
              {
                  return static_cast<int>(addLodGroup(mesh, group, pClusters, clusterCount, pOutMesh));
              });
}

static clodConfig makeLodConfig()
{
    clodConfig config = clodDefaultConfig(GpuMeshletMaxTriangles);
    config.max_vertices = GpuMeshletMaxVertices;

    // The fallback ignores normals and texture coordinates and does not report the damage as an error, so it smears
    // textured walls. Groups that cannot be simplified otherwise stay as they are.
    config.simplify_fallback_sloppy = false;
    return config;
}

// Returns the index of the new group, which clusterlod passes on to the clusters simplified from it.
static u32 addLodGroup(const IndexedMesh &mesh, const clodGroup &group, const clodCluster *pClusters,
                       usize clusterCount, MeshletMesh *pOutMesh)
{
    const u32 groupIndex = static_cast<u32>(pOutMesh->lodGroups.size());

    GpuLodGroup lodGroup{};
    lodGroup.boundsCenterX = group.simplified.center[0];
    lodGroup.boundsCenterY = group.simplified.center[1];
    lodGroup.boundsCenterZ = group.simplified.center[2];
    lodGroup.boundsRadius = group.simplified.radius;
    lodGroup.error = group.simplified.error;
    lodGroup.lodLevel = static_cast<u32>(group.depth);
    lodGroup.firstMeshlet = static_cast<u32>(pOutMesh->meshlets.size());
    lodGroup.meshletCount = static_cast<u32>(clusterCount);
    pOutMesh->lodGroups.push_back(lodGroup);

    for (usize i = 0u; i < clusterCount; i += 1u)
    {
        GpuClusterLod clusterLod{};
        clusterLod.groupIndex = groupIndex;
        clusterLod.refinedGroupIndex = (pClusters[i].refined < 0) ? GpuInvalidLodGroup
                                                                  : static_cast<u32>(pClusters[i].refined);
        pOutMesh->clusterLods.push_back(clusterLod);
        addMeshlet(mesh, pClusters[i], pOutMesh);
    }
    return groupIndex;
}

static void addMeshlet(const IndexedMesh &mesh, const clodCluster &cluster, MeshletMesh *pOutMesh)
{
    u32 vertices[GpuMeshletMaxVertices];
    u8 localIndices[GpuMeshletMaxTriangles * 3u];
    const usize vertexCount = clodLocalIndices(vertices, localIndices, cluster.indices, cluster.index_count);
    const usize triangleCount = cluster.index_count / 3u;

    // clodCluster::bounds covers the whole group, which is too loose for culling.
    const meshopt_Bounds bounds = meshopt_computeMeshletBounds(vertices, localIndices, triangleCount,
                                                               &mesh.vertices[0].positionX, mesh.vertices.size(),
                                                               sizeof(GpuVertex));

    GpuMeshlet meshlet{};
    meshlet.boundsCenterX = bounds.center[0];
    meshlet.boundsCenterY = bounds.center[1];
    meshlet.boundsCenterZ = bounds.center[2];
    meshlet.boundsRadius = bounds.radius;
    meshlet.vertexOffset = static_cast<u32>(pOutMesh->meshletVertices.size());
    meshlet.triangleOffset = static_cast<u32>(pOutMesh->meshletTriangles.size());
    meshlet.vertexAndTriCount = gpuPackMeshletCounts(static_cast<u32>(vertexCount), static_cast<u32>(triangleCount));
    meshlet.coneAxisAndCutoff = packNormalCone(bounds);
    pOutMesh->meshlets.push_back(meshlet);

    pOutMesh->meshletVertices.insert(pOutMesh->meshletVertices.end(), vertices, vertices + vertexCount);
    for (usize i = 0u; i < triangleCount; i += 1u)
    {
        const u8 *pTriangle = localIndices + (i * 3u);
        pOutMesh->meshletTriangles.push_back(gpuPackMeshletTriangle(pTriangle[0], pTriangle[1], pTriangle[2]));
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
