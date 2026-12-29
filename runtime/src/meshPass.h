#pragma once

#include "runtime/src/gfx.h"
#include "shared/baseTypes.h"

#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>


constexpr u32 MeshPassFrameSlots = 2u;

struct MeshPassDrawDesc
{
    glm::dvec3 cameraPosition;
    glm::dvec3 instancePosition;
    glm::mat3 instanceRotation;
    glm::mat4 relativeToClip; // From camera-relative world space to reverse-Z clip space.
    u32 frameSlot;
};

struct MeshPass
{
    DISALLOW_COPY_AND_MOVE(MeshPass);

    MeshPass() = default;

    GfxDevice *pDevice = nullptr;
    GfxPso *pPso = nullptr;
    GfxGpuHeap geometryHeap{};
    GfxGpuHeap frameHeaps[MeshPassFrameSlots]{};
    u64 verticesAddress = 0u;
    u64 meshletVerticesAddress = 0u;
    u64 meshletTrianglesAddress = 0u;
    u64 meshletsAddress = 0u;
    u32 meshletCount = 0u;
    glm::vec3 boundsCenter{ 0.0f };
    f32 boundsRadius = 0.0f;
};

// Loads a .meshbin and uploads it to VRAM. Blocks until the upload has finished.
[[nodiscard]] bool meshPassCreate(GfxDevice *pDevice,
                                  const char *pMeshPath,
                                  const GfxShaderStage *pMeshShader,
                                  const GfxShaderStage *pFragmentShader,
                                  GfxFormat colorFormat,
                                  MeshPass *pOutPass);
// Keeps the current shaders on failure. The GPU must have finished all frames that drew the pass.
[[nodiscard]] bool meshPassSetShaders(MeshPass *pPass,
                                      const GfxShaderStage *pMeshShader,
                                      const GfxShaderStage *pFragmentShader,
                                      GfxFormat colorFormat);
void meshPassDestroy(MeshPass *pPass);

// Must be called inside a rendering scope with a depth attachment cleared to 0.
void meshPassDraw(MeshPass *pPass, GfxCommandBuffer *pCommands, const MeshPassDrawDesc *pDesc);
