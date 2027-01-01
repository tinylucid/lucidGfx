#include "shaders/meshCommon.slang"

// Reconstructs the surface behind a visibility buffer texel and lights it.

struct SurfaceVertex
{
    float3 position;
    float3 normal;
    float2 texCoord;
};

struct Surface
{
    float3 diffuse;
    float alpha;
    float3 specular;
    float glossiness;
    float3 emissive;
    float transmission;
    float3 normal;
    float3 toCamera;
};

static const float Pi = 3.14159265f;

// Placeholder lighting until there are light sources: a sun and a sky without shadows.
static const float3 SunDirection = normalize(float3(0.4f, 0.6f, 0.7f));
static const float3 SunRadiance = float3(3.2f, 3.0f, 2.7f);
static const float3 SkyRadiance = float3(0.50f, 0.58f, 0.70f);
static const float3 GroundRadiance = float3(0.22f, 0.20f, 0.18f);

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

static SurfaceVertex loadSurfaceVertex(GpuMeshData mesh, GpuMeshlet meshlet, float3x4 localToRelative,
                                       uint localIndex)
{
    GpuVertex vertex = loadMeshletVertex(mesh, meshlet, localIndex);
    SurfaceVertex result;
    result.position = mul(localToRelative, float4(vertex.positionX, vertex.positionY, vertex.positionZ, 1.0f));
    result.normal = mul(localToRelative, float4(vertex.normalX, vertex.normalY, vertex.normalZ, 0.0f));
    result.texCoord = float2(vertex.texCoordU, vertex.texCoordV);
    return result;
}

static float2 interpolateTexCoord(SurfaceVertex vertices[3], float3 rayDirection)
{
    float3 barycentrics = computeBarycentrics(rayDirection, vertices[0].position, vertices[1].position,
                                              vertices[2].position);
    return (vertices[0].texCoord * barycentrics.x) + (vertices[1].texCoord * barycentrics.y) +
           (vertices[2].texCoord * barycentrics.z);
}

static float4 sampleTexture(uint textureIndex, float2 texCoord, float2 gradientX, float2 gradientY, float4 fallback)
{
    if (textureIndex == GpuInvalidTexture)
    {
        return fallback;
    }
    Texture2D<float4> texture = ResourceDescriptorHeap[NonUniformResourceIndex(textureIndex)];
    SamplerState materialSampler = SamplerDescriptorHeap[GpuSamplerMaterial];
    return texture.SampleGrad(materialSampler, texCoord, gradientX, gradientY);
}

// The tangents follow from the texture coordinates of the triangle, so vertices need not store them. The normal map
// points along +U and +V.
static float3 applyNormalMap(SurfaceVertex vertices[3], float3 normal, float3 mapped)
{
    float3 edge1 = vertices[1].position - vertices[0].position;
    float3 edge2 = vertices[2].position - vertices[0].position;
    float2 texCoordEdge1 = vertices[1].texCoord - vertices[0].texCoord;
    float2 texCoordEdge2 = vertices[2].texCoord - vertices[0].texCoord;
    float determinant = (texCoordEdge1.x * texCoordEdge2.y) - (texCoordEdge2.x * texCoordEdge1.y);
    float3 tangent = ((edge1 * texCoordEdge2.y) - (edge2 * texCoordEdge1.y)) * sign(determinant);
    float3 bitangent = ((edge2 * texCoordEdge1.x) - (edge1 * texCoordEdge2.x)) * sign(determinant);
    tangent -= normal * dot(normal, tangent);
    bitangent -= normal * dot(normal, bitangent);
    float tangentLength = length(tangent);
    float bitangentLength = length(bitangent);
    if ((tangentLength == 0.0f) || (bitangentLength == 0.0f))
    {
        return normal;
    }
    return normalize((tangent * (mapped.x / tangentLength)) + (bitangent * (mapped.y / bitangentLength)) +
                     (normal * mapped.z));
}

static Surface loadSurface(GpuMeshPassParams *pParams, float2 pixelCenter, uint visibility)
{
    GpuVisibleCluster cluster = pParams->visibleClustersBda[gpuGetVisibilityCluster(visibility)];
    GpuMeshData mesh = *cluster.groupBda;
    GpuMeshlet meshlet = mesh.meshletsBda[cluster.localClusterIndex];
    GpuInstanceData instance = pParams->instancesBda[cluster.instanceId];
    GpuMaterial material = pParams->materialsBda[cluster.materialId];
    float3x4 localToRelative = loadLocalToRelative(instance);
    uint3 localIndices = loadMeshletTriangle(mesh, meshlet, gpuGetVisibilityTriangle(visibility));
    SurfaceVertex vertices[3];
    vertices[0] = loadSurfaceVertex(mesh, meshlet, localToRelative, localIndices.x);
    vertices[1] = loadSurfaceVertex(mesh, meshlet, localToRelative, localIndices.y);
    vertices[2] = loadSurfaceVertex(mesh, meshlet, localToRelative, localIndices.z);

    float3 rayDirection = (pParams->pixelToRelative[0].xyz * pixelCenter.x) +
                          (pParams->pixelToRelative[1].xyz * pixelCenter.y) + pParams->pixelToRelative[2].xyz;
    float3 barycentrics = computeBarycentrics(rayDirection, vertices[0].position, vertices[1].position,
                                              vertices[2].position);
    float3 normal = normalize((vertices[0].normal * barycentrics.x) + (vertices[1].normal * barycentrics.y) +
                              (vertices[2].normal * barycentrics.z));

    // Where the rays of the neighboring pixels hit the plane of the triangle gives exact gradients.
    float2 texCoord = interpolateTexCoord(vertices, rayDirection);
    float2 gradientX = interpolateTexCoord(vertices, rayDirection + pParams->pixelToRelative[0].xyz) - texCoord;
    float2 gradientY = interpolateTexCoord(vertices, rayDirection + pParams->pixelToRelative[1].xyz) - texCoord;

    if (material.normalTextureIndex != GpuInvalidTexture)
    {
        float4 texel = sampleTexture(material.normalTextureIndex, texCoord, gradientX, gradientY, float4(0.0f));
        normal = applyNormalMap(vertices, normal, (texel.xyz * 2.0f) - 1.0f);
    }
    bool isDoubleSided = (instance.flags & GpuInstanceFlagDoubleSided) != 0u;
    normal = (isDoubleSided && (dot(normal, rayDirection) > 0.0f)) ? -normal : normal;

    float4 diffuse = material.diffuseAndAlpha *
                     sampleTexture(material.diffuseTextureIndex, texCoord, gradientX, gradientY, float4(1.0f));
    float4 specular = material.specularAndGlossiness *
                      sampleTexture(material.specularTextureIndex, texCoord, gradientX, gradientY, float4(1.0f));
    float3 emissive = float3(material.emissiveR, material.emissiveG, material.emissiveB) *
                      sampleTexture(material.emissiveTextureIndex, texCoord, gradientX, gradientY, float4(1.0f)).rgb;

    Surface surface;
    surface.diffuse = diffuse.rgb;
    surface.alpha = diffuse.a;
    surface.specular = specular.rgb;
    surface.glossiness = specular.a;
    surface.emissive = emissive;
    surface.transmission = material.transmission;
    surface.normal = normal;
    surface.toCamera = -normalize(rayDirection);
    return surface;
}

// GGX with height-correlated Smith visibility.
static float3 evaluateSpecular(Surface surface, float3 lightDirection, float normalDotLight, float normalDotView)
{
    float3 halfway = normalize(lightDirection + surface.toCamera);
    float normalDotHalf = saturate(dot(surface.normal, halfway));
    float viewDotHalf = saturate(dot(surface.toCamera, halfway));
    float roughness = max(1.0f - surface.glossiness, 0.05f);
    float alpha = roughness * roughness;
    float alpha2 = alpha * alpha;
    float denominator = (normalDotHalf * normalDotHalf * (alpha2 - 1.0f)) + 1.0f;
    float distribution = alpha2 / (Pi * denominator * denominator);
    float viewTerm = normalDotLight * sqrt((normalDotView * normalDotView * (1.0f - alpha2)) + alpha2);
    float lightTerm = normalDotView * sqrt((normalDotLight * normalDotLight * (1.0f - alpha2)) + alpha2);
    float visibility = 0.5f / max(viewTerm + lightTerm, 0.0001f);
    float3 fresnel = surface.specular + ((1.0f - surface.specular) * pow(1.0f - viewDotHalf, 5.0f));
    return fresnel * (distribution * visibility);
}

// Karis' fit of the environment BRDF ("Physically Based Shading on Mobile").
static float3 evaluateAmbientSpecular(Surface surface, float normalDotView)
{
    float4 r = ((1.0f - surface.glossiness) * float4(-1.0f, -0.0275f, -0.572f, 0.022f)) +
               float4(1.0f, 0.0425f, 1.04f, -0.04f);
    float a004 = (min(r.x * r.x, exp2(-9.28f * normalDotView)) * r.x) + r.y;
    float2 scaleAndBias = (float2(-1.04f, 1.04f) * a004) + r.zw;
    return (surface.specular * scaleAndBias.x) + scaleAndBias.y;
}

static float3 getAmbientRadiance(float3 direction)
{
    return lerp(GroundRadiance, SkyRadiance, (direction.y * 0.5f) + 0.5f);
}

// Returns linear radiance. The diffuse part is scaled separately, as transparent surfaces let most of it through.
static float3 lightSurface(Surface surface, float diffuseScale)
{
    float normalDotLight = saturate(dot(surface.normal, SunDirection));
    float normalDotView = max(dot(surface.normal, surface.toCamera), 0.001f);
    float3 diffuseLight = (SunRadiance * normalDotLight) + getAmbientRadiance(surface.normal);
    float3 specularLight = (evaluateSpecular(surface, SunDirection, normalDotLight, normalDotView) * SunRadiance *
                            (normalDotLight * Pi)) +
                           (evaluateAmbientSpecular(surface, normalDotView) *
                            getAmbientRadiance(reflect(-surface.toCamera, surface.normal)));
    return (surface.diffuse * diffuseLight * diffuseScale) + specularLight + surface.emissive;
}

// Narkowicz' fit of the ACES curve, which rolls bright light off instead of clipping it.
static float3 tonemap(float3 radiance)
{
    float3 color = radiance * 0.45f;
    return saturate((color * ((color * 2.51f) + 0.03f)) / ((color * ((color * 2.43f) + 0.59f)) + 0.14f));
}

static float3 getLodLevelColor(GpuMeshData mesh, uint meshletIndex)
{
    GpuLodGroup group = mesh.lodGroupsBda[mesh.clusterLodsBda[meshletIndex].groupIndex];
    return unpackUnorm4x8ToFloat(GpuLodLevelColors[group.lodLevel % GpuLodLevelColorCount]).rgb;
}

// Color of the debug views and the lit view, ready for display. pOutOpacity only matters to transparent surfaces.
static float3 shadeVisibility(GpuMeshPassParams *pParams, float2 pixelCenter, uint visibility, out float opacity)
{
    GpuVisibleCluster cluster = pParams->visibleClustersBda[gpuGetVisibilityCluster(visibility)];
    opacity = 1.0f;
    switch (pParams->shadingMode)
    {
        case GpuShadingModeMeshletId:
            return hashColor(cluster.localClusterIndex);
        case GpuShadingModeTriangleId:
            return hashColor((cluster.localClusterIndex * GpuMeshletMaxTriangles) +
                             gpuGetVisibilityTriangle(visibility));
        case GpuShadingModeMaterialId:
            return hashColor(cluster.materialId);
        default:
            break;
    }

    Surface surface = loadSurface(pParams, pixelCenter, visibility);
    opacity = surface.alpha;
    switch (pParams->shadingMode)
    {
        case GpuShadingModeNormal:
            return (surface.normal * 0.5f) + 0.5f;
        case GpuShadingModeBaseColor:
            return surface.diffuse;
        case GpuShadingModeLodLevel:
            return getLodLevelColor(*cluster.groupBda, cluster.localClusterIndex) *
                   (0.15f + (0.85f * saturate(dot(surface.normal, SunDirection))));
        default:
            break;
    }

    // Glass shows what is behind it, except where it reflects.
    float diffuseScale = 1.0f - surface.transmission;
    float3 color = tonemap(lightSurface(surface, diffuseScale));
    if (surface.transmission > 0.0f)
    {
        float grazing = pow(1.0f - saturate(dot(surface.normal, surface.toCamera)), 5.0f);
        opacity = surface.alpha * max(diffuseScale, lerp(max(surface.specular.g, 0.04f), 1.0f, grazing));
        color /= max(opacity, 0.001f); // Blending multiplies by the opacity again.
    }
    return color;
}
