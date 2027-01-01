#pragma once

#if defined(__SLANG__)
    #define GPU_ALIGN(n)
    #define GPU_CONSTEXPR static const
    typedef uint u32;
    typedef uint64_t u64;
    typedef float4 GpuFloat4;
    #define GPU_PTR(type) type *
#else // CPU
    #include "shared/baseTypes.h"
    #define GPU_ALIGN(n) alignas(n)
    #define GPU_CONSTEXPR constexpr
    #define GPU_PTR(type) u64 // Buffer device address; a typed pointer in shaders.
#endif


GPU_CONSTEXPR u32 GpuMeshletMaxVertices = 64u;
GPU_CONSTEXPR u32 GpuMeshletMaxTriangles = 124u;

// Clusters are drawn as a 2D grid of mesh shader groups, as one dimension is limited to 65535 groups.
GPU_CONSTEXPR u32 GpuClusterGridWidth = 256u;
GPU_CONSTEXPR u32 GpuCullGroupSize = 64u;
GPU_CONSTEXPR u32 GpuShadeTileSize = 8u;

// Visibility buffer texel (R32_UINT): the triangle index in the meshlet is in the low bits, and the index into the
// visible cluster list above it.
GPU_CONSTEXPR u32 GpuVisibilityTriangleBits = 7u;
GPU_CONSTEXPR u32 GpuVisibilityMaxClusters = 1u << (32u - GpuVisibilityTriangleBits);
GPU_CONSTEXPR u32 GpuInvalidVisibility = 0xFFFFFFFFu; // Never a valid texel, as no meshlet has that many triangles.

GPU_CONSTEXPR u32 GpuShadingModeLit = 0u;
GPU_CONSTEXPR u32 GpuShadingModeMeshletId = 1u;
GPU_CONSTEXPR u32 GpuShadingModeTriangleId = 2u;
GPU_CONSTEXPR u32 GpuShadingModeNormal = 3u;
GPU_CONSTEXPR u32 GpuShadingModeLodLevel = 4u;
GPU_CONSTEXPR u32 GpuShadingModeMaterialId = 5u;
GPU_CONSTEXPR u32 GpuShadingModeDepthPyramid = 6u;
GPU_CONSTEXPR u32 GpuShadingModeBaseColor = 7u;
GPU_CONSTEXPR u32 GpuShadingModeLightCount = 8u;
GPU_CONSTEXPR u32 GpuShadingModeAmbientOcclusion = 9u;
GPU_CONSTEXPR u32 GpuShadingModeSurfaceCount = 10u; // How many surfaces of a pixel MSAA shades.
GPU_CONSTEXPR u32 GpuShadingModeSunShadow = 11u; // The shadow views start here.
GPU_CONSTEXPR u32 GpuShadingModeSunPlane = 12u;
GPU_CONSTEXPR u32 GpuShadingModeSunTexelSize = 13u;
GPU_CONSTEXPR u32 GpuShadingModeLampShadow = 14u;
GPU_CONSTEXPR u32 GpuShadingModeLampTexelSize = 15u;
GPU_CONSTEXPR u32 GpuShadingModeCount = 16u;
GPU_CONSTEXPR u32 GpuFirstShadowShadingMode = GpuShadingModeSunShadow;

GPU_CONSTEXPR u32 GpuInvalidTexture = 0xFFFFFFFFu;

// Indices into the sampler heap.
GPU_CONSTEXPR u32 GpuSamplerMaterial = 0u;
GPU_CONSTEXPR u32 GpuSamplerPoint = 1u;

// The depth pyramid is built in tiles of source pixels, one compute group each, and a single group reduces all tiles
// further. A texel of mip m covers 2^(m + GpuPyramidFirstShift) pixels per axis: finer ones cost more than they cull.
GPU_CONSTEXPR u32 GpuPyramidFirstShift = 2u;
GPU_CONSTEXPR u32 GpuPyramidTileShift = 6u;
GPU_CONSTEXPR u32 GpuPyramidTileSize = 1u << GpuPyramidTileShift;
GPU_CONSTEXPR u32 GpuPyramidMaxTilesPerAxis = 64u;
GPU_CONSTEXPR u32 GpuPyramidMaxMips = 11u; // One texel covers all tiles.

// The view is divided into clusters: tiles of pixels, and slices that get deeper with the distance. Each cluster has a
// bit for every light, set if the light may reach it.
GPU_CONSTEXPR u32 GpuLightTileSize = 64u;
GPU_CONSTEXPR u32 GpuLightSliceCount = 32u;
GPU_CONSTEXPR u32 GpuLightCullGroupSize = 64u;

// GpuMeshPassParams::flags bits.
// Table of the rays that a disc blocks, for the ambient occlusion: two axes for its direction, one for its size.
GPU_CONSTEXPR u32 GpuOccluderTableWidth = 24u;
GPU_CONSTEXPR u32 GpuOccluderTableDepth = 16u;

GPU_CONSTEXPR u32 GpuMeshPassFlagTestPreviousPyramid = 1u << 0u;
GPU_CONSTEXPR u32 GpuMeshPassFlagTestAllLights = 1u << 1u; // Ignores the light clusters.
GPU_CONSTEXPR u32 GpuMeshPassFlagShadows = 1u << 2u;
GPU_CONSTEXPR u32 GpuMeshPassFlagShadeTriangles = 1u << 3u; // MSAA shades every triangle, not only every cluster.

GPU_CONSTEXPR u32 GpuMaxSampleCount = 8u;
GPU_CONSTEXPR u32 GpuEdgeGroupSize = 64u;

// Every local light has a cube of shadow maps, in one atlas. Each face sees slightly more than its part of the cube, so
// that filtering never needs texels of another face.
GPU_CONSTEXPR u32 GpuShadowFaceCount = 6u;
GPU_CONSTEXPR u32 GpuShadowBorderTexels = 3u; // Enough for GpuShadowMaxKernelSize.
GPU_CONSTEXPR u32 GpuShadowMaxKernelSize = 5u;
GPU_CONSTEXPR u32 GpuShadowInstanceBits = 29u;

// The sun shadow map lies on the sides and the near plane of the view frustum.
GPU_CONSTEXPR u32 GpuSunShadowMaxFaces = 5u;
GPU_CONSTEXPR u32 GpuSunShadowPlaneBits = 4u;

// Why a point receives the light it does.
GPU_CONSTEXPR u32 GpuShadowStateFiltered = 0u;   // By comparing it with the shadow map.
GPU_CONSTEXPR u32 GpuShadowStateFacesAway = 1u;  // The triangle faces away from the light.
GPU_CONSTEXPR u32 GpuShadowStateOutOfRange = 2u; // The light does not reach that far.
GPU_CONSTEXPR u32 GpuShadowStateOutsideMap = 3u; // Lit, as the map does not cover the point.
GPU_CONSTEXPR u32 GpuShadowStateNoMap = 4u;      // Lit, as shadows are off.
GPU_CONSTEXPR u32 GpuShadowStateCount = 5u;

GPU_CONSTEXPR u32 GpuShadowProbeMaxLamps = 32u;
GPU_CONSTEXPR u32 GpuShadowProbeGroupSize = 8u;
GPU_CONSTEXPR u32 GpuShadowProbeRangeSize = 256u; // Samples per axis to find the range of heights in the sun map.

// GpuShadowProbeParams::flags bits.
GPU_CONSTEXPR u32 GpuShadowProbeFlagPixel = 1u << 0u;    // Probes the surface behind a pixel.
GPU_CONSTEXPR u32 GpuShadowProbeFlagReceiver = 1u << 1u; // Probes the given point.
GPU_CONSTEXPR u32 GpuShadowProbeFlagMapTexel = 1u << 2u;
GPU_CONSTEXPR u32 GpuShadowProbeFlagSunRange = 1u << 3u;

// GpuDebugUiMapView::mode.
GPU_CONSTEXPR u32 GpuMapViewNone = 0u;         // Draws a texture of the UI.
GPU_CONSTEXPR u32 GpuMapViewLampDistance = 1u; // From the light to what it reaches first.
GPU_CONSTEXPR u32 GpuMapViewSunHeight = 2u;    // Towards the sun.
GPU_CONSTEXPR u32 GpuMapViewCompare = 3u;      // Which texels shadow a point, exactly as the filter decides.

GPU_CONSTEXPR u32 GpuCullPhaseCount = 2u;

// Clusters are drawn separately depending on their material. Each bin has its own range of the visible cluster list.
GPU_CONSTEXPR u32 GpuCullBinOpaque = 0u;
GPU_CONSTEXPR u32 GpuCullBinMasked = 1u;      // Discards pixels by alpha.
GPU_CONSTEXPR u32 GpuCullBinTransparent = 2u; // Blended after shading; hides nothing.
GPU_CONSTEXPR u32 GpuCullBinCount = 3u;
GPU_CONSTEXPR u32 GpuCullDrawCount = GpuCullPhaseCount * GpuCullBinCount;
GPU_CONSTEXPR u32 GpuShadowBinCount = 2u; // Opaque and masked.

// GpuInstanceData::flags bits.
GPU_CONSTEXPR u32 GpuInstanceFlagDoubleSided = 1u << 0u;
GPU_CONSTEXPR u32 GpuInstanceFlagNoShadow = 1u << 1u;

// GpuClusterLod::refinedGroupIndex of clusters that hold source triangles.
GPU_CONSTEXPR u32 GpuInvalidLodGroup = 0xFFFFFFFFu;

// Linear colors of the LOD level view, packed 0xAABBGGRR. Levels past the end start over.
GPU_CONSTEXPR u32 GpuLodLevelColorCount = 8u;
GPU_CONSTEXPR u32 GpuLodLevelColors[GpuLodLevelColorCount] =
{
    0xFF2020E0u, 0xFF1080F0u, 0xFF10D0E0u, 0xFF30C030u, 0xFFD0C020u, 0xFFE05020u, 0xFFD030A0u, 0xFFB0B0B0u
};


// 32 bytes: uv packed into w lanes for two 16-byte loads.
struct GPU_ALIGN(16) GpuVertex
{
    float positionX;
    float positionY;
    float positionZ;
    float texCoordU;
    float normalX;
    float normalY;
    float normalZ;
    float texCoordV;
};

// 32 bytes: counts and normal cone bit-packed to avoid 8-bit storage extensions.
// vertexOffset and triangleOffset index the meshlet vertex (u32) and packed triangle (u32) arrays.
// coneAxisAndCutoff holds snorm8 axis xyz in bits 0..23 and snorm8 cutoff in bits 24..31 (decode with value / 127).
struct GPU_ALIGN(16) GpuMeshlet
{
    float boundsCenterX;
    float boundsCenterY;
    float boundsCenterZ;
    float boundsRadius;
    u32 vertexOffset;
    u32 triangleOffset;
    u32 vertexAndTriCount;
    u32 coneAxisAndCutoff;
};

// 8 bytes: place of a meshlet in the LOD DAG. Kept apart from GpuMeshlet because culling rejects most clusters by LOD.
struct GpuClusterLod
{
    u32 groupIndex;
    u32 refinedGroupIndex; // The finer group this cluster was simplified from, or GpuInvalidLodGroup.
};

// 32 bytes: clusters that are simplified together. The bounds and the error belong to the simplified version and never
// shrink from a group to a coarser one. The error is FLT_MAX if there is no simplified version.
struct GPU_ALIGN(16) GpuLodGroup
{
    float boundsCenterX;
    float boundsCenterY;
    float boundsCenterZ;
    float boundsRadius;
    float error; // In mesh units.
    u32 lodLevel; // 0 is the finest.
    u32 firstMeshlet;
    u32 meshletCount;
};

// Linear colors of the shadow views, packed 0xAABBGGRR, shared with the legends of the debug UI.
GPU_CONSTEXPR u32 GpuSunPlaneColors[GpuSunShadowMaxFaces] = // Right, left, bottom, top, near.
{
    0xFF2A4CE0u, 0xFF30B8E8u, 0xFFD08A28u, 0xFF58C040u, 0xFFC850B8u
};
GPU_CONSTEXPR u32 GpuShadowStateColors[GpuShadowStateCount] =
{
    0xFFFFFFFFu, 0xFF50200Cu, 0xFF060606u, 0xFF8020D0u, 0xFF909090u
};
GPU_CONSTEXPR u32 GpuHeatColorCount = 5u;
GPU_CONSTEXPR u32 GpuHeatColors[GpuHeatColorCount] = // Of the texel size views, from fine to coarse.
{
    0xFF802010u, 0xFF909010u, 0xFF20B020u, 0xFF10B0E0u, 0xFF1010C0u
};
GPU_CONSTEXPR float GpuTexelSizeHeatStart = -2.0f; // log2 of the screen pixels per shadow texel, at the first color.
GPU_CONSTEXPR float GpuTexelSizeHeatEnd = 3.0f;    // At the last color.

inline u32 gpuPackMeshletCounts(u32 vertexCount, u32 triangleCount)
{
    return vertexCount | (triangleCount << 16u);
}

inline u32 gpuGetMeshletVertexCount(u32 vertexAndTriCount)
{
    return vertexAndTriCount & 0xFFFFu;
}

inline u32 gpuGetMeshletTriangleCount(u32 vertexAndTriCount)
{
    return vertexAndTriCount >> 16u;
}

// Meshlet-local vertex indices, one byte per corner.
inline u32 gpuPackMeshletTriangle(u32 index0, u32 index1, u32 index2)
{
    return index0 | (index1 << 8u) | (index2 << 16u);
}

inline u32 gpuGetMeshletTriangleIndex(u32 packedTriangle, u32 corner)
{
    return (packedTriangle >> (corner * 8u)) & 0xFFu;
}

inline u32 gpuPackVisibility(u32 clusterIndex, u32 triangleIndex)
{
    return (clusterIndex << GpuVisibilityTriangleBits) | triangleIndex;
}

inline u32 gpuGetVisibilityCluster(u32 visibility)
{
    return visibility >> GpuVisibilityTriangleBits;
}

inline u32 gpuGetVisibilityTriangle(u32 visibility)
{
    return visibility & ((1u << GpuVisibilityTriangleBits) - 1u);
}

// 32 bytes: two entries per 64-byte cache line. The list is appended to by every culling phase of a frame, so an index
// identifies a cluster in the visibility buffer regardless of the phase that drew it.
struct GPU_ALIGN(16) GpuVisibleCluster
{
    GPU_PTR(GpuMeshData) groupBda; // Mesh that contains the cluster.
    u32 instanceId;
    u32 localClusterIndex;
    u32 materialId;
    u32 pad0;
    u32 pad1;
    u32 pad2;
};

#if !defined(__SLANG__)
struct GPU_ALIGN(16) GpuFloat4
{
    float x;
    float y;
    float z;
    float w;
};
#endif

// 64 bytes: addresses of the geometry arrays of one mesh and its bounding sphere in mesh space.
struct GPU_ALIGN(16) GpuMeshData
{
    GPU_PTR(GpuVertex) verticesBda;
    GPU_PTR(u32) meshletVerticesBda;
    GPU_PTR(u32) meshletTrianglesBda;
    GPU_PTR(GpuMeshlet) meshletsBda;
    GPU_PTR(GpuClusterLod) clusterLodsBda;
    GPU_PTR(GpuLodGroup) lodGroupsBda;
    float boundsCenterX;
    float boundsCenterY;
    float boundsCenterZ;
    float boundsRadius;
};

// 80 bytes: see AssetPakMaterial. The texture indices refer to the descriptor heap, or are GpuInvalidTexture.
struct GPU_ALIGN(16) GpuMaterial
{
    GpuFloat4 diffuseAndAlpha;
    GpuFloat4 specularAndGlossiness;
    float emissiveR;
    float emissiveG;
    float emissiveB;
    float alphaCutoff;
    float transmission;
    u32 diffuseTextureIndex;
    u32 specularTextureIndex;
    u32 normalTextureIndex;
    u32 emissiveTextureIndex;
    u32 pad0;
    u32 pad1;
    u32 pad2;
};

// 48 bytes: see AssetPakLight.
struct GPU_ALIGN(16) GpuLight
{
    GpuFloat4 positionAndRange; // Camera-relative.
    GpuFloat4 intensityAndSpotScale;
    GpuFloat4 directionAndSpotOffset;
};

// 80 bytes: localToRelative holds the rows of the 3x4 transform from mesh space to camera-relative world space
// (uniform scale, rotation and translation only).
struct GPU_ALIGN(16) GpuInstanceData
{
    GpuFloat4 localToRelative[3];
    GPU_PTR(GpuMeshData) meshBda;
    float scale;
    u32 materialId;
    u32 flags;
    u32 cullBin; // GpuCullBin*
    u32 pad0;
    u32 pad1;
};

// 16 bytes: a run of up to GpuCullGroupSize meshlets of one instance, culled by one compute group.
struct GPU_ALIGN(16) GpuCullTask
{
    u32 instanceId;
    u32 firstMeshlet;
    u32 meshletCount;
    u32 pad0;
};

// 32 bytes: indirect mesh draw of one culling phase and bin. Starts with VkDrawMeshTasksIndirectCommandEXT.
struct GPU_ALIGN(16) GpuClusterDrawArgs
{
    u32 groupCountX;
    u32 groupCountY;
    u32 groupCountZ;
    u32 clusterCount;
    u32 firstCluster; // Offset of this draw in the visible cluster list.
    u32 triangleCount; // Statistics only.
    u32 pad1;
    u32 pad2;
};

// 8 bytes: a cluster that the first culling phase considers occluded.
struct GpuRetestCluster
{
    u32 instanceId;
    u32 meshletIndex;
};

// 224 bytes: everything that culling writes besides the cluster lists. Exists once, in VRAM.
struct GPU_ALIGN(16) GpuCullingState
{
    GpuClusterDrawArgs drawArgs[GpuCullDrawCount]; // All bins of the first phase, then those of the second.
    u32 retestGroupCountX; // Starts with VkDispatchIndirectCommand.
    u32 retestGroupCountY;
    u32 retestGroupCountZ;
    u32 retestClusterCount;
    u32 finishedPyramidGroupCount;
    u32 pad0;
    u32 pad1;
    u32 pad2;
};

// 64 bytes: a camera for occlusion tests. Positions are relative to the current camera.
struct GPU_ALIGN(16) GpuOcclusionView
{
    GpuFloat4 right;        // w = projection scale in x.
    GpuFloat4 down;         // w = projection scale in y.
    GpuFloat4 forward;      // w = near plane distance.
    GpuFloat4 cameraOffset; // From this camera to the current one.
};

// 48 bytes: root params of one depth pyramid build.
struct GPU_ALIGN(16) GpuDepthPyramidParams
{
    u32 depthTextureIndex;
    u32 firstMipTextureIndex; // The storage descriptors of the other mips follow.
    u32 mipCount;
    u32 groupCount;
    u32 viewportWidth;
    u32 viewportHeight;
    u32 sampleCount;
    u32 pad0;
    GPU_PTR(u32) tileDepthsBda; // Float bits, GpuPyramidMaxTilesPerAxis per row.
    GPU_PTR(u32) finishedGroupCountBda;
};

// 16 bytes: how many pixels contain several surfaces. Starts with VkDispatchIndirectCommand.
struct GPU_ALIGN(16) GpuEdgePixelState
{
    u32 groupCountX;
    u32 groupCountY;
    u32 groupCountZ;
    u32 pixelCount;
};

// 576 bytes: root params shared by the culling, visibility and shading passes, passed via BDA pointer.
struct GPU_ALIGN(16) GpuMeshPassParams
{
    GPU_PTR(GpuInstanceData) instancesBda;
    GPU_PTR(GpuVisibleCluster) visibleClustersBda;
    GPU_PTR(GpuClusterDrawArgs) drawArgsBda; // Of the current draw.
    u32 shadingMode;
    u32 flags;
    GpuFloat4 relativeToClip[4];  // Matrix rows.
    GpuFloat4 frustumPlanes[5];   // Left, right, top, bottom, near in camera-relative space; normals point inside.
    GpuFloat4 pixelToRelative[3]; // View ray direction = x * [0] + y * [1] + [2] for pixel coordinates xy.
    u32 visibilityTextureIndex;
    u32 outputTextureIndex;
    u32 viewportWidth;
    u32 viewportHeight;
    float lodErrorPerDistance; // Largest LOD error to accept at distance 1, in world units.
    float nearPlaneDistance;
    GPU_PTR(GpuCullTask) cullTasksBda;
    GPU_PTR(GpuCullingState) cullingStateBda;
    GPU_PTR(GpuRetestCluster) retestClustersBda;
    u32 pyramidTextureIndex;
    u32 pyramidMipCount;
    u32 debugPyramidMip;
    u32 pad0;
    GpuOcclusionView currentView;
    GpuOcclusionView previousView;
    GPU_PTR(GpuMaterial) materialsBda;
    GPU_PTR(GpuLight) lightsBda;
    GPU_PTR(u32) lightMasksBda; // For every cluster, one bit per light. Ordered by tile column, tile row and slice.
    u32 lightCount;
    float exposure; // Scales luminance to what the tone curve expects.
    float lightSliceScale; // Slice = log2(view depth) * scale + bias.
    float lightSliceBias;
    u32 shadowTextureIndex;
    u32 shadowFaceSize; // In texels, with the border.
    u32 shadowAtlasWidth;
    u32 shadowAtlasHeight;
    GPU_PTR(GpuSunShadowParams) sunShadowBda; // 0 without sun shadows.
    GpuFloat4 sunDirection;   // Unit vector towards the sun.
    GpuFloat4 sunIlluminance; // Linear color in lux. w = luminance of the color, to light the sky with.
    float shadowLodErrorTexels; // Largest LOD error to accept in shadow maps of local lights.
    float shadowNearPlaneShare; // Near plane distance, as a part of the range of the light.
    float shadowBias; // In world units.
    u32 shadowKernelSize; // Texels per axis to average: 1, 3 or 5.
    float sunShadowBias;
    u32 sunShadowKernelSize;
    u32 inspectedLight; // Shown by the shadow views of local lights.
    u32 ambientOcclusionTextureIndex; // GpuInvalidTexture without it.
    GPU_PTR(GpuEdgePixelState) edgePixelStateBda; // Only with several samples, like the next one.
    GPU_PTR(u32) edgePixelsBda; // 16 bits each for x and y.
    u32 depthTextureIndex;
    u32 sampleCount; // Of the visibility buffer and the depth.
    float sunShadowFadeSine; // Sunlight fades out on triangles that it hits at less than this. Above 0.
    u32 pad1;
};

// 208 bytes: root params of the ambient occlusion. Images are for writing, textures for reading.
struct GPU_ALIGN(16) GpuAmbientOcclusionParams
{
    GPU_PTR(GpuMeshPassParams) meshPassBda;
    GPU_PTR(u32) occluderTableBda; // 16 bits per entry, one for each ray.
    GpuFloat4 viewRight; // Axes of the view, in world space.
    GpuFloat4 viewUp;
    GpuFloat4 viewBackward;
    GpuFloat4 previousClip[3]; // Rows for x, y and w of the last frame, from current camera-relative positions.
    float tanHalfFovX;
    float tanHalfFovY;
    float nearPlaneDistance;
    float radius; // In world units.
    float maxRadiusPerDepth; // Keeps the radius on screen small enough to sample it.
    float mipBias;
    float normalOffsetPerDepth; // Keeps surfaces from occluding themselves.
    u32 viewportWidth;
    u32 viewportHeight;
    u32 normalTextureIndex;
    u32 normalImageIndex;
    u32 surfaceTextureIndex;
    u32 surfaceImageIndex; // Of the first mip. The others follow.
    u32 surfaceMipCount;
    u32 traceTextureIndex;
    u32 traceImageIndex;
    u32 historyTextureIndex; // The result of the last frame.
    u32 resultTextureIndex;
    u32 resultImageIndex;
    u32 outputImageIndex;
    float historyWeight; // 0 without any.
    u32 frameIndex; // Varies the noise. Constant without history.
    u32 pad0;
    u32 pad1;
};

// 64 bytes: a point on a tile of a shadow atlas with reversed depth. Texels are relative to the first one of the tile.
struct GPU_ALIGN(16) GpuShadowLookup
{
    u32 textureIndex;
    u32 kernelSize;
    float atlasWidth;
    float atlasHeight;
    float tileX;
    float tileY;
    float texelX;
    float texelY;
    float planeDepth; // Depth of the plane of the triangle at texel 0, and its change per texel.
    float planeSlopeX;
    float planeSlopeY;
    float pointDepth;
    float depthBias;
    u32 pad0;
    u32 pad1;
    u32 pad2;
};

// 8 bytes: a cluster to draw into one face of a shadow map.
struct GpuShadowCluster
{
    u32 instanceAndFace; // The face is above GpuShadowInstanceBits.
    u32 meshletIndex;
};

// 32 bytes: root params of culling and drawing the shadow casters of one light and bin. Culling handles all bins and
// gets those of the first one.
struct GPU_ALIGN(16) GpuShadowPassParams
{
    GPU_PTR(GpuMeshPassParams) meshPassBda;
    GPU_PTR(GpuShadowCluster) clustersBda;
    GPU_PTR(GpuClusterDrawArgs) drawArgsBda; // One for each bin from here on.
    u32 lightIndex;
    u32 pad0;
};

// 160 bytes: the part of the sun shadow map on one plane of the hull. Matrix rows, for camera-relative positions.
// Depth is reversed: whatever is closer to the sun is greater.
struct GPU_ALIGN(16) GpuSunShadowFace
{
    GpuFloat4 relativeToClip[4];
    GpuFloat4 planeToClip[4]; // For plane equations: the inverse transpose of relativeToClip.
    GpuFloat4 exitDistance;   // Dot product with (position, 1): how far along the sunlight the plane is.
    GpuFloat4 tile;           // First texel in xy and size in zw.
};

// 848 bytes: root params of culling, drawing and sampling the sun shadow map.
struct GPU_ALIGN(16) GpuSunShadowParams
{
    GpuSunShadowFace faces[GpuSunShadowMaxFaces];
    GPU_PTR(GpuMeshPassParams) meshPassBda;
    GPU_PTR(GpuShadowCluster) clustersBda;
    u32 faceCount;
    u32 atlasSize;
    u32 textureIndex;
    u32 packedPlanes; // Which plane of the hull each face is, in GpuSunShadowPlaneBits.
    float metersPerDepth; // Depth * w * this is the height above the far end of the scene, towards the sun.
    u32 pad0;
    u32 pad1;
    u32 pad2;
};

// 16 bytes: root params of drawing one bin. Culling handles all bins and gets those of the first one.
struct GPU_ALIGN(16) GpuSunShadowDrawParams
{
    GPU_PTR(GpuSunShadowParams) sunShadowBda;
    GPU_PTR(GpuClusterDrawArgs) drawArgsBda; // One for each bin from here on.
};

// 96 bytes: what a shadow map says about a point.
struct GPU_ALIGN(16) GpuShadowProbeSample
{
    GpuShadowLookup lookup; // Only if the state is GpuShadowStateFiltered, like all below.
    u32 state; // GpuShadowState*
    u32 lightIndex; // Local lights only.
    u32 face;
    float visibility; // For every state.
    float mapDepth; // At the texel of the point.
    float texelSize; // On the surface, in world units.
    u32 pad0;
    u32 pad1;
};

// 3232 bytes: result of a shadow probe.
struct GPU_ALIGN(16) GpuShadowProbeResult
{
    u32 minHeight; // Float bits. Range of heights in the sun map; empty if the maximum is 0.
    u32 maxHeight;
    u32 hasSurface;
    u32 lampCount; // Lights whose range contains the point. Only the first GpuShadowProbeMaxLamps are listed.
    u32 instanceId; // Only when probing a pixel, like materialId.
    u32 materialId;
    float mapDepth; // Of the map texel that was asked for.
    u32 pad0;
    GpuFloat4 position; // Camera-relative.
    GpuFloat4 normal;
    GpuShadowProbeSample sun;
    GpuShadowProbeSample lamps[GpuShadowProbeMaxLamps];
};

// 80 bytes: root params of a shadow probe.
struct GPU_ALIGN(16) GpuShadowProbeParams
{
    GPU_PTR(GpuMeshPassParams) meshPassBda;
    GPU_PTR(GpuShadowProbeResult) resultBda;
    GpuFloat4 receiverPosition; // Camera-relative.
    GpuFloat4 receiverNormal;
    u32 pixelX;
    u32 pixelY;
    u32 flags;
    u32 mapTextureIndex;
    u32 mapTexelX;
    u32 mapTexelY;
    u32 pad0;
    u32 pad1;
};

// 20 bytes: layout of ImDrawVert.
struct GpuDebugUiVertex
{
    float positionX;
    float positionY;
    float texCoordU;
    float texCoordV;
    u32 colorRgba;
};

// 128 bytes: how to show a part of a shadow map in the debug UI.
struct GPU_ALIGN(16) GpuDebugUiMapView
{
    u32 mode; // GpuMapView*
    float rangeStart; // In world units.
    float rangeEnd;
    float metersPerDepth; // See GpuSunShadowParams.
    float faceSize; // Local lights: texels of a face, the part of it without the border, and the near plane distance.
    float faceScale;
    float nearPlaneDistance;
    u32 pad0;
    GpuFloat4 tile; // Sun: first texel in xy and size in zw.
    GpuFloat4 inverseW; // Sun: dot product with (x, y, 0, 1) in normalized device coordinates is 1 / w.
    GpuShadowLookup lookup; // Only textureIndex and the atlas size matter to modes other than GpuMapViewCompare.
};

// 176 bytes: root params of one debug UI draw.
struct GPU_ALIGN(16) GpuDebugUiParams
{
    GPU_PTR(GpuDebugUiVertex) verticesBda;
    GPU_PTR(u32) indicesBda;
    GPU_PTR(u32) textureBda; // RGBA8 texels, row by row.
    u32 textureWidth;
    u32 textureHeight;
    float screenWidth;
    float screenHeight;
    u32 pad0;
    u32 pad1;
    GpuDebugUiMapView mapView;
};

#if !defined(__SLANG__)
    static_assert(GpuMeshletMaxTriangles < (1u << GpuVisibilityTriangleBits), "Triangle indices must fit the texel.");
    static_assert(sizeof(GpuVertex) == 32u, "GpuVertex must be 32 bytes.");
    static_assert(sizeof(GpuMeshlet) == 32u, "GpuMeshlet must be 32 bytes.");
    static_assert(sizeof(GpuVisibleCluster) == 32u, "GpuVisibleCluster must be 32 bytes.");
    static_assert(sizeof(GpuClusterLod) == 8u, "GpuClusterLod must be 8 bytes.");
    static_assert(sizeof(GpuLodGroup) == 32u, "GpuLodGroup must be 32 bytes.");
    static_assert(sizeof(GpuMeshData) == 64u, "GpuMeshData must be 64 bytes.");
    static_assert(sizeof(GpuInstanceData) == 80u, "GpuInstanceData must be 80 bytes.");
    static_assert(sizeof(GpuClusterDrawArgs) == 32u, "GpuClusterDrawArgs must be 32 bytes.");
    static_assert(sizeof(GpuRetestCluster) == 8u, "GpuRetestCluster must be 8 bytes.");
    static_assert(sizeof(GpuCullingState) == 224u, "GpuCullingState must be 224 bytes.");
    static_assert(sizeof(GpuOcclusionView) == 64u, "GpuOcclusionView must be 64 bytes.");
    static_assert(sizeof(GpuDepthPyramidParams) == 48u, "GpuDepthPyramidParams must be 48 bytes.");
    static_assert(sizeof(GpuMeshPassParams) == 576u, "GpuMeshPassParams must be 576 bytes.");
    static_assert(sizeof(GpuAmbientOcclusionParams) == 208u, "GpuAmbientOcclusionParams must be 208 bytes.");
    static_assert(sizeof(GpuShadowCluster) == 8u, "GpuShadowCluster must be 8 bytes.");
    static_assert(sizeof(GpuShadowPassParams) == 32u, "GpuShadowPassParams must be 32 bytes.");
    static_assert(sizeof(GpuSunShadowFace) == 160u, "GpuSunShadowFace must be 160 bytes.");
    static_assert(sizeof(GpuSunShadowParams) == 848u, "GpuSunShadowParams must be 848 bytes.");
    static_assert(sizeof(GpuSunShadowDrawParams) == 16u, "GpuSunShadowDrawParams must be 16 bytes.");
    static_assert(sizeof(GpuMaterial) == 80u, "GpuMaterial must be 80 bytes.");
    static_assert(sizeof(GpuLight) == 48u, "GpuLight must be 48 bytes.");
    static_assert(sizeof(GpuCullTask) == 16u, "GpuCullTask must be 16 bytes.");
    static_assert(sizeof(GpuDebugUiVertex) == 20u, "GpuDebugUiVertex must be 20 bytes.");
    static_assert(sizeof(GpuShadowLookup) == 64u, "GpuShadowLookup must be 64 bytes.");
    static_assert(sizeof(GpuShadowProbeSample) == 96u, "GpuShadowProbeSample must be 96 bytes.");
    static_assert(sizeof(GpuShadowProbeResult) == 3232u, "GpuShadowProbeResult must be 3232 bytes.");
    static_assert(sizeof(GpuShadowProbeParams) == 80u, "GpuShadowProbeParams must be 80 bytes.");
    static_assert(sizeof(GpuDebugUiMapView) == 128u, "GpuDebugUiMapView must be 128 bytes.");
    static_assert(sizeof(GpuDebugUiParams) == 176u, "GpuDebugUiParams must be 176 bytes.");
#endif
