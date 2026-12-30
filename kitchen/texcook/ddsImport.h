#pragma once

#include "shared/baseTypes.h"

#include <string>
#include <vector>


struct SourceTexture
{
    u32 width;
    u32 height;
    u32 mipCount;
    AssetTextureFormat format;
    std::vector<u8> bytes; // Laid out like the data of an AssetTexture.
};

// Reads a 2D .dds file that is already compressed to BC7. The header must tell whether it is sRGB.
bool ddsImport(const std::string &path, SourceTexture *pOutTexture);
