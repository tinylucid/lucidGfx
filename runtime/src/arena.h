#pragma once

#include "shared/baseTypes.h"


// Bump allocator. There is one arena for the whole runtime, mapped once at startup; everything else is carved from it.
struct Arena
{
    u8 *pBytes;
    u64 capacityBytes;
    u64 usedBytes;
};

[[nodiscard]] bool arenaCreate(u64 capacityBytes, Arena *pOutArena);
void arenaDestroy(Arena *pArena);
// The alignment must be a power of two. Returns null if the arena is full. The memory is zeroed unless the arena has
// been reset before.
[[nodiscard]] void *arenaAlloc(Arena *pArena, u64 sizeBytes, u64 alignment);
// Reserves a part of the parent for short-lived data that is discarded with arenaReset. Never destroy it separately.
[[nodiscard]] bool arenaCreateChild(Arena *pParent, u64 capacityBytes, Arena *pOutArena);
void arenaReset(Arena *pArena);
