#include "shaders/lightCommon.slang"
#include "shaders/multisampling.slang"
#include "shaders/shadowDebug.slang"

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
    float3 triangleNormal; // On the side of the camera.
    float3 toCamera;
    float3 position; // Camera-relative.
};

// Before it is multiplied by the diffuse color, and after it is reflected by the specular one.
struct ReceivedLight
{
    float3 diffuse;
    float3 specular;
};

static const float Pi = 3.14159265f;
static const uint LightCountLimit = 24u; // Of the light count view.

// Placeholder for indirect light: luminance of the sky and of what it lights from below, per lux of sunlight.
static const float3 SkyLuminance = float3(0.050f, 0.058f, 0.070f);
static const float3 GroundLuminance = float3(0.022f, 0.020f, 0.018f);

static const float MinLightDistance2 = 0.01f; // Lights are not points, so nothing gets infinitely bright.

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
    float3 triangleNormal = normalize(cross(vertices[1].position - vertices[0].position,
                                            vertices[2].position - vertices[0].position));
    triangleNormal *= (dot(triangleNormal, rayDirection) > 0.0f) ? -1.0f : 1.0f;

    // Decided without the normal map, which can tilt the normal away from the camera on either side. The winding alone
    // would not do, as the vertex normals of some meshes oppose it.
    bool isDoubleSided = (instance.flags & GpuInstanceFlagDoubleSided) != 0u;
    bool isBackSide = dot(normal, triangleNormal) < 0.0f;

    // Where the rays of the neighboring pixels hit the plane of the triangle gives exact gradients.
    float2 texCoord = interpolateTexCoord(vertices, rayDirection);
    float2 gradientX = interpolateTexCoord(vertices, rayDirection + pParams->pixelToRelative[0].xyz) - texCoord;
    float2 gradientY = interpolateTexCoord(vertices, rayDirection + pParams->pixelToRelative[1].xyz) - texCoord;

    if (material.normalTextureIndex != GpuInvalidTexture)
    {
        float4 texel = sampleTexture(material.normalTextureIndex, texCoord, gradientX, gradientY, float4(0.0f));
        normal = applyNormalMap(vertices, normal, (texel.xyz * 2.0f) - 1.0f);
    }
    // Flipping the mapped normal turns bumps on the front into dents on the back.
    normal = (isDoubleSided && isBackSide) ? -normal : normal;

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
    surface.triangleNormal = triangleNormal;
    surface.position = (vertices[0].position * barycentrics.x) + (vertices[1].position * barycentrics.y) +
                       (vertices[2].position * barycentrics.z);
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

static float3 getAmbientLuminance(float3 direction)
{
    return lerp(GroundLuminance, SkyLuminance, (direction.y * 0.5f) + 0.5f);
}

// Irradiance is illuminance here, as all light is measured in photometric units.
static void addLight(Surface surface, float3 lightDirection, float3 illuminance, inout ReceivedLight received)
{
    float normalDotLight = dot(surface.normal, lightDirection);
    if (normalDotLight <= 0.0f)
    {
        return;
    }
    float normalDotView = max(dot(surface.normal, surface.toCamera), 0.001f);
    float3 surfaceIlluminance = illuminance * normalDotLight;
    received.diffuse += surfaceIlluminance / Pi;
    received.specular += evaluateSpecular(surface, lightDirection, normalDotLight, normalDotView) * surfaceIlluminance;
}

static ShadowReceiver getShadowReceiver(Surface surface)
{
    ShadowReceiver receiver;
    receiver.position = surface.position;
    receiver.normal = surface.triangleNormal;
    return receiver;
}

static void addSun(GpuMeshPassParams *pParams, Surface surface, inout ReceivedLight received)
{
    float3 sunDirection = pParams->sunDirection.xyz;
    if (dot(surface.normal, sunDirection) <= 0.0f)
    {
        return;
    }

    float visibility = evaluateShadow(querySunShadow(pParams, getShadowReceiver(surface)));
    if (visibility <= 0.0f)
    {
        return;
    }
    addLight(surface, sunDirection, pParams->sunIlluminance.rgb * visibility, received);
}

// Attenuation as defined by KHR_lights_punctual.
static void addLocalLight(GpuMeshPassParams *pParams, uint lightIndex, Surface surface, inout ReceivedLight received)
{
    GpuLight light = pParams->lightsBda[lightIndex];
    float3 toLight = light.positionAndRange.xyz - surface.position;
    float distance2 = dot(toLight, toLight);
    float range2 = light.positionAndRange.w * light.positionAndRange.w;
    if (distance2 >= range2)
    {
        return;
    }

    float3 lightDirection = toLight / sqrt(max(distance2, MinLightDistance2));
    float rangeRatio2 = distance2 / range2;
    float spotFactor = saturate((dot(-lightDirection, light.directionAndSpotOffset.xyz) *
                                 light.intensityAndSpotScale.w) + light.directionAndSpotOffset.w);
    float attenuation = ((1.0f - (rangeRatio2 * rangeRatio2)) * spotFactor * spotFactor) /
                        max(distance2, MinLightDistance2);
    if ((attenuation <= 0.0f) || (dot(surface.normal, lightDirection) <= 0.0f))
    {
        return;
    }

    if ((pParams->flags & GpuMeshPassFlagShadows) != 0u)
    {
        attenuation *= evaluateShadow(queryLocalShadow(pParams, lightIndex, light, getShadowReceiver(surface)));
        if (attenuation <= 0.0f)
        {
            return;
        }
    }
    addLight(surface, lightDirection, light.intensityAndSpotScale.rgb * attenuation, received);
}

static void addLocalLights(GpuMeshPassParams *pParams, uint2 pixel, Surface surface, inout ReceivedLight received)
{
    if ((pParams->flags & GpuMeshPassFlagTestAllLights) != 0u)
    {
        for (uint i = 0u; i < pParams->lightCount; i++)
        {
            addLocalLight(pParams, i, surface, received);
        }
        return;
    }

    uint wordCount = getLightMaskWordCount(pParams);
    uint clusterIndex = getLightClusterIndex(pParams, pixel, getViewDepth(pParams, surface.position));
    for (uint word = 0u; word < wordCount; word++)
    {
        uint mask = pParams->lightMasksBda[(clusterIndex * wordCount) + word];
        while (mask != 0u)
        {
            addLocalLight(pParams, (word * 32u) + firstbitlow(mask), surface, received);
            mask &= mask - 1u;
        }
    }
}

// Lagarde's approximation ("Moving Frostbite to Physically Based Rendering"): sharp reflections see less of what blocks
// the sky than rough ones.
static float getSpecularVisibility(float ambientVisibility, float normalDotView, float glossiness)
{
    float roughness = 1.0f - glossiness;
    return saturate(pow(normalDotView + ambientVisibility, exp2((-16.0f * roughness) - 1.0f)) - 1.0f +
                    ambientVisibility);
}

// Returns exposed luminance. The diffuse part is scaled separately, as transparent surfaces let most of it through.
static float3 lightSurface(GpuMeshPassParams *pParams, uint2 pixel, Surface surface, float diffuseScale,
                           float ambientVisibility)
{
    float normalDotView = max(dot(surface.normal, surface.toCamera), 0.001f);
    float skyIlluminance = pParams->sunIlluminance.w;
    ReceivedLight received;
    received.diffuse = getAmbientLuminance(surface.normal) * (skyIlluminance * ambientVisibility);
    received.specular = evaluateAmbientSpecular(surface, normalDotView) * skyIlluminance *
                        getAmbientLuminance(reflect(-surface.toCamera, surface.normal)) *
                        getSpecularVisibility(ambientVisibility, normalDotView, surface.glossiness);
    addSun(pParams, surface, received);
    addLocalLights(pParams, pixel, surface, received);
    // Emission has no usable unit: taken literally, as cd/m^2, lamps would look switched off. Treating it as exposed
    // already also keeps their color at night.
    return (((surface.diffuse * received.diffuse * diffuseScale) + received.specular) * pParams->exposure) +
           surface.emissive;
}

// Narkowicz' fit of the ACES curve, which rolls bright light off instead of clipping it.
static float3 tonemap(float3 exposedLuminance)
{
    float3 color = exposedLuminance * 0.45f;
    return saturate((color * ((color * 2.51f) + 0.03f)) / ((color * ((color * 2.43f) + 0.59f)) + 0.14f));
}

static uint countTestedLights(GpuMeshPassParams *pParams, uint2 pixel, Surface surface)
{
    if ((pParams->flags & GpuMeshPassFlagTestAllLights) != 0u)
    {
        return pParams->lightCount;
    }

    uint wordCount = getLightMaskWordCount(pParams);
    uint clusterIndex = getLightClusterIndex(pParams, pixel, getViewDepth(pParams, surface.position));
    uint count = 0u;
    for (uint word = 0u; word < wordCount; word++)
    {
        count += countbits(pParams->lightMasksBda[(clusterIndex * wordCount) + word]);
    }
    return count;
}

// From black without lights through blue, green and yellow to red for LightCountLimit and more.
static float3 getLightCountColor(uint count)
{
    float heat = saturate(float(count) / float(LightCountLimit)) * 4.0f;
    return saturate(float3(heat - 2.0f, min(heat - 1.0f, 4.0f - heat), min(heat, 2.0f - heat)));
}

static float3 getLodLevelColor(GpuMeshData mesh, uint meshletIndex)
{
    GpuLodGroup group = mesh.lodGroupsBda[mesh.clusterLodsBda[meshletIndex].groupIndex];
    return unpackUnorm4x8ToFloat(GpuLodLevelColors[group.lodLevel % GpuLodLevelColorCount]).rgb;
}

// Color of the debug views and the lit view, ready for display. The opacity only matters to transparent surfaces.
// The ambient visibility is the part of the sky that is not occluded.
static float3 shadeVisibility(GpuMeshPassParams *pParams, float2 pixelCenter, uint visibility, float ambientVisibility,
                              out float opacity)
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
        case GpuShadingModeAmbientOcclusion:
            opacity = 0.0f; // Transparent surfaces have none, and would only hide what is behind them.
            return float3(ambientVisibility);
        case GpuShadingModeSurfaceCount:
            opacity = 0.0f;
            return float3(0.02f);
        case GpuShadingModeMaterialId:
            return hashColor(cluster.materialId);
        default:
            break;
    }

    Surface surface = loadSurface(pParams, pixelCenter, visibility);
    uint2 pixel = uint2(pixelCenter);
    opacity = surface.alpha;
    switch (pParams->shadingMode)
    {
        case GpuShadingModeNormal:
            return (surface.normal * 0.5f) + 0.5f;
        case GpuShadingModeBaseColor:
            return surface.diffuse;
        case GpuShadingModeLightCount:
            return getLightCountColor(countTestedLights(pParams, pixel, surface));
        case GpuShadingModeLodLevel:
            return getLodLevelColor(*cluster.groupBda, cluster.localClusterIndex) *
                   (0.15f + (0.85f * saturate(dot(surface.normal, pParams->sunDirection.xyz))));
        default:
            break;
    }

    if (pParams->shadingMode >= GpuFirstShadowShadingMode)
    {
        opacity = 0.0f; // Transparent surfaces cast no shadows, and would only hide what is behind them.
        return shadeShadowView(pParams, pixelCenter, getShadowReceiver(surface));
    }

    // Glass shows what is behind it, except where it reflects.
    float diffuseScale = 1.0f - surface.transmission;
    float3 color = tonemap(lightSurface(pParams, pixel, surface, diffuseScale, ambientVisibility));
    if (surface.transmission > 0.0f)
    {
        float grazing = pow(1.0f - saturate(dot(surface.normal, surface.toCamera)), 5.0f);
        opacity = surface.alpha * max(diffuseScale, lerp(max(surface.specular.g, 0.04f), 1.0f, grazing));
        color /= max(opacity, 0.001f); // Blending multiplies by the opacity again.
    }
    return color;
}
