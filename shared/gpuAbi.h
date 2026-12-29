#pragma once

#if defined(__SLANG__)
    #define GPU_ALIGN(n)
    #define GPU_CONSTEXPR static const
    typedef uint u32;
    typedef uint64_t u64;
#else // CPU
    #include "shared/baseTypes.h"
    #define GPU_ALIGN(n) alignas(n)
    #define GPU_CONSTEXPR constexpr
#endif


GPU_CONSTEXPR u32 GpuMeshletMaxVertices = 64u;
GPU_CONSTEXPR u32 GpuMeshletMaxTriangles = 124u;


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

// 32 bytes: two entries per 64-byte cache line.
struct GPU_ALIGN(16) GpuVisibleCluster
{
    u64 groupBda;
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

struct GPU_ALIGN(16) GpuFloat4
{
    float x;
    float y;
    float z;
    float w;
};

// 48 bytes: rows of the 3x4 transform from mesh space to camera-relative world space (rotation + translation only).
struct GPU_ALIGN(16) GpuInstanceData
{
    GpuFloat4 localToRelative[3];
};

// 112 bytes: root params for meshlet.slang passed via BDA pointer.
struct GPU_ALIGN(16) GpuMeshPassParams
{
    u64 verticesBda;
    u64 meshletVerticesBda;
    u64 meshletTrianglesBda;
    u64 meshletsBda;
    u64 instancesBda;
    u64 pad0;
    GpuFloat4 relativeToClip[4]; // Matrix rows.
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
    u64 fontBda;
    u64 glyphsBda;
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
    static_assert(sizeof(GpuInstanceData) == 48u, "GpuInstanceData must be 48 bytes.");
    static_assert(sizeof(GpuMeshPassParams) == 112u, "GpuMeshPassParams must be 112 bytes.");
    static_assert(sizeof(GpuDebugTextGlyph) == 32u, "GpuDebugTextGlyph must be 32 bytes.");
    static_assert(sizeof(GpuDebugTextParams) == 32u, "GpuDebugTextParams must be 32 bytes.");
#endif
