#pragma once

#include "shared/baseTypes.h"

#include <string>


struct ShaderStageInfo
{
    const char *pName;
    const char *pFileSuffix;
};

// Indexed by AssetShaderStage.
constexpr ShaderStageInfo ShaderStageLut[static_cast<u32>(AssetShaderStage::Count)] =
{
    { "vertex", "vert" },
    { "mesh", "mesh" },
    { "fragment", "frag" },
    { "compute", "comp" }
};

struct ShaderCompileDesc
{
    std::string inputPath;
    std::string outputPath;
    std::string depfilePath; // Empty to skip writing a depfile.
    std::string includeDir;  // Empty for none.
    std::string slangcPath;
    std::string entryPoint;
    AssetShaderStage stage;
    bool debugInfo;
};

bool shaderParseStage(const std::string &stageName, AssetShaderStage *pOutStage);
// Leaves an existing output untouched on failure.
bool shaderCompile(const ShaderCompileDesc &desc);
