#include "runtime/src/arena.h"
#include "runtime/src/platform.h"


bool arenaCreate(u64 capacityBytes, Arena *pOutArena)
{
    if (pOutArena == nullptr)
    {
        return false;
    }

    *pOutArena = Arena{};
    pOutArena->pBytes = static_cast<u8*>(platformMemoryAlloc(capacityBytes));
    if (pOutArena->pBytes == nullptr)
    {
        return false;
    }
    pOutArena->capacityBytes = capacityBytes;
    return true;
}

void arenaDestroy(Arena *pArena)
{
    if (pArena == nullptr)
    {
        return;
    }

    platformMemoryFree(pArena->pBytes, pArena->capacityBytes);
    *pArena = Arena{};
}

void *arenaAlloc(Arena *pArena, u64 sizeBytes, u64 alignment)
{
    if ((pArena == nullptr) || (pArena->pBytes == nullptr) || (sizeBytes == 0u))
    {
        return nullptr;
    }

    // The mapping is page aligned, so aligning the offset is enough for alignments up to a page.
    const u64 offsetBytes = alignUp64(pArena->usedBytes, alignment);
    if ((offsetBytes > pArena->capacityBytes) || (sizeBytes > (pArena->capacityBytes - offsetBytes)))
    {
        platformLogError("The runtime memory arena is full.");
        return nullptr;
    }

    pArena->usedBytes = offsetBytes + sizeBytes;
    return pArena->pBytes + offsetBytes;
}

bool arenaCreateChild(Arena *pParent, u64 capacityBytes, Arena *pOutArena)
{
    if (pOutArena == nullptr)
    {
        return false;
    }

    // Page alignment keeps the alignment guarantee of arenaAlloc for the child.
    *pOutArena = Arena{};
    pOutArena->pBytes = static_cast<u8*>(arenaAlloc(pParent, capacityBytes, AssetDiskAlignmentBytes));
    if (pOutArena->pBytes == nullptr)
    {
        return false;
    }
    pOutArena->capacityBytes = capacityBytes;
    return true;
}

void arenaReset(Arena *pArena)
{
    if (pArena != nullptr)
    {
        pArena->usedBytes = 0u;
    }
}
