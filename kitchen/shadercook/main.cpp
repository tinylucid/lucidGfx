#include "common/kitchenIo.h"
#include "shadercook/shaderBatch.h"
#include "shadercook/shaderCompile.h"
#include "shadercook/shaderWatch.h"

#include <stdio.h>


static bool cookAll(int argc, char **ppArgv);
static bool cookSingle(int argc, char **ppArgv);
static const char *getArgValue(int argc, char **ppArgv, const char *pFlag, const char *pDefault);
static void printUsage();

#if defined(LUCID_DEFAULT_SLANGC)
static constexpr const char *DefaultSlangcPath = LUCID_DEFAULT_SLANGC;
#else
static constexpr const char *DefaultSlangcPath = "slangc";
#endif

int main(int argc, char **ppArgv)
{
    const bool isBatch = kitchenHasArgFlag(argc, ppArgv, "--all") || kitchenHasArgFlag(argc, ppArgv, "--watch");
    const bool ok = isBatch ? cookAll(argc, ppArgv) : cookSingle(argc, ppArgv);
    return ok ? 0 : 1;
}

static bool cookAll(int argc, char **ppArgv)
{
    ShaderBatchDesc desc{};
    desc.sourceDir = getArgValue(argc, ppArgv, "--source-dir", "shaders");
    desc.outputDir = getArgValue(argc, ppArgv, "--output-dir", "cooked/shaders");
    desc.includeDir = getArgValue(argc, ppArgv, "-I", ".");
    desc.slangcPath = getArgValue(argc, ppArgv, "--slangc", DefaultSlangcPath);
    desc.debugInfo = kitchenHasArgFlag(argc, ppArgv, "--debug");
    desc.force = kitchenHasArgFlag(argc, ppArgv, "--force");
    if (kitchenHasArgFlag(argc, ppArgv, "--watch"))
    {
        return shaderWatch(desc);
    }

    const ShaderBatchResult result = shaderCookAll(desc);
    if (result.hasScannedSources)
    {
        shaderPrintBatchResult(result);
    }
    return result.ok;
}

static bool cookSingle(int argc, char **ppArgv)
{
    const char *pInput = kitchenFindArgValue(argc, ppArgv, "--input");
    const char *pOutput = kitchenFindArgValue(argc, ppArgv, "--output");
    const char *pStage = kitchenFindArgValue(argc, ppArgv, "--stage");
    const char *pEntry = kitchenFindArgValue(argc, ppArgv, "--entry");
    if ((pInput == nullptr) || (pOutput == nullptr) || (pStage == nullptr) || (pEntry == nullptr))
    {
        printUsage();
        return false;
    }

    ShaderCompileDesc desc{};
    if (!shaderParseStage(pStage, &desc.stage))
    {
        fprintf(stderr, "Unknown shader stage '%s'.\n", pStage);
        return false;
    }
    desc.inputPath = pInput;
    desc.outputPath = pOutput;
    desc.depfilePath = getArgValue(argc, ppArgv, "--depfile", "");
    desc.includeDir = getArgValue(argc, ppArgv, "-I", "");
    desc.slangcPath = getArgValue(argc, ppArgv, "--slangc", DefaultSlangcPath);
    desc.entryPoint = pEntry;
    desc.debugInfo = kitchenHasArgFlag(argc, ppArgv, "--debug");

    std::vector<u8> blob;
    return shaderCompile(desc, &blob) && kitchenWriteFileAtomic(desc.outputPath, blob.data(), blob.size());
}

static const char *getArgValue(int argc, char **ppArgv, const char *pFlag, const char *pDefault)
{
    const char *pValue = kitchenFindArgValue(argc, ppArgv, pFlag);
    return (pValue != nullptr) ? pValue : pDefault;
}

static void printUsage()
{
    fprintf(stderr,
            "Usage: shadercook <--all|--watch> [--source-dir <dir>] [--output-dir <dir>] [-I <includeDir>] "
            "[--slangc <path>] [--force] [--debug]\n"
            "       shadercook --input <file.slang> --output <file.shdr> "
            "--stage <vertex|mesh|fragment|compute> --entry <name> "
            "[-I <includeDir>] [--slangc <path>] [--depfile <file.d>] [--debug]\n");
}
