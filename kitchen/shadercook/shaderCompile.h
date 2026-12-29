#pragma once

#include "shared/baseTypes.h"

#include <string>
#include <vector>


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
// Produces the .shdr contents and writes the depfile; the caller writes the blob to outputPath.
bool shaderCompile(const ShaderCompileDesc &desc, std::vector<u8> *pOutBlob);
