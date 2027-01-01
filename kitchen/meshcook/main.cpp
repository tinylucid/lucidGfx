#include "common/kitchenIo.h"
#include "meshcook/gltfImport.h"
#include "meshcook/meshBlob.h"
#include "meshcook/meshletBuild.h"
#include "meshcook/meshTypes.h"
#include "meshcook/objImport.h"
#include "meshcook/pakBuild.h"

#include <float.h>
#include <stdio.h>
#include <string>
#include <vector>


static bool cookMesh(const char *pInput, const char *pOutput, bool showStats);
static bool cookScene(const char *pInput, const char *pOutput, bool showStats);
static bool hasExtension(const std::string &path, const char *pExtension);
static void printStats(const char *pOutput, const MeshletMesh &mesh, usize blobSizeBytes);
static void printLodStats(const MeshletMesh &mesh);
static void printUsage();

int main(int argc, char **ppArgv)
{
    const char *pInput = kitchenFindArgValue(argc, ppArgv, "--input");
    const char *pOutput = kitchenFindArgValue(argc, ppArgv, "--output");
    const bool showStats = kitchenHasArgFlag(argc, ppArgv, "--stats");

    if ((pInput == nullptr) || (pOutput == nullptr))
    {
        printUsage();
        return 1;
    }

    const bool isScene = hasExtension(pInput, ".gltf") || hasExtension(pInput, ".glb");
    const bool ok = isScene ? cookScene(pInput, pOutput, showStats) : cookMesh(pInput, pOutput, showStats);
    return ok ? 0 : 1;
}

static bool cookMesh(const char *pInput, const char *pOutput, bool showStats)
{
    IndexedMesh sourceMesh;
    if (!objImport(pInput, &sourceMesh))
    {
        return false;
    }

    MeshletMesh mesh{};
    meshletBuild(sourceMesh, &mesh);

    std::vector<u8> blob;
    if (!meshBlobBuild(mesh, &blob) || !kitchenWriteFileAtomic(pOutput, blob.data(), blob.size()))
    {
        fprintf(stderr, "Failed to cook '%s'.\n", pInput);
        return false;
    }

    if (showStats)
    {
        printStats(pOutput, mesh, blob.size());
    }
    return true;
}

static bool cookScene(const char *pInput, const char *pOutput, bool showStats)
{
    SourceScene scene;
    std::vector<u8> pak;
    PakStats stats{};
    if (!gltfImport(pInput, &scene) || !pakBuild(scene, &pak, &stats) ||
        !kitchenWriteFileAtomic(pOutput, pak.data(), pak.size()))
    {
        fprintf(stderr, "Failed to cook '%s'.\n", pInput);
        return false;
    }

    if (showStats)
    {
        printf("%s: %zu meshes, %zu materials, %zu instances, %zu lights%s, %.2f MiB\n", pOutput,
               scene.meshes.size(), scene.materials.size(), scene.instances.size(), scene.lights.size(),
               scene.hasSun ? " and a sun" : "", static_cast<f64>(pak.size()) / (1024.0 * 1024.0));
        printf("  unique: %llu source triangles, %llu meshlets in all LODs\n",
               static_cast<unsigned long long>(stats.uniqueTriangleCount),
               static_cast<unsigned long long>(stats.uniqueMeshletCount));
        printf("  instanced: %llu source triangles, %llu meshlets in all LODs\n",
               static_cast<unsigned long long>(stats.instancedTriangleCount),
               static_cast<unsigned long long>(stats.instancedMeshletCount));
    }
    return true;
}

static bool hasExtension(const std::string &path, const char *pExtension)
{
    const std::string extension = pExtension;
    return (path.size() >= extension.size()) &&
           (path.compare(path.size() - extension.size(), extension.size(), extension) == 0);
}

static void printStats(const char *pOutput, const MeshletMesh &mesh, usize blobSizeBytes)
{
    const f64 meshletCount = static_cast<f64>(mesh.meshlets.size());
    printf("%s: %zu vertices, %zu triangles, %zu meshlets (avg %.1f vertices, %.1f triangles), %.2f MiB\n",
           pOutput, mesh.vertices.size(), mesh.meshletTriangles.size(), mesh.meshlets.size(),
           static_cast<f64>(mesh.meshletVertices.size()) / meshletCount,
           static_cast<f64>(mesh.meshletTriangles.size()) / meshletCount,
           static_cast<f64>(blobSizeBytes) / (1024.0 * 1024.0));
    printLodStats(mesh);
}

static void printLodStats(const MeshletMesh &mesh)
{
    const u32 lodLevelCount = mesh.lodGroups.back().lodLevel + 1u;
    for (u32 level = 0u; level < lodLevelCount; level += 1u)
    {
        u32 groupCount = 0u;
        u32 terminalGroupCount = 0u;
        u32 meshletCount = 0u;
        u64 triangleCount = 0u;
        for (const GpuLodGroup &group : mesh.lodGroups)
        {
            if (group.lodLevel != level)
            {
                continue;
            }
            groupCount += 1u;
            terminalGroupCount += (group.error == FLT_MAX) ? 1u : 0u;
            meshletCount += group.meshletCount;
            for (u32 i = 0u; i < group.meshletCount; i += 1u)
            {
                triangleCount += gpuGetMeshletTriangleCount(mesh.meshlets[group.firstMeshlet + i].vertexAndTriCount);
            }
        }
        printf("  LOD %u: %llu triangles, %u meshlets, %u groups (%u cannot be simplified further)\n", level,
               static_cast<unsigned long long>(triangleCount), meshletCount, groupCount, terminalGroupCount);
    }
}

static void printUsage()
{
    fprintf(stderr, "Usage: meshcook --input <file.obj> --output <file.meshbin> [--stats]\n"
                    "       meshcook --input <file.gltf|file.glb> --output <file.pak> [--stats]\n");
}
