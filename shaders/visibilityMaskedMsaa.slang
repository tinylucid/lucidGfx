#include "shaders/multisampling.slang"

// Like the fragment shader of visibilityMasked.slang, but tests the alpha at every sample. That makes the edges of
// leaves as smooth as those of triangles, without running once per sample.

struct VertexOutput
{
    float4 position : SV_Position;
    float2 texCoord : TEXCOORD0;
    nointerpolation uint clusterIndex : TEXCOORD1;
};

struct FragmentOutput
{
    uint visibility : SV_Target0;
    uint coverage : SV_Coverage;
};

// Bits of the samples that are not cut out. The constant count lets the compiler unroll the loop, so that no sample has
// to wait for another.
static uint testAlpha<let SampleCount : int>(GpuMaterial material, float2 texCoord, float2 gradientX, float2 gradientY)
{
    Texture2D<float4> diffuseTexture = ResourceDescriptorHeap[NonUniformResourceIndex(material.diffuseTextureIndex)];
    SamplerState materialSampler = SamplerDescriptorHeap[GpuSamplerMaterial];
    uint coverage = 0u;
    [ForceUnroll]
    for (int i = 0; i < SampleCount; i++)
    {
        float2 position = getSamplePosition(uint(SampleCount), uint(i));
        float2 sampleCoord = texCoord + (gradientX * position.x) + (gradientY * position.y);
        float alpha = diffuseTexture.SampleGrad(materialSampler, sampleCoord, gradientX, gradientY).a;
        coverage |= ((alpha * material.diffuseAndAlpha.w) >= material.alphaCutoff) ? (1u << uint(i)) : 0u;
    }
    return coverage;
}

[shader("fragment")]
FragmentOutput fragmentMain(VertexOutput input, uint triangleIndex : SV_PrimitiveID,
                            uniform GpuMeshPassParams *pParams)
{
    GpuMaterial material = pParams->materialsBda[pParams->visibleClustersBda[input.clusterIndex].materialId];
    float2 gradientX = ddx(input.texCoord);
    float2 gradientY = ddy(input.texCoord);
    uint coverage = 0u;
    switch (pParams->sampleCount)
    {
        case 2u:
            coverage = testAlpha<2>(material, input.texCoord, gradientX, gradientY);
            break;
        case 4u:
            coverage = testAlpha<4>(material, input.texCoord, gradientX, gradientY);
            break;
        default:
            coverage = testAlpha<8>(material, input.texCoord, gradientX, gradientY);
            break;
    }
    if (coverage == 0u)
    {
        discard;
    }

    FragmentOutput output;
    output.visibility = gpuPackVisibility(input.clusterIndex, triangleIndex);
    output.coverage = coverage;
    return output;
}
