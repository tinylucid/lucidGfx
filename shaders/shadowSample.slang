#include "shaders/shadowCommon.slang"

static const float MinShadowBias = 0.001f;
static const float ShadowDepthBias = 1.5f / 65535.0f; // Rounding of 16-bit depth.

struct ShadowReceiver
{
    float3 position; // Camera-relative.
    float3 normal;   // Of the triangle, on the side of the camera.
};

// Part of the light that arrives, averaged over 3x3 texels around the point. The depth to compare with each texel
// follows from the plane of the triangle, so that a surface does not shadow itself and hardly needs a bias.
static float sampleShadow(GpuMeshPassParams *pParams, uint lightIndex, GpuLight light, ShadowReceiver receiver)
{
    float3 fromLight = receiver.position - light.positionAndRange.xyz;
    float planeDistance = -dot(receiver.normal, fromLight);
    if (planeDistance <= 0.0f)
    {
        return 0.0f;
    }

    uint face = findFace(fromLight);
    float3 position = toFaceSpace(face, fromLight);
    float3 normal = toFaceSpace(face, receiver.normal);
    float faceScale = getFaceScale(pParams);
    float faceSize = float(pParams->shadowFaceSize);
    float2 facePosition = position.xy / position.z;
    float2 texel = ((facePosition * (faceScale * 0.5f)) + 0.5f) * faceSize;
    float2 corner = floor(texel - 0.5f);
    float2 fraction = (texel - 0.5f) - corner;

    // The simplified triangles here and in the shadow map may both be off by their LOD error.
    float texelWidth = (2.0f * position.z) / (faceScale * faceSize);
    float bias = (texelWidth * GpuShadowLodErrorTexels) + (length(receiver.position) * pParams->lodErrorPerDistance) +
                 MinShadowBias;
    float biasedDistance = max(planeDistance - bias, planeDistance * 0.5f);

    // 1 / z of a plane is linear on the face. Never going beyond the depth of the point itself keeps whatever is behind
    // a steep triangle from shadowing it.
    float nearPlaneDistance = getShadowNearPlane(light);
    float2 slope = (-normal.xy * nearPlaneDistance) / biasedDistance;
    float depthAtCenter = (-normal.z * nearPlaneDistance) / biasedDistance;
    float pointDepth = nearPlaneDistance / position.z;

    Texture2D<float> atlas = ResourceDescriptorHeap[pParams->shadowTextureIndex];
    SamplerState pointSampler = SamplerDescriptorHeap[GpuSamplerPoint];
    float2 atlasSize = float2(pParams->shadowAtlasWidth, pParams->shadowAtlasHeight);
    float2 origin = float2(getFaceOrigin(pParams, lightIndex, face));
    float texelToFace = 2.0f / (faceSize * faceScale);
    float4 weightsX = float4(1.0f - fraction.x, 1.0f, 1.0f, fraction.x);
    float4 weightsY = float4(1.0f - fraction.y, 1.0f, 1.0f, fraction.y);
    float visibility = 0.0f;
    for (uint i = 0u; i < 4u; i++)
    {
        // Gathers 2x2 texels around a texel corner, in the order (0, 1), (1, 1), (1, 0), (0, 0).
        uint2 block = uint2(i & 1u, i >> 1u) * 2u;
        float2 blockCorner = corner + float2(block);
        float4 depths = atlas.Gather(pointSampler, (origin + blockCorner) / atlasSize);
        float2 first = ((blockCorner - 0.5f) - (faceSize * 0.5f)) * texelToFace;
        float4 offsetsX = first.x + (float4(0.0f, 1.0f, 1.0f, 0.0f) * texelToFace);
        float4 offsetsY = first.y + (float4(1.0f, 1.0f, 0.0f, 0.0f) * texelToFace);
        float4 planeDepths = depthAtCenter + (slope.x * offsetsX) + (slope.y * offsetsY);
        float4 isLit = select(depths <= (max(planeDepths, pointDepth) + ShadowDepthBias), float4(1.0f), float4(0.0f));
        float4 weights = float4(weightsX[block.x], weightsX[block.x + 1u], weightsX[block.x + 1u], weightsX[block.x]) *
                         float4(weightsY[block.y + 1u], weightsY[block.y + 1u], weightsY[block.y], weightsY[block.y]);
        visibility += dot(isLit, weights);
    }
    return visibility / 9.0f;
}
