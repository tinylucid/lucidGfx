#pragma once

#include <stddef.h>
#include <stdint.h>


// --- General types ---------------------------------------------------------------------------------------------------

typedef int8_t  i8;
typedef int16_t i16;
typedef int32_t i32;
typedef int64_t i64;

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;

typedef float  f32;
typedef double f64;

typedef size_t    usize;
typedef ptrdiff_t isize;
typedef uintptr_t uptr;

#define DISALLOW_COPY_AND_MOVE(T) \
    T(const T&) = delete; \
    T& operator=(const T&) = delete; \
    T(T&&) = delete; \
    T& operator=(T&&) = delete

#define ARRAY_COUNT(arr) (static_cast<u32>(sizeof(arr) / sizeof((arr)[0])))

constexpr u32 alignUp32(u32 value, u32 alignment)
{
    return (value + (alignment - 1u)) & ~(alignment - 1u);
}

constexpr u64 alignUp64(u64 value, u64 alignment)
{
    return (value + (alignment - 1ull)) & ~(alignment - 1ull);
}


// --- Asset types -----------------------------------------------------------------------------------------------------

constexpr u32 AssetMagicShdr = 0x52444853u; // 'SHDR'
constexpr u32 AssetMagicMesh = 0x4853454Du; // 'MESH'
constexpr u32 AssetMagicPak = 0x4B415047u;  // 'GPAK'
constexpr u32 AssetMagicTexturePak = 0x4B415054u; // 'TPAK'

constexpr u32 AssetFormatVersionShdr = 2u;
constexpr u32 AssetFormatVersionMesh = 3u;
constexpr u32 AssetFormatVersionPak = 3u;
constexpr u32 AssetFormatVersionTexturePak = 1u;

constexpr u32 AssetDiskAlignmentBytes = 4096u;
constexpr u32 AssetGpuAlignmentBytes = 16u;
constexpr u32 AssetEntryPointMaxBytes = 64u;

// AssetBlobHeader::flags bits for .shdr files.
constexpr u32 AssetShaderFlagDebugInfo = 1u << 0u;

enum class AssetShaderStage : u32
{
    Vertex = 0u,
    Mesh = 1u,
    Fragment = 2u,
    Compute = 3u,
    Count = 4u
};

struct alignas(16) AssetBlobHeader
{
    u64 payloadSizeBytes;
    u64 payloadOffsetBytes;
    u32 magic;
    u32 version;
    u32 headerSizeBytes;
    u32 flags;
};

static_assert(sizeof(AssetBlobHeader) == 32u, "AssetBlobHeader must be 32 bytes.");

struct alignas(16) AssetShaderHeader
{
    AssetBlobHeader blob;
    u32 stage;
    u32 pushDataSizeBytes;
    u32 workgroupSizeX;
    u32 workgroupSizeY;
    u32 workgroupSizeZ;
    u32 spvSizeBytes;
    u32 spvOffsetBytes;
    u32 reserved;
    char entryPoint[AssetEntryPointMaxBytes];
};

static_assert(sizeof(AssetShaderHeader) == 128u, "AssetShaderHeader must be 128 bytes.");

// Section offsets are relative to the start of the file and aligned to AssetGpuAlignmentBytes. The payload is
// contiguous, so it can be uploaded with a single copy. The meshlets of all LODs share one vertex array.
struct alignas(16) AssetMeshHeader
{
    AssetBlobHeader blob;
    u64 verticesOffsetBytes;
    u64 meshletVerticesOffsetBytes;
    u64 meshletTrianglesOffsetBytes;
    u64 meshletsOffsetBytes;
    u64 clusterLodsOffsetBytes; // One GpuClusterLod per meshlet.
    u64 lodGroupsOffsetBytes;
    u32 vertexCount;
    u32 meshletVertexCount;
    u32 meshletTriangleCount;
    u32 meshletCount;
    float boundsCenter[3];
    float boundsRadius;
    u32 lodGroupCount;
    u32 lodLevelCount;
    u32 sourceTriangleCount; // Triangles of the finest LOD.
    u32 reserved;
};

static_assert(sizeof(AssetMeshHeader) == 128u, "AssetMeshHeader must be 128 bytes.");

// AssetPakMaterial::flags bits.
constexpr u32 AssetMaterialFlagDoubleSided = 1u << 0u;
constexpr u32 AssetMaterialFlagAlphaMask = 1u << 1u;
constexpr u32 AssetMaterialFlagAlphaBlend = 1u << 2u;

// A complete .meshbin blob inside the pak, aligned to AssetDiskAlignmentBytes.
struct alignas(16) AssetPakMesh
{
    u64 offsetBytes;
    u64 sizeBytes;
};

static_assert(sizeof(AssetPakMesh) == 16u, "AssetPakMesh must be 16 bytes.");

constexpr u32 AssetInvalidTexture = 0xFFFFFFFFu;

// Specular-glossiness material. Textures are multiplied by the factors and are indices into the texture pak that was
// cooked from the same scene, or AssetInvalidTexture.
struct alignas(16) AssetPakMaterial
{
    f32 diffuse[3];
    f32 alpha;
    f32 specular[3];
    f32 glossiness;
    f32 emissive[3];
    f32 alphaCutoff;
    f32 transmission; // Part of the light that passes through, like glass.
    u32 flags;
    u32 diffuseTexture;    // Alpha in a.
    u32 specularTexture;   // Glossiness in a.
    u32 normalTexture;
    u32 emissiveTexture;
    u32 reserved[2];
};

static_assert(sizeof(AssetPakMaterial) == 80u, "AssetPakMaterial must be 80 bytes.");

// World transform: scale, then rotation, then translation.
struct alignas(16) AssetPakInstance
{
    f64 position[3];
    f32 rotation[4]; // Unit quaternion, xyzw.
    f32 scale;
    u32 meshIndex;
    u32 materialIndex;
    u32 reserved[3];
};

static_assert(sizeof(AssetPakInstance) == 64u, "AssetPakInstance must be 64 bytes.");

// A point or spot light. Towards a point at an angle to the direction, the intensity is multiplied by
// saturate(cos(angle) * spotScale + spotOffset)^2. Point lights have a scale of 0 and an offset of 1.
struct alignas(16) AssetPakLight
{
    f64 position[3];
    f32 range; // The light fades out towards this distance.
    f32 spotScale;
    f32 intensity[3]; // Linear color in candela.
    f32 spotOffset;
    f32 direction[3]; // Unit vector, away from the light.
    u32 reserved;
};

static_assert(sizeof(AssetPakLight) == 64u, "AssetPakLight must be 64 bytes.");

// A scene. Offsets are relative to the start of the file.
struct alignas(16) AssetPakHeader
{
    AssetBlobHeader blob;
    u64 meshesOffsetBytes;
    u64 materialsOffsetBytes;
    u64 instancesOffsetBytes;
    u64 lightsOffsetBytes;
    u64 meshBlobsOffsetBytes; // All mesh blobs are in one contiguous range from here to the end of the file.
    u32 meshCount;
    u32 materialCount;
    u32 instanceCount;
    u32 hasCamera;
    f64 boundsCenter[3];
    f64 cameraPosition[3];
    f32 cameraRotation[4]; // Unit quaternion, xyzw. The camera looks along its -Z axis.
    f32 boundsRadius;
    u32 textureCount; // In the texture pak of the same scene.
    u32 lightCount; // Without the sun.
    u32 hasSun;
    f32 sunDirection[3]; // Unit vector, away from the sun.
    f32 sunIlluminance[3]; // Linear color in lux.
    u32 reserved[2];
};

static_assert(sizeof(AssetPakHeader) == 208u, "AssetPakHeader must be 208 bytes.");

enum class AssetTextureFormat : u32
{
    Bc7Unorm = 0u,
    Bc7Srgb = 1u,
    Count = 2u
};

// The mips follow each other without padding, largest first. The data is aligned to AssetDiskAlignmentBytes.
struct alignas(16) AssetTexture
{
    u64 offsetBytes;
    u64 sizeBytes;
    u32 width;
    u32 height;
    u32 mipCount;
    u32 format; // AssetTextureFormat
};

static_assert(sizeof(AssetTexture) == 32u, "AssetTexture must be 32 bytes.");

// Textures of a scene, kept apart from its geometry so that neither needs repacking when the other changes.
struct alignas(16) AssetTexturePakHeader
{
    AssetBlobHeader blob;
    u64 texturesOffsetBytes;
    u32 textureCount;
    u32 reserved;
};

static_assert(sizeof(AssetTexturePakHeader) == 48u, "AssetTexturePakHeader must be 48 bytes.");

// All formats have 4x4 blocks of 16 bytes.
constexpr u64 assetGetTextureMipSizeBytes(u32 width, u32 height, u32 mip)
{
    const u64 mipWidth = ((width >> mip) > 0u) ? (width >> mip) : 1u;
    const u64 mipHeight = ((height >> mip) > 0u) ? (height >> mip) : 1u;
    return ((mipWidth + 3u) / 4u) * ((mipHeight + 3u) / 4u) * 16u;
}

inline bool assetValidateBlobHeader(const AssetBlobHeader *pHeader, u32 expectedMagic, u32 expectedVersion,
                                    u32 expectedHeaderSize, u64 totalFileBytes)
{
    if (pHeader == nullptr)
    {
        return false;
    }

    if (pHeader->magic != expectedMagic)
    {
        return false;
    }

    if (pHeader->version != expectedVersion)
    {
        return false;
    }

    if (pHeader->headerSizeBytes != expectedHeaderSize)
    {
        return false;
    }

    const bool payloadFits = (pHeader->payloadOffsetBytes >= expectedHeaderSize) &&
                             (pHeader->payloadOffsetBytes <= totalFileBytes) &&
                             (pHeader->payloadSizeBytes   <= (totalFileBytes - pHeader->payloadOffsetBytes));

    return payloadFits;
}
