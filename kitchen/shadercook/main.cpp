#include "common/kitchenIo.h"
#include "shared/baseTypes.h"

#include <errno.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern char **environ;


static bool parseStage(const char *pStageName, AssetShaderStage *pOutStage)
{
    if (strcmp(pStageName, "vertex") == 0)
    {
        *pOutStage = AssetShaderStage::Vertex;
        return true;
    }
    if (strcmp(pStageName, "mesh") == 0)
    {
        *pOutStage = AssetShaderStage::Mesh;
        return true;
    }
    if (strcmp(pStageName, "fragment") == 0)
    {
        *pOutStage = AssetShaderStage::Fragment;
        return true;
    }
    if (strcmp(pStageName, "compute") == 0)
    {
        *pOutStage = AssetShaderStage::Compute;
        return true;
    }

    return false;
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

static void printUsage()
{
    fprintf(stderr,
            "Usage: shadercook --input <file.slang> --output <file.shdr> "
            "--stage <vertex|mesh|fragment|compute> --entry <name> "
            "[-I <includeDir>] [--slangc <path>] [--depfile <file.d>] [--debug]\n");
}

int main(int argc, char **ppArgv)
{
    const char *pInput = kitchenFindArgValue(argc, ppArgv, "--input");
    const char *pOutput = kitchenFindArgValue(argc, ppArgv, "--output");
    const char *pStageStr = kitchenFindArgValue(argc, ppArgv, "--stage");
    const char *pEntry = kitchenFindArgValue(argc, ppArgv, "--entry");
    const char *pIncludeDir = kitchenFindArgValue(argc, ppArgv, "-I");
    const char *pDepfile = kitchenFindArgValue(argc, ppArgv, "--depfile");
    const char *pSlangc = kitchenFindArgValue(argc, ppArgv, "--slangc");
    const bool debugInfo = kitchenHasArgFlag(argc, ppArgv, "--debug");

    if ((pInput == nullptr) || (pOutput == nullptr) || (pStageStr == nullptr) || (pEntry == nullptr))
    {
        printUsage();
        return 1;
    }

    if (strlen(pEntry) >= AssetEntryPointMaxBytes)
    {
        fprintf(stderr, "Entry point name '%s' exceeds %u bytes.\n", pEntry, AssetEntryPointMaxBytes - 1u);
        return 1;
    }

    AssetShaderStage stage = AssetShaderStage::Compute;
    if (!parseStage(pStageStr, &stage))
    {
        fprintf(stderr, "Unknown shader stage '%s'.\n", pStageStr);
        return 1;
    }

    if (pSlangc == nullptr)
    {
#if defined(LUCID_DEFAULT_SLANGC)
        pSlangc = LUCID_DEFAULT_SLANGC;
#else
        pSlangc = "slangc";
#endif
    }

    if (!kitchenEnsureParentDirs(pOutput))
    {
        return 1;
    }

    const std::string pidSuffix = std::to_string(static_cast<u64>(getpid()));
    const std::string tempSpv = std::string(pOutput) + ".tmp." + pidSuffix + ".spv";
    const std::string tempJson = std::string(pOutput) + ".tmp." + pidSuffix + ".json";
    const std::string tempDep = std::string(pOutput) + ".tmp." + pidSuffix + ".dep";

    std::vector<std::string> cmd;
    cmd.push_back(pSlangc);
    cmd.push_back(pInput);
    cmd.push_back("-target");
    cmd.push_back("spirv");
    cmd.push_back("-profile");
    cmd.push_back("spirv_1_6");
    cmd.push_back("-stage");
    cmd.push_back(pStageStr);
    cmd.push_back("-entry");
    cmd.push_back(pEntry);
    cmd.push_back("-fvk-use-entrypoint-name");
    cmd.push_back("-reflection-json");
    cmd.push_back(tempJson);
    if (pIncludeDir != nullptr)
    {
        cmd.push_back("-I");
        cmd.push_back(pIncludeDir);
    }
    if (pDepfile != nullptr)
    {
        cmd.push_back("-depfile");
        cmd.push_back(tempDep);
    }
    if (debugInfo)
    {
        cmd.push_back("-g2");
        cmd.push_back("-O0");
    }
    else
    {
        cmd.push_back("-O3");
    }
    cmd.push_back("-o");
    cmd.push_back(tempSpv);

    const bool ok = runProcess(cmd);
    if (!ok)
    {
        unlink(tempSpv.c_str());
        unlink(tempJson.c_str());
        unlink(tempDep.c_str());
        return 1;
    }

    std::vector<u8> spvBytes;
    if (!kitchenReadEntireFile(tempSpv, spvBytes) || spvBytes.empty() || ((spvBytes.size() % 4u) != 0u))
    {
        fprintf(stderr, "Invalid SPIR-V output generated for '%s'.\n", pInput);
        unlink(tempSpv.c_str());
        unlink(tempJson.c_str());
        unlink(tempDep.c_str());
        return 1;
    }

    u32 workgroupSize[3] = { 1u, 1u, 1u };
    std::vector<u8> jsonBytes;
    if (kitchenReadEntireFile(tempJson, jsonBytes) && !jsonBytes.empty())
    {
        const std::string jsonText(reinterpret_cast<const char*>(jsonBytes.data()), jsonBytes.size());
        parseThreadGroupSize(jsonText, workgroupSize);
    }

    bool depfileOk = true;
    if (pDepfile != nullptr)
    {
        std::vector<u8> depBytes;
        depfileOk = kitchenReadEntireFile(tempDep, depBytes) && !depBytes.empty();
        if (depfileOk)
        {
            std::string depText(reinterpret_cast<const char*>(depBytes.data()), depBytes.size());
            const usize colonPos = depText.find(':');
            if (colonPos != std::string::npos)
            {
                depText = std::string(pOutput) + depText.substr(colonPos);
            }
            depfileOk = kitchenWriteFileAtomic(pDepfile, depText.data(), depText.size());
        }
    }

    unlink(tempSpv.c_str());
    unlink(tempJson.c_str());
    unlink(tempDep.c_str());

    // A missing or stale depfile would silently break incremental shader rebuilds.
    if (!depfileOk)
    {
        fprintf(stderr, "Failed to produce depfile '%s'.\n", pDepfile);
        return 1;
    }

    AssetShaderHeader header{};
    header.blob.magic = AssetMagicShdr;
    header.blob.version = AssetFormatVersionShdr;
    header.blob.headerSizeBytes = static_cast<u32>(sizeof(AssetShaderHeader));
    header.blob.flags = 0u;
    header.blob.payloadOffsetBytes = sizeof(AssetShaderHeader);
    header.blob.payloadSizeBytes = spvBytes.size();
    header.stage = static_cast<u32>(stage);
    header.pushDataSizeBytes = 0u;
    header.workgroupSizeX = workgroupSize[0];
    header.workgroupSizeY = workgroupSize[1];
    header.workgroupSizeZ = workgroupSize[2];
    header.spvOffsetBytes = static_cast<u32>(sizeof(AssetShaderHeader));
    header.spvSizeBytes = static_cast<u32>(spvBytes.size());
    header.reserved = 0u;
    strncpy(header.entryPoint, pEntry, AssetEntryPointMaxBytes - 1u);
    header.entryPoint[AssetEntryPointMaxBytes - 1u] = '\0';

    std::vector<u8> outBlob(sizeof(AssetShaderHeader) + spvBytes.size());
    memcpy(outBlob.data(), &header, sizeof(AssetShaderHeader));
    memcpy(outBlob.data() + sizeof(AssetShaderHeader), spvBytes.data(), spvBytes.size());

    if (!kitchenWriteFileAtomic(pOutput, outBlob.data(), outBlob.size()))
    {
        return 1;
    }

    return 0;
}
