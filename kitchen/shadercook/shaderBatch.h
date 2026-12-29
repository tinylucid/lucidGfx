#pragma once

#include "shared/baseTypes.h"

#include <string>
#include <vector>


struct ShaderBatchDesc
{
    std::string sourceDir;
    std::string outputDir;
    std::string includeDir;
    std::string slangcPath;
    bool debugInfo;
    bool force; // Recompile even if outputs are up to date.
};

struct ShaderBatchResult
{
    std::vector<std::string> watchDirs; // Every directory that can affect the outputs.
    u32 cookedCount;
    u32 upToDateCount;
    u32 failedCount;
    bool hasScannedSources;
    bool ok;
};

// Cooks every stale entry point found under sourceDir. A failing shader does not stop the others.
ShaderBatchResult shaderCookAll(const ShaderBatchDesc &desc);
void shaderPrintBatchResult(const ShaderBatchResult &result);
