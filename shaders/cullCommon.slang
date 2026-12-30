#include "shaders/meshCommon.slang"

static bool isInsideFrustum(GpuMeshPassParams *pParams, float3 center, float radius)
{
    bool isInside = true;
    for (uint i = 0u; i < 5u; i += 1u)
    {
        isInside = isInside && (dot(pParams->frustumPlanes[i], float4(center, 1.0f)) >= -radius);
    }
    return isInside;
}

static float3 loadMeshletCenter(GpuMeshlet meshlet, float3x4 localToRelative)
{
    float3 localCenter = float3(meshlet.boundsCenterX, meshlet.boundsCenterY, meshlet.boundsCenterZ);
    return mul(localToRelative, float4(localCenter, 1.0f));
}

// Range of tangents under which a camera sees a sphere along one axis. The sphere must be in front of the camera.
static float2 projectSphere(float center, float distance, float radius)
{
    float tangentLength = sqrt((center * center) + (distance * distance) - (radius * radius));
    float smallest = ((tangentLength * center) - (distance * radius)) /
                     ((tangentLength * distance) + (center * radius));
    float largest = ((tangentLength * center) + (distance * radius)) /
                    ((tangentLength * distance) - (center * radius));
    return float2(smallest, largest);
}

// True if everything in the sphere is behind the depth pyramid of the given view. Also true if the sphere is outside of
// that view, where the pyramid cannot tell.
static bool isOccluded(GpuMeshPassParams *pParams, GpuOcclusionView view, float3 center, float radius)
{
    float3 viewCenter = center + view.cameraOffset.xyz;
    float distance = dot(viewCenter, view.forward.xyz);
    float nearestDistance = distance - radius;
    if (nearestDistance <= view.forward.w)
    {
        return false;
    }

    float2 rangeX = projectSphere(dot(viewCenter, view.right.xyz), distance, radius) * view.right.w;
    float2 rangeY = projectSphere(dot(viewCenter, view.down.xyz), distance, radius) * view.down.w;
    int2 viewport = int2(pParams->viewportWidth, pParams->viewportHeight);
    float2 smallest = ((float2(rangeX.x, rangeY.x) * 0.5f) + 0.5f) * float2(viewport);
    float2 largest = ((float2(rangeX.y, rangeY.y) * 0.5f) + 0.5f) * float2(viewport);
    if (any(largest < 0.0f) || any(smallest >= float2(viewport)))
    {
        return true;
    }

    // The finest mip in which at most 2x2 texels cover the sphere.
    uint2 firstPixel = uint2(clamp(int2(floor(max(smallest, 0.0f))), int2(0), viewport - 1));
    uint2 lastPixel = uint2(clamp(int2(floor(min(largest, float2(viewport)))), int2(0), viewport - 1));
    uint2 size = lastPixel - firstPixel;
    uint shift = max(firstbithigh(max(max(size.x, size.y), 1u)), GpuPyramidFirstShift);
    if (any(((lastPixel >> shift) - (firstPixel >> shift)) > 1u))
    {
        shift += 1u;
    }
    uint mip = shift - GpuPyramidFirstShift;
    if (mip >= pParams->pyramidMipCount)
    {
        return false;
    }

    Texture2D<float> pyramid = ResourceDescriptorHeap[pParams->pyramidTextureIndex];
    uint2 first = firstPixel >> shift;
    uint2 last = lastPixel >> shift;
    float farthestDepth = min(min(pyramid.Load(int3(first.x, first.y, mip)), pyramid.Load(int3(last.x, first.y, mip))),
                              min(pyramid.Load(int3(first.x, last.y, mip)), pyramid.Load(int3(last.x, last.y, mip))));
    float nearestDepth = view.forward.w / nearestDistance;
    return nearestDepth < farthestDepth;
}

// Must be called by all lanes, with the same phase and bin. One atomic per wave and counter keeps contention on the
// shared counters low.
static void appendVisibleClusters(GpuMeshPassParams *pParams, uint phase, uint bin, bool isVisible, uint triangleCount,
                                  GpuInstanceData instance, uint instanceId, uint meshletIndex)
{
    uint waveCount = WaveActiveCountBits(isVisible);
    uint waveOffset = WavePrefixCountBits(isVisible);
    uint waveTriangleCount = WaveActiveSum(isVisible ? triangleCount : 0u);
    if (waveCount == 0u)
    {
        return;
    }

    // The second phase continues the range of the bin where the first one has stopped.
    GpuCullingState *pState = pParams->cullingStateBda;
    uint drawIndex = (phase * GpuCullBinCount) + bin;
    uint firstCluster = pState->drawArgs[bin].firstCluster;
    if (phase > 0u)
    {
        firstCluster += pState->drawArgs[bin].clusterCount;
    }

    uint drawOffset = 0u;
    if (WaveIsFirstLane())
    {
        InterlockedAdd(pState->drawArgs[drawIndex].clusterCount, waveCount, drawOffset);
        InterlockedAdd(pState->drawArgs[drawIndex].triangleCount, waveTriangleCount);
        InterlockedMax(pState->drawArgs[drawIndex].groupCountY,
                       (drawOffset + waveCount + GpuClusterGridWidth - 1u) / GpuClusterGridWidth);
        InterlockedMax(pState->drawArgs[drawIndex].firstCluster, firstCluster);
    }
    drawOffset = WaveReadLaneFirst(drawOffset);

    if (isVisible)
    {
        GpuVisibleCluster cluster = {};
        cluster.groupBda = instance.meshBda;
        cluster.instanceId = instanceId;
        cluster.localClusterIndex = meshletIndex;
        cluster.materialId = instance.materialId;
        pParams->visibleClustersBda[firstCluster + drawOffset + waveOffset] = cluster;
    }
}

// Must be called by all lanes.
static void appendRetestClusters(GpuMeshPassParams *pParams, bool needsRetest, uint instanceId, uint meshletIndex)
{
    uint waveCount = WaveActiveCountBits(needsRetest);
    uint waveOffset = WavePrefixCountBits(needsRetest);
    if (waveCount == 0u)
    {
        return;
    }

    GpuCullingState *pState = pParams->cullingStateBda;
    uint listOffset = 0u;
    if (WaveIsFirstLane())
    {
        InterlockedAdd(pState->retestClusterCount, waveCount, listOffset);
        InterlockedMax(pState->retestGroupCountX,
                       (listOffset + waveCount + GpuCullGroupSize - 1u) / GpuCullGroupSize);
    }
    listOffset = WaveReadLaneFirst(listOffset);

    if (needsRetest)
    {
        GpuRetestCluster cluster;
        cluster.instanceId = instanceId;
        cluster.meshletIndex = meshletIndex;
        pParams->retestClustersBda[listOffset + waveOffset] = cluster;
    }
}
