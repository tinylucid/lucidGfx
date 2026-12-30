struct VertexOutput
{
    float4 position : SV_Position;
    float3 color : COLOR0;
};

[shader("vertex")]
VertexOutput vertexMain(uint vertexIndex : SV_VulkanVertexID)
{
    VertexOutput output;
    if (vertexIndex == 0u)
    {
        output.position = float4(0.0f, -0.5f, 0.0f, 1.0f);
        output.color = float3(1.0f, 0.0f, 0.0f);
    }
    else if (vertexIndex == 1u)
    {
        output.position = float4(0.5f, 0.5f, 0.0f, 1.0f);
        output.color = float3(0.0f, 1.0f, 0.0f);
    }
    else
    {
        output.position = float4(-0.5f, 0.5f, 0.0f, 1.0f);
        output.color = float3(0.0f, 0.0f, 1.0f);
    }
    return output;
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input) : SV_Target0
{
    return float4(input.color, 1.0f);
}
