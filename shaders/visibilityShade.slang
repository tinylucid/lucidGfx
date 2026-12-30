#include "shaders/meshCommon.slang"

struct RelativeVertex
{
    float3 position;
    float3 normal;
};

static const float3 BackgroundColor = float3(0.06f, 0.08f, 0.12f);

static float3 hashColor(uint value)
{
    uint hash = value * 2654435761u;
    hash ^= hash >> 15u;
    hash *= 2246822519u;
    hash ^= hash >> 13u;
    return float3(uint3(hash, hash >> 8u, hash >> 16u) & 0xFFu) / 255.0f;
}

// Intersects the view ray with the triangle's plane. Unlike projecting the vertices, this needs no divide by w, so
// triangles that cross the near plane work too.
static float3 computeBarycentrics(float3 rayDirection, float3 position0, float3 position1, float3 position2)
{
    float3 edge1 = position1 - position0;
    float3 edge2 = position2 - position0;
    float3 p = cross(rayDirection, edge2);
    float3 q = cross(-position0, edge1);
    float invDeterminant = 1.0f / dot(edge1, p);
    float bary1 = dot(-position0, p) * invDeterminant;
    float bary2 = dot(rayDirection, q) * invDeterminant;
    return float3(1.0f - bary1 - bary2, bary1, bary2);
}

static RelativeVertex loadRelativeVertex(GpuMeshData mesh, GpuMeshlet meshlet, float3x4 localToRelative,
                                         uint localIndex)
{
    GpuVertex vertex = loadMeshletVertex(mesh, meshlet, localIndex);
    RelativeVertex result;
    result.position = mul(localToRelative, float4(vertex.positionX, vertex.positionY, vertex.positionZ, 1.0f));
    result.normal = mul(localToRelative, float4(vertex.normalX, vertex.normalY, vertex.normalZ, 0.0f));
    return result;
}

static float3 getLodLevelColor(GpuMeshData mesh, uint meshletIndex)
{
    GpuLodGroup group = mesh.lodGroupsBda[mesh.clusterLodsBda[meshletIndex].groupIndex];
    return unpackUnorm4x8ToFloat(GpuLodLevelColors[group.lodLevel % GpuLodLevelColorCount]).rgb;
}

static float3 shadeCluster(GpuMeshPassParams *pParams, uint2 pixel, uint2 visibility)
{
    GpuVisibleCluster cluster = pParams->visibleClustersBda[visibility.x];
    if (pParams->shadingMode == GpuShadingModeMeshletId)
    {
        return hashColor(cluster.localClusterIndex);
    }
    if (pParams->shadingMode == GpuShadingModeTriangleId)
    {
        return hashColor((cluster.localClusterIndex * GpuMeshletMaxTriangles) + visibility.y);
    }

    if (pParams->shadingMode == GpuShadingModeMaterialId)
    {
        return hashColor(cluster.materialId);
    }

    GpuMeshData mesh = *cluster.groupBda;
    GpuMeshlet meshlet = mesh.meshletsBda[cluster.localClusterIndex];
    GpuInstanceData instance = pParams->instancesBda[cluster.instanceId];
    float3x4 localToRelative = loadLocalToRelative(instance);
    uint3 localIndices = loadMeshletTriangle(mesh, meshlet, visibility.y);

    RelativeVertex vertex0 = loadRelativeVertex(mesh, meshlet, localToRelative, localIndices.x);
    RelativeVertex vertex1 = loadRelativeVertex(mesh, meshlet, localToRelative, localIndices.y);
    RelativeVertex vertex2 = loadRelativeVertex(mesh, meshlet, localToRelative, localIndices.z);

    float2 pixelCenter = float2(pixel) + 0.5f;
    float3 rayDirection = (pParams->pixelToRelative[0].xyz * pixelCenter.x) +
                          (pParams->pixelToRelative[1].xyz * pixelCenter.y) +
                          pParams->pixelToRelative[2].xyz;
    float3 barycentrics = computeBarycentrics(rayDirection, vertex0.position, vertex1.position, vertex2.position);
    float3 normal = normalize((vertex0.normal * barycentrics.x) + (vertex1.normal * barycentrics.y) +
                              (vertex2.normal * barycentrics.z));
    bool isDoubleSided = (instance.flags & GpuInstanceFlagDoubleSided) != 0u;
    normal = (isDoubleSided && (dot(normal, rayDirection) > 0.0f)) ? -normal : normal;
    if (pParams->shadingMode == GpuShadingModeNormal)
    {
        return (normal * 0.5f) + 0.5f;
    }

    const float3 lightDirection = normalize(float3(0.4f, 0.6f, 0.7f));
    float3 albedo = (pParams->shadingMode == GpuShadingModeLodLevel) ? getLodLevelColor(mesh, cluster.localClusterIndex)
                                                                      : float3(0.5f);
    return albedo * (0.08f + (0.92f * saturate(dot(normal, lightDirection))));
}

// Bright is near. Logarithmic, as reverse-Z depth is inversely proportional to the distance.
static float3 showDepthPyramid(GpuMeshPassParams *pParams, uint2 pixel)
{
    Texture2D<float> pyramid = ResourceDescriptorHeap[pParams->pyramidTextureIndex];
    uint mip = min(pParams->debugPyramidMip, pParams->pyramidMipCount - 1u);
    float depth = pyramid.Load(int3(pixel >> (mip + GpuPyramidFirstShift), mip));
    return (depth > 0.0f) ? float3(saturate(1.0f + (log2(depth) / 16.0f))) : float3(0.0f);
}

[shader("compute")]
[numthreads(GpuShadeTileSize, GpuShadeTileSize, 1)]
void shadeMain(uint2 pixel : SV_DispatchThreadID, uniform GpuMeshPassParams *pParams)
{
    if ((pixel.x >= pParams->viewportWidth) || (pixel.y >= pParams->viewportHeight))
    {
        return;
    }

    Texture2D<uint2> visibilityTexture = ResourceDescriptorHeap[pParams->visibilityTextureIndex];
    RWTexture2D<float4> outputTexture = ResourceDescriptorHeap[pParams->outputTextureIndex];
    uint2 visibility = visibilityTexture[pixel];
    float3 color = (visibility.x == GpuInvalidCluster) ? BackgroundColor : shadeCluster(pParams, pixel, visibility);
    if ((pParams->shadingMode == GpuShadingModeDepthPyramid) && (pParams->pyramidMipCount > 0u))
    {
        color = showDepthPyramid(pParams, pixel);
    }
    outputTexture[pixel] = float4(color, 1.0f);
}
