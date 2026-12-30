#include "texcook/ddsImport.h"
#include "common/kitchenIo.h"

#include <algorithm>
#include <stdio.h>
#include <string.h>


static constexpr u32 DdsMagic = 0x20534444u;       // 'DDS '
static constexpr u32 DdsFourCcDx10 = 0x30315844u;  // 'DX10'
static constexpr u32 DxgiFormatBc7Unorm = 98u;
static constexpr u32 DxgiFormatBc7UnormSrgb = 99u;
static constexpr u32 DdsDimensionTexture2d = 3u;

struct DdsPixelFormat
{
    u32 sizeBytes;
    u32 flags;
    u32 fourCc;
    u32 bitCount;
    u32 masks[4];
};

// File magic, DDS_HEADER and DDS_HEADER_DXT10.
struct DdsFileHeader
{
    u32 magic;
    u32 headerSizeBytes;
    u32 flags;
    u32 height;
    u32 width;
    u32 pitch;
    u32 depth;
    u32 mipCount;
    u32 reserved1[11];
    DdsPixelFormat pixelFormat;
    u32 caps[4];
    u32 reserved2;
    u32 dxgiFormat;
    u32 dimension;
    u32 miscFlags;
    u32 arraySize;
    u32 miscFlags2;
};

static_assert(sizeof(DdsFileHeader) == 148u, "DdsFileHeader must match the file layout.");

bool ddsImport(const std::string &path, SourceTexture *pOutTexture)
{
    std::vector<u8> file;
    if (!kitchenReadEntireFile(path, file))
    {
        return false;
    }

    DdsFileHeader header{};
    if (file.size() < sizeof(header))
    {
        fprintf(stderr, "'%s' is not a .dds file.\n", path.c_str());
        return false;
    }
    memcpy(&header, file.data(), sizeof(header));

    const bool isBc7 = (header.dxgiFormat == DxgiFormatBc7Unorm) || (header.dxgiFormat == DxgiFormatBc7UnormSrgb);
    if ((header.magic != DdsMagic) || (header.pixelFormat.fourCc != DdsFourCcDx10) || !isBc7 ||
        (header.dimension != DdsDimensionTexture2d) || (header.arraySize != 1u) || (header.width == 0u) ||
        (header.height == 0u))
    {
        fprintf(stderr, "'%s' is not a 2D BC7 .dds file. Encoding other images is not supported yet.\n",
                path.c_str());
        return false;
    }

    u32 maxMipCount = 1u;
    while ((std::max(header.width, header.height) >> maxMipCount) > 0u)
    {
        maxMipCount += 1u;
    }
    pOutTexture->width = header.width;
    pOutTexture->height = header.height;
    pOutTexture->mipCount = std::clamp(header.mipCount, 1u, maxMipCount);
    pOutTexture->format = (header.dxgiFormat == DxgiFormatBc7UnormSrgb) ? AssetTextureFormat::Bc7Srgb
                                                                        : AssetTextureFormat::Bc7Unorm;

    u64 sizeBytes = 0u;
    for (u32 mip = 0u; mip < pOutTexture->mipCount; mip += 1u)
    {
        sizeBytes += assetGetTextureMipSizeBytes(header.width, header.height, mip);
    }
    if (sizeBytes > (file.size() - sizeof(header)))
    {
        fprintf(stderr, "'%s' is truncated.\n", path.c_str());
        return false;
    }
    const u8 *pData = file.data() + sizeof(header);
    pOutTexture->bytes.assign(pData, pData + sizeBytes);
    return true;
}
