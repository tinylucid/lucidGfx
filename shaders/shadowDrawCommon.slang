#include "shaders/shadowCommon.slang"

// Everything a mesh shader needs to draw one cluster into one face.
struct ShadowGeometry
{
    GpuMeshData mesh;
    GpuMeshlet meshlet;
    float3x4 localToRelative;
    float3 lightPosition;
    float nearPlaneDistance;
    uint face;
    uint materialId;
    uint vertexCount;
    uint triangleCount;
    float2 faceCenter; // On the atlas, in normalized device coordinates.
    float2 faceExtent; // Half the size without the border.
};

// Returns false for groups past the end of the list.
static bool loadShadowGeometry(GpuShadowPassParams *pShadow, uint2 groupId, out ShadowGeometry geometry)
{
    geometry = {};
    uint drawOffset = (groupId.y * GpuClusterGridWidth) + groupId.x;
    if (drawOffset >= pShadow->drawArgsBda->clusterCount)
    {
        return false;
    }

    GpuMeshPassParams *pParams = pShadow->meshPassBda;
    GpuShadowCluster cluster = pShadow->clustersBda[pShadow->drawArgsBda->firstCluster + drawOffset];
    GpuInstanceData instance = pParams->instancesBda[cluster.instanceAndFace & ((1u << GpuShadowInstanceBits) - 1u)];
    GpuLight light = pParams->lightsBda[pShadow->lightIndex];
    geometry.mesh = *instance.meshBda;
    geometry.meshlet = geometry.mesh.meshletsBda[cluster.meshletIndex];
    geometry.localToRelative = loadLocalToRelative(instance);
    geometry.lightPosition = light.positionAndRange.xyz;
    geometry.nearPlaneDistance = getShadowNearPlane(pParams, light);
    geometry.face = cluster.instanceAndFace >> GpuShadowInstanceBits;
    geometry.materialId = instance.materialId;
    geometry.vertexCount = gpuGetMeshletVertexCount(geometry.meshlet.vertexAndTriCount);
    geometry.triangleCount = gpuGetMeshletTriangleCount(geometry.meshlet.vertexAndTriCount);

    float2 atlasSize = float2(pParams->shadowAtlasWidth, pParams->shadowAtlasHeight);
    float faceSize = float(pParams->shadowFaceSize);
    float2 centerTexel = float2(getFaceOrigin(pParams, pShadow->lightIndex, geometry.face)) + (faceSize * 0.5f);
    geometry.faceCenter = ((centerTexel * 2.0f) / atlasSize) - 1.0f;
    geometry.faceExtent = (faceSize * getFaceScale(pParams)) / atlasSize;
    return true;
}

// The clip distances keep triangles out of the neighboring faces.
static float4 projectToFace(GpuShadowPassParams *pShadow, ShadowGeometry geometry, GpuVertex vertex,
                            out float clipDistances[4])
{
    float3 localPosition = float3(vertex.positionX, vertex.positionY, vertex.positionZ);
    float3 position = toFaceSpace(geometry.face, mul(geometry.localToRelative, float4(localPosition, 1.0f)) -
                                                     geometry.lightPosition);
    float2 scaled = position.xy * getFaceScale(pShadow->meshPassBda);
    clipDistances = { position.z - scaled.x, position.z - scaled.y, position.z + scaled.x, position.z + scaled.y };
    return float4((geometry.faceCenter * position.z) + (geometry.faceExtent * position.xy),
                  geometry.nearPlaneDistance, position.z);
}
