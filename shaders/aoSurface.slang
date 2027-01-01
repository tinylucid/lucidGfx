#include "shaders/aoCommon.slang"
#include "shaders/surface.slang"

// Writes the normals and the linear depth of the visible surfaces, and the mips of the latter.

static float3 loadViewNormal(GpuAmbientOcclusionParams *pAmbient, uint2 pixel, uint visibility)
{
    GpuMeshPassParams *pParams = pAmbient->meshPassBda;
    GpuVisibleCluster cluster = pParams->visibleClustersBda[gpuGetVisibilityCluster(visibility)];
    GpuMeshData mesh = *cluster.groupBda;
    GpuMeshlet meshlet = mesh.meshletsBda[cluster.localClusterIndex];
    float3x4 localToRelative = loadLocalToRelative(pParams->instancesBda[cluster.instanceId]);
    uint3 localIndices = loadMeshletTriangle(mesh, meshlet, gpuGetVisibilityTriangle(visibility));
    SurfaceVertex vertices[3];
    vertices[0] = loadSurfaceVertex(mesh, meshlet, localToRelative, localIndices.x);
    vertices[1] = loadSurfaceVertex(mesh, meshlet, localToRelative, localIndices.y);
    vertices[2] = loadSurfaceVertex(mesh, meshlet, localToRelative, localIndices.z);

    float2 pixelCenter = float2(pixel) + 0.5f;
    float3 rayDirection = (pParams->pixelToRelative[0].xyz * pixelCenter.x) +
                          (pParams->pixelToRelative[1].xyz * pixelCenter.y) + pParams->pixelToRelative[2].xyz;
    float3 barycentrics = computeBarycentrics(rayDirection, vertices[0].position, vertices[1].position,
                                              vertices[2].position);
    float3 normal = (vertices[0].normal * barycentrics.x) + (vertices[1].normal * barycentrics.y) +
                    (vertices[2].normal * barycentrics.z);
    float3 triangleNormal = cross(vertices[1].position - vertices[0].position,
                                  vertices[2].position - vertices[0].position);
    bool isTriangleFlipped = dot(triangleNormal, rayDirection) > 0.0f;
    bool isNormalFlipped = (dot(normal, triangleNormal) < 0.0f) != isTriangleFlipped;
    normal = isNormalFlipped ? -normal : normal;
    return normalize(float3(dot(pAmbient->viewRight.xyz, normal), dot(pAmbient->viewUp.xyz, normal),
                            dot(pAmbient->viewBackward.xyz, normal)));
}

[shader("compute")]
[numthreads(8, 8, 1)]
void surfaceMain(uint2 pixel : SV_DispatchThreadID, uniform GpuAmbientOcclusionParams *pParams)
{
    uint2 extent = uint2(pParams->viewportWidth, pParams->viewportHeight);
    if (any(pixel >= extent))
    {
        return;
    }

    Texture2D<uint> visibilityTexture = ResourceDescriptorHeap[pParams->visibilityTextureIndex];
    uint visibility = visibilityTexture[pixel];
    uint surface = 0u;
    if (visibility != GpuInvalidVisibility)
    {
        Texture2D<float> depthTexture = ResourceDescriptorHeap[pParams->depthTextureIndex];
        float3 normal = loadViewNormal(pParams, pixel, visibility);
        RWTexture2D<uint> normalImage = ResourceDescriptorHeap[pParams->normalImageIndex];
        normalImage[pixel] = packNormal(normal);
        surface = packSurface(pParams->nearPlaneDistance / depthTexture[pixel], normal);
    }

    // Each texel of a mip is a copy of one in the mip below. Alternating between those avoids a bias to one side.
    uint2 texel = pixel;
    for (uint mip = 0u; mip < pParams->surfaceMipCount; mip++)
    {
        RWTexture2D<uint> mipImage = ResourceDescriptorHeap[pParams->surfaceImageIndex + mip];
        mipImage[texel] = surface;
        uint2 nextTexel = texel >> 1u;
        extent = max(extent >> 1u, 1u);
        if (any(((texel ^ nextTexel.yx) & 1u) != 0u) || any(nextTexel >= extent))
        {
            return;
        }
        texel = nextTexel;
    }
}
