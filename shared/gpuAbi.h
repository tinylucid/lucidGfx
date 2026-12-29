#pragma once

#if defined(__SLANG__)
    #define GPU_ALIGN(n)
    typedef uint u32;
    typedef uint64_t u64;
#else // CPU
    #include "shared/baseTypes.h"
    #define GPU_ALIGN(n) alignas(n)
#endif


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
    static_assert(sizeof(GpuDebugTextGlyph) == 32u, "GpuDebugTextGlyph must be 32 bytes.");
    static_assert(sizeof(GpuDebugTextParams) == 32u, "GpuDebugTextParams must be 32 bytes.");
#endif
