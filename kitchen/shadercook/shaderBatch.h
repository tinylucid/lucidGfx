#pragma once

#include "shared/baseTypes.h"

#include <string>


struct ShaderBatchDesc
{
    std::string sourceDir;
    std::string outputDir;
    std::string includeDir;
    std::string slangcPath;
    bool debugInfo;
    bool force; // Recompile even if outputs are up to date.
};

// Cooks every entry point found under sourceDir. Returns false if any shader failed; the others are still cooked.
bool shaderCookAll(const ShaderBatchDesc &desc);
