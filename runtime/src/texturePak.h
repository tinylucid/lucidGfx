#pragma once

#include "runtime/src/arena.h"
#include "runtime/src/gfx.h"
#include "shared/baseTypes.h"


// All textures of a scene, resident in VRAM.
struct TexturePak
{
    GfxRenderView **ppTextures; // In the order of the file.
    u32 textureCount;
    u64 sizeBytes;
};

// Uploads a .texpak and blocks until that has finished. The file must hold exactly expectedCount textures. Loads all of
// them or none. The array comes from the arena, so load a pak only once.
[[nodiscard]] bool texturePakLoad(GfxDevice *pDevice, Arena *pArena, const char *pPath, u32 expectedCount,
                                  TexturePak *pOutPak);
void texturePakDestroy(TexturePak *pPak);
