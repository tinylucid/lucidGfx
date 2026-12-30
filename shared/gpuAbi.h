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

// Visibility buffer texel (RG32_UINT): r = index into the visible cluster list, g = triangle index in the meshlet.
GPU_CONSTEXPR u32 GpuInvalidCluster = 0xFFFFFFFFu;

GPU_CONSTEXPR u32 GpuShadingModeLit = 0u;
GPU_CONSTEXPR u32 GpuShadingModeMeshletId = 1u;
GPU_CONSTEXPR u32 GpuShadingModeTriangleId = 2u;
GPU_CONSTEXPR u32 GpuShadingModeNormal = 3u;
GPU_CONSTEXPR u32 GpuShadingModeCount = 4u;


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

// 32 bytes: two entries per 64-byte cache line. The list is appended to by every culling phase of a frame, so an index
// identifies a cluster in the visibility buffer regardless of the phase that drew it.
struct GPU_ALIGN(16) GpuVisibleCluster
{
    GPU_PTR(GpuMeshData) groupBda; // Mesh that contains the cluster.
    u32 instanceId;
    u32 localClusterIndex;
    u32 materialId;
    u32 flags;
    u32 pad0;
    u32 pad1;
};

// 16 bytes: universal push-data payload for vkCmdPushDataEXT.
struct GPU_ALIGN(8) GpuPassPushData
{
    u64 frameParamsBda;
    u64 passParamsBda;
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

// 32 bytes: addresses of the geometry arrays of one mesh.
struct GPU_ALIGN(16) GpuMeshData
{
    GPU_PTR(GpuVertex) verticesBda;
    GPU_PTR(u32) meshletVerticesBda;
    GPU_PTR(u32) meshletTrianglesBda;
    GPU_PTR(GpuMeshlet) meshletsBda;
};

// 64 bytes: localToRelative holds the rows of the 3x4 transform from mesh space to camera-relative world space
// (rotation + translation only).
struct GPU_ALIGN(16) GpuInstanceData
{
    GpuFloat4 localToRelative[3];
    GPU_PTR(GpuMeshData) meshBda;
    u32 meshletCount;
    u32 pad0;
};

// 32 bytes: indirect mesh draw of one culling phase. Starts with VkDrawMeshTasksIndirectCommandEXT.
struct GPU_ALIGN(16) GpuClusterDrawArgs
{
    u32 groupCountX;
    u32 groupCountY;
    u32 groupCountZ;
    u32 clusterCount;
    u32 firstCluster; // Offset of this phase in the visible cluster list.
    u32 pad0;
    u32 pad1;
    u32 pad2;
};

// 256 bytes: root params shared by the visibility and shading passes, passed via BDA pointer.
struct GPU_ALIGN(16) GpuMeshPassParams
{
    GPU_PTR(GpuInstanceData) instancesBda;
    GPU_PTR(GpuVisibleCluster) visibleClustersBda;
    GPU_PTR(GpuClusterDrawArgs) drawArgsBda;
    u32 shadingMode;
    u32 pad0;
    GpuFloat4 relativeToClip[4];  // Matrix rows.
    GpuFloat4 frustumPlanes[5];   // Left, right, top, bottom, near in camera-relative space; normals point inside.
    GpuFloat4 pixelToRelative[3]; // View ray direction = x * [0] + y * [1] + [2] for pixel coordinates xy.
    u32 visibilityTextureIndex;
    u32 outputTextureIndex;
    u32 viewportWidth;
    u32 viewportHeight;
    u32 pad1;
    u32 pad2;
    u32 pad3;
    u32 pad4;
};

// 16 bytes: root params of one per-instance culling dispatch.
struct GPU_ALIGN(16) GpuClusterCullParams
{
    GPU_PTR(GpuMeshPassParams) passParamsBda;
    u32 instanceIndex;
    u32 pad0;
};

// 32 bytes: single GPU-driven debug text glyph or solid rectangle (glyphIndex == 0xFFFFFFFF).
struct GPU_ALIGN(16) GpuDebugTextGlyph
{
    float posX;
    float posY;
    float sizeX;
    float sizeY;
    u32 glyphIndex;
    u32 colorRgba;
    u32 pad0;
    u32 pad1;
};

// 32 bytes: root params for debugText.slang passed via BDA pointer.
struct GPU_ALIGN(16) GpuDebugTextParams
{
    GPU_PTR(u64) fontBda; // One 8x8 bitmap per glyph.
    GPU_PTR(GpuDebugTextGlyph) glyphsBda;
    float screenWidth;
    float screenHeight;
    u32 glyphCount;
    u32 pad0;
};

#if !defined(__SLANG__)
    static_assert(sizeof(GpuVertex) == 32u, "GpuVertex must be 32 bytes.");
    static_assert(sizeof(GpuMeshlet) == 32u, "GpuMeshlet must be 32 bytes.");
    static_assert(sizeof(GpuVisibleCluster) == 32u, "GpuVisibleCluster must be 32 bytes.");
    static_assert(sizeof(GpuPassPushData) == 16u, "GpuPassPushData must be 16 bytes.");
    static_assert(sizeof(GpuMeshData) == 32u, "GpuMeshData must be 32 bytes.");
    static_assert(sizeof(GpuInstanceData) == 64u, "GpuInstanceData must be 64 bytes.");
    static_assert(sizeof(GpuClusterDrawArgs) == 32u, "GpuClusterDrawArgs must be 32 bytes.");
    static_assert(sizeof(GpuMeshPassParams) == 256u, "GpuMeshPassParams must be 256 bytes.");
    static_assert(sizeof(GpuClusterCullParams) == 16u, "GpuClusterCullParams must be 16 bytes.");
    static_assert(sizeof(GpuDebugTextGlyph) == 32u, "GpuDebugTextGlyph must be 32 bytes.");
    static_assert(sizeof(GpuDebugTextParams) == 32u, "GpuDebugTextParams must be 32 bytes.");
#endif
