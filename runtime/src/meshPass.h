#pragma once

#include "runtime/src/gfx.h"
#include "shared/baseTypes.h"

#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>


constexpr u32 MeshPassFrameSlots = 2u;
constexpr u32 MeshPassMaxMeshes = 8u;
constexpr u32 MeshPassMaxInstances = 8u;

struct MeshPassInstance
{
    glm::dvec3 position;
    glm::mat3 rotation;
    u32 meshIndex;
};

struct MeshPassDrawDesc
{
    glm::dvec3 cameraPosition;
    glm::mat4 relativeToClip; // From camera-relative world space to reverse-Z clip space.
    const MeshPassInstance *pInstances;
    u32 instanceCount;
    u32 frameSlot;
};

struct MeshPassMesh
{
    GfxGpuHeap geometryHeap;
    u64 verticesAddress;
    u64 meshletVerticesAddress;
    u64 meshletTrianglesAddress;
    u64 meshletsAddress;
    u32 meshletCount;
    glm::vec3 boundsCenter;
    f32 boundsRadius;
};

struct MeshPass
{
    DISALLOW_COPY_AND_MOVE(MeshPass);

    MeshPass() = default;

    GfxDevice *pDevice = nullptr;
    GfxPso *pPso = nullptr;
    GfxGpuHeap frameHeaps[MeshPassFrameSlots]{};
    MeshPassMesh meshes[MeshPassMaxMeshes]{};
    u32 meshCount = 0u;
};

[[nodiscard]] bool meshPassCreate(GfxDevice *pDevice,
                                  const GfxShaderStage *pMeshShader,
                                  const GfxShaderStage *pFragmentShader,
                                  GfxFormat colorFormat,
                                  MeshPass *pOutPass);
// Appends a .meshbin to pPass->meshes and uploads it to VRAM. Blocks until the upload has finished.
[[nodiscard]] bool meshPassAddMesh(MeshPass *pPass, const char *pMeshPath);
// Keeps the current shaders on failure. The GPU must have finished all frames that drew the pass.
[[nodiscard]] bool meshPassSetShaders(MeshPass *pPass,
                                      const GfxShaderStage *pMeshShader,
                                      const GfxShaderStage *pFragmentShader,
                                      GfxFormat colorFormat);
void meshPassDestroy(MeshPass *pPass);

// Must be called at most once per frame, inside a rendering scope with a depth attachment cleared to 0.
void meshPassDraw(MeshPass *pPass, GfxCommandBuffer *pCommands, const MeshPassDrawDesc *pDesc);
