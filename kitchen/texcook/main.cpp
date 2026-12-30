#include "common/kitchenIo.h"
#include "texcook/ddsImport.h"

#define CGLTF_IMPLEMENTATION
#include <cgltf.h>
#include <filesystem>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>


static bool findTexturePaths(const char *pInput, std::vector<std::string> *pOutPaths);
static const cgltf_image *findDdsImage(const cgltf_data &data, const cgltf_texture &texture);
static bool cookTextures(const std::vector<std::string> &paths, const char *pOutput, bool showStats);
static void printUsage();

int main(int argc, char **ppArgv)
{
    const char *pInput = kitchenFindArgValue(argc, ppArgv, "--input");
    const char *pOutput = kitchenFindArgValue(argc, ppArgv, "--output");
    if ((pInput == nullptr) || (pOutput == nullptr))
    {
        printUsage();
        return 1;
    }

    std::vector<std::string> paths;
    const bool ok = findTexturePaths(pInput, &paths) &&
                    cookTextures(paths, pOutput, kitchenHasArgFlag(argc, ppArgv, "--stats"));
    return ok ? 0 : 1;
}

// One path per glTF texture, in the order that meshcook refers to them.
static bool findTexturePaths(const char *pInput, std::vector<std::string> *pOutPaths)
{
    const cgltf_options options{};
    cgltf_data *pData = nullptr;
    if (cgltf_parse_file(&options, pInput, &pData) != cgltf_result_success)
    {
        fprintf(stderr, "Failed to read '%s'.\n", pInput);
        return false;
    }

    const std::filesystem::path sceneDir = std::filesystem::path(pInput).parent_path();
    bool ok = true;
    for (usize i = 0u; ok && (i < pData->textures_count); i += 1u)
    {
        const cgltf_image *pImage = findDdsImage(*pData, pData->textures[i]);
        ok = (pImage != nullptr) && (pImage->uri != nullptr);
        if (ok)
        {
            std::string uri = pImage->uri;
            uri.resize(cgltf_decode_uri(uri.data()));
            pOutPaths->push_back((sceneDir / uri).string());
        }
        else
        {
            fprintf(stderr, "Texture %zu has no image file.\n", i);
        }
    }
    cgltf_free(pData);
    return ok;
}

// MSFT_texture_dds keeps the index of the image in an extension, which cgltf only returns as text: {"source": 1}
static const cgltf_image *findDdsImage(const cgltf_data &data, const cgltf_texture &texture)
{
    static constexpr const char *SourceKey = "\"source\"";
    for (usize i = 0u; i < texture.extensions_count; i += 1u)
    {
        const cgltf_extension &extension = texture.extensions[i];
        const char *pKey = (strcmp(extension.name, "MSFT_texture_dds") == 0) ? strstr(extension.data, SourceKey)
                                                                              : nullptr;
        const char *pColon = (pKey != nullptr) ? strchr(pKey, ':') : nullptr;
        if (pColon != nullptr)
        {
            const usize imageIndex = strtoul(pColon + 1, nullptr, 10);
            return (imageIndex < data.images_count) ? &data.images[imageIndex] : nullptr;
        }
    }
    return texture.image;
}

static bool cookTextures(const std::vector<std::string> &paths, const char *pOutput, bool showStats)
{
    // Reserving the size of all files up front avoids copying gigabytes whenever the vector grows.
    u64 maxSizeBytes = sizeof(AssetTexturePakHeader) + (paths.size() * sizeof(AssetTexture)) + AssetDiskAlignmentBytes;
    for (const std::string &path : paths)
    {
        std::error_code error;
        const u64 fileSizeBytes = std::filesystem::file_size(path, error);
        maxSizeBytes += error ? 0u : alignUp64(fileSizeBytes, AssetDiskAlignmentBytes);
    }

    AssetTexturePakHeader header{};
    header.texturesOffsetBytes = sizeof(AssetTexturePakHeader);
    header.textureCount = static_cast<u32>(paths.size());

    std::vector<AssetTexture> textures;
    std::vector<u8> pak;
    pak.reserve(maxSizeBytes);
    pak.resize(sizeof(AssetTexturePakHeader) + (paths.size() * sizeof(AssetTexture)));
    for (const std::string &path : paths)
    {
        SourceTexture source;
        if (!ddsImport(path, &source))
        {
            return false;
        }

        pak.resize(alignUp64(pak.size(), AssetDiskAlignmentBytes));
        AssetTexture texture{};
        texture.offsetBytes = pak.size();
        texture.sizeBytes = source.bytes.size();
        texture.width = source.width;
        texture.height = source.height;
        texture.mipCount = source.mipCount;
        texture.format = static_cast<u32>(source.format);
        textures.push_back(texture);
        pak.insert(pak.end(), source.bytes.begin(), source.bytes.end());
    }

    header.blob.magic = AssetMagicTexturePak;
    header.blob.version = AssetFormatVersionTexturePak;
    header.blob.headerSizeBytes = static_cast<u32>(sizeof(AssetTexturePakHeader));
    header.blob.payloadOffsetBytes = sizeof(AssetTexturePakHeader);
    header.blob.payloadSizeBytes = pak.size() - sizeof(AssetTexturePakHeader);
    memcpy(pak.data(), &header, sizeof(header));
    if (!textures.empty())
    {
        memcpy(pak.data() + header.texturesOffsetBytes, textures.data(), textures.size() * sizeof(AssetTexture));
    }
    if (!kitchenWriteFileAtomic(pOutput, pak.data(), pak.size()))
    {
        return false;
    }

    if (showStats)
    {
        printf("%s: %zu textures, %.2f MiB\n", pOutput, textures.size(),
               static_cast<f64>(pak.size()) / (1024.0 * 1024.0));
    }
    return true;
}

static void printUsage()
{
    fprintf(stderr, "Usage: texcook --input <file.gltf|file.glb> --output <file.texpak> [--stats]\n");
}
