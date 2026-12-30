#include "shadercook/shaderCompile.h"

#include "common/kitchenIo.h"

#include <errno.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;


struct TempPaths
{
    std::string spv;
    std::string json;
    std::string dep;
};

static bool runSlangc(const ShaderCompileDesc &desc, const TempPaths &temp);
static bool runProcess(const std::vector<std::string> &args);
static bool readCompilerOutput(const ShaderCompileDesc &desc, const TempPaths &temp, std::vector<u8> *pOutSpv,
                               u32 outWorkgroupSize[3]);
static void parseThreadGroupSize(const std::string &jsonText, u32 outSize[3]);
static bool writeDepfile(const ShaderCompileDesc &desc, const TempPaths &temp);
static std::vector<u8> buildShaderBlob(const ShaderCompileDesc &desc, const std::vector<u8> &spvBytes,
                                       const u32 workgroupSize[3]);

bool shaderParseStage(const std::string &stageName, AssetShaderStage *pOutStage)
{
    for (u32 i = 0u; i < ARRAY_COUNT(ShaderStageLut); i += 1u)
    {
        if (stageName == ShaderStageLut[i].pName)
        {
            *pOutStage = static_cast<AssetShaderStage>(i);
            return true;
        }
    }
    return false;
}

bool shaderCompile(const ShaderCompileDesc &desc, std::vector<u8> *pOutBlob)
{
    if (desc.entryPoint.size() >= AssetEntryPointMaxBytes)
    {
        fprintf(stderr, "Entry point name '%s' exceeds %u bytes.\n", desc.entryPoint.c_str(),
                AssetEntryPointMaxBytes - 1u);
        return false;
    }

    if (!kitchenEnsureParentDirs(desc.outputPath))
    {
        return false;
    }

    const std::string tempPrefix = desc.outputPath + ".tmp." + std::to_string(static_cast<u64>(getpid()));
    const TempPaths temp{ tempPrefix + ".spv", tempPrefix + ".json", tempPrefix + ".dep" };

    std::vector<u8> spvBytes;
    u32 workgroupSize[3] = { 1u, 1u, 1u };
    const bool ok = runSlangc(desc, temp) &&
                    readCompilerOutput(desc, temp, &spvBytes, workgroupSize) &&
                    writeDepfile(desc, temp);
    unlink(temp.spv.c_str());
    unlink(temp.json.c_str());
    unlink(temp.dep.c_str());

    if (ok)
    {
        *pOutBlob = buildShaderBlob(desc, spvBytes, workgroupSize);
    }
    return ok;
}

static bool runSlangc(const ShaderCompileDesc &desc, const TempPaths &temp)
{
    std::vector<std::string> args =
    {
        desc.slangcPath, desc.inputPath,
        "-target", "spirv",
        "-profile", "spirv_1_6",
        "-capability", "spvDescriptorHeapEXT", // ResourceDescriptorHeap reads VK_EXT_descriptor_heap directly.
        "-stage", ShaderStageLut[static_cast<u32>(desc.stage)].pName,
        "-entry", desc.entryPoint,
        "-fvk-use-entrypoint-name",
        "-warnings-disable", "41012", // Implicitly adding capabilities such as subgroup operations is intended.
        "-reflection-json", temp.json
    };
    if (!desc.includeDir.empty())
    {
        args.push_back("-I");
        args.push_back(desc.includeDir);
    }
    if (!desc.depfilePath.empty())
    {
        args.push_back("-depfile");
        args.push_back(temp.dep);
    }
    if (desc.debugInfo)
    {
        args.push_back("-g2");
        args.push_back("-O0");
    }
    else
    {
        args.push_back("-O3");
    }
    args.push_back("-o");
    args.push_back(temp.spv);
    return runProcess(args);
}

static bool runProcess(const std::vector<std::string> &args)
{
    std::vector<char*> argv;
    argv.reserve(args.size() + 1u);
    for (const std::string &arg : args)
    {
        argv.push_back(const_cast<char*>(arg.c_str()));
    }
    argv.push_back(nullptr);

    pid_t pid = -1;
    const int spawnStatus = posix_spawnp(&pid, argv[0], nullptr, nullptr, argv.data(), environ);
    if (spawnStatus != 0)
    {
        fprintf(stderr, "Failed to spawn '%s': %s\n", argv[0], strerror(spawnStatus));
        return false;
    }

    int waitStatus = 0;
    while (waitpid(pid, &waitStatus, 0) < 0)
    {
        if (errno != EINTR)
        {
            fprintf(stderr, "waitpid failed for '%s'.\n", argv[0]);
            return false;
        }
    }

    if (WIFSIGNALED(waitStatus))
    {
        fprintf(stderr, "'%s' was terminated by signal %d.\n", argv[0], WTERMSIG(waitStatus));
        return false;
    }

    if (WEXITSTATUS(waitStatus) != 0)
    {
        fprintf(stderr, "'%s' failed with exit status %d.\n", argv[0], WEXITSTATUS(waitStatus));
        return false;
    }

    return true;
}

static bool readCompilerOutput(const ShaderCompileDesc &desc, const TempPaths &temp, std::vector<u8> *pOutSpv,
                               u32 outWorkgroupSize[3])
{
    if (!kitchenReadEntireFile(temp.spv, *pOutSpv) || pOutSpv->empty() || ((pOutSpv->size() % 4u) != 0u))
    {
        fprintf(stderr, "Invalid SPIR-V output generated for '%s'.\n", desc.inputPath.c_str());
        return false;
    }

    std::vector<u8> jsonBytes;
    if (kitchenReadEntireFile(temp.json, jsonBytes))
    {
        parseThreadGroupSize(std::string(jsonBytes.begin(), jsonBytes.end()), outWorkgroupSize);
    }
    return true;
}

static void parseThreadGroupSize(const std::string &jsonText, u32 outSize[3])
{
    outSize[0] = 1u;
    outSize[1] = 1u;
    outSize[2] = 1u;

    const usize keyPos = jsonText.find("\"threadGroupSize\"");
    if (keyPos == std::string::npos)
    {
        return;
    }

    const usize bracketOpen = jsonText.find('[', keyPos);
    const usize bracketClose = jsonText.find(']', bracketOpen);
    if ((bracketOpen == std::string::npos) || (bracketClose == std::string::npos))
    {
        return;
    }

    const std::string arraySlice = jsonText.substr(bracketOpen + 1u, bracketClose - bracketOpen - 1u);
    u32 x = 1u;
    u32 y = 1u;
    u32 z = 1u;
    if (sscanf(arraySlice.c_str(), " %u , %u , %u", &x, &y, &z) >= 1)
    {
        outSize[0] = x;
        outSize[1] = y;
        outSize[2] = z;
    }
}

static bool writeDepfile(const ShaderCompileDesc &desc, const TempPaths &temp)
{
    if (desc.depfilePath.empty())
    {
        return true;
    }

    // slangc names its temporary output as the target; point the rule at the final .shdr instead.
    std::vector<u8> depBytes;
    bool ok = kitchenReadEntireFile(temp.dep, depBytes) && !depBytes.empty();
    if (ok)
    {
        std::string depText(depBytes.begin(), depBytes.end());
        const usize colonPos = depText.find(':');
        if (colonPos != std::string::npos)
        {
            depText = desc.outputPath + depText.substr(colonPos);
        }
        ok = kitchenWriteFileAtomic(desc.depfilePath, depText.data(), depText.size());
    }

    // A missing or stale depfile would silently break incremental shader rebuilds.
    if (!ok)
    {
        fprintf(stderr, "Failed to produce depfile '%s'.\n", desc.depfilePath.c_str());
    }
    return ok;
}

static std::vector<u8> buildShaderBlob(const ShaderCompileDesc &desc, const std::vector<u8> &spvBytes,
                                       const u32 workgroupSize[3])
{
    AssetShaderHeader header{};
    header.blob.magic = AssetMagicShdr;
    header.blob.version = AssetFormatVersionShdr;
    header.blob.headerSizeBytes = static_cast<u32>(sizeof(AssetShaderHeader));
    header.blob.flags = desc.debugInfo ? AssetShaderFlagDebugInfo : 0u;
    header.blob.payloadOffsetBytes = sizeof(AssetShaderHeader);
    header.blob.payloadSizeBytes = spvBytes.size();
    header.stage = static_cast<u32>(desc.stage);
    header.workgroupSizeX = workgroupSize[0];
    header.workgroupSizeY = workgroupSize[1];
    header.workgroupSizeZ = workgroupSize[2];
    header.spvOffsetBytes = static_cast<u32>(sizeof(AssetShaderHeader));
    header.spvSizeBytes = static_cast<u32>(spvBytes.size());
    memcpy(header.entryPoint, desc.entryPoint.c_str(), desc.entryPoint.size());

    std::vector<u8> blob(sizeof(AssetShaderHeader) + spvBytes.size());
    memcpy(blob.data(), &header, sizeof(AssetShaderHeader));
    memcpy(blob.data() + sizeof(AssetShaderHeader), spvBytes.data(), spvBytes.size());
    return blob;
}
