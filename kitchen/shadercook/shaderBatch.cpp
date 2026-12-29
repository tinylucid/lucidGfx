#include "shadercook/shaderBatch.h"

#include "common/kitchenIo.h"
#include "shadercook/shaderCompile.h"

#include <algorithm>
#include <atomic>
#include <ctype.h>
#include <filesystem>
#include <regex>
#include <set>
#include <stdio.h>
#include <string.h>
#include <thread>
#include <vector>

namespace fs = std::filesystem;


static bool collectSources(const std::string &sourceDir, std::vector<fs::path> *pOutFiles,
                           std::vector<std::string> *pOutDirs);
static bool collectEntryPoints(const ShaderBatchDesc &desc, const fs::path &sourcePath,
                               std::vector<ShaderCompileDesc> *pOutShaders);
static std::string stripComments(const std::string &text);
static std::string findFunctionName(const std::string &text, usize startPos);
static bool validateOutputPaths(const std::vector<ShaderCompileDesc> &shaders);
static bool isUpToDate(const ShaderCompileDesc &shader);
static bool isNewerThan(const std::string &path, fs::file_time_type time);
static std::vector<std::string> readDependencies(const ShaderCompileDesc &shader);
static u32 compileShaders(const std::vector<ShaderCompileDesc> &shaders);
static void compileWorker(const std::vector<ShaderCompileDesc> *pShaders, std::atomic<u32> *pNextIndex,
                          std::vector<std::vector<u8>> *pOutBlobs);
static u32 publishShaders(const std::vector<ShaderCompileDesc> &shaders, const std::vector<std::vector<u8>> &blobs,
                          fs::file_time_type startTime);
static void collectDependencyDirs(const std::vector<ShaderCompileDesc> &shaders, std::vector<std::string> *pOutDirs);

ShaderBatchResult shaderCookAll(const ShaderBatchDesc &desc)
{
    ShaderBatchResult result{};
    std::vector<fs::path> sourceFiles;
    result.hasScannedSources = collectSources(desc.sourceDir, &sourceFiles, &result.watchDirs);
    if (!result.hasScannedSources)
    {
        return result;
    }

    std::vector<ShaderCompileDesc> shaders;
    bool ok = true;
    for (const fs::path &sourcePath : sourceFiles)
    {
        ok = collectEntryPoints(desc, sourcePath, &shaders) && ok;
    }
    if (!validateOutputPaths(shaders))
    {
        return result;
    }

    std::vector<ShaderCompileDesc> staleShaders;
    for (const ShaderCompileDesc &shader : shaders)
    {
        if (desc.force || !isUpToDate(shader))
        {
            staleShaders.push_back(shader);
        }
    }

    result.failedCount = compileShaders(staleShaders);
    result.cookedCount = static_cast<u32>(staleShaders.size()) - result.failedCount;
    result.upToDateCount = static_cast<u32>(shaders.size() - staleShaders.size());
    result.ok = ok && (result.failedCount == 0u);
    collectDependencyDirs(shaders, &result.watchDirs);
    return result;
}

void shaderPrintBatchResult(const ShaderBatchResult &result)
{
    printf("shadercook: %u cooked, %u up to date, %u failed\n", result.cookedCount, result.upToDateCount,
           result.failedCount);
    fflush(stdout);
}

static bool collectSources(const std::string &sourceDir, std::vector<fs::path> *pOutFiles,
                           std::vector<std::string> *pOutDirs)
{
    pOutDirs->push_back(sourceDir);

    std::error_code error;
    fs::recursive_directory_iterator it(sourceDir, error);
    while (!error && (it != fs::recursive_directory_iterator()))
    {
        std::error_code typeError;
        if (it->is_directory(typeError))
        {
            pOutDirs->push_back(it->path().string());
        }
        else if (it->path().extension() == ".slang")
        {
            pOutFiles->push_back(it->path());
        }
        it.increment(error);
    }
    if (error)
    {
        fprintf(stderr, "Failed to scan '%s': %s\n", sourceDir.c_str(), error.message().c_str());
        return false;
    }

    std::sort(pOutFiles->begin(), pOutFiles->end());
    return true;
}

static bool collectEntryPoints(const ShaderBatchDesc &desc, const fs::path &sourcePath,
                               std::vector<ShaderCompileDesc> *pOutShaders)
{
    std::vector<u8> bytes;
    if (!kitchenReadEntireFile(sourcePath.string(), bytes))
    {
        return false;
    }

    const std::string text = stripComments(std::string(bytes.begin(), bytes.end()));
    const std::regex attributePattern("\\[\\s*shader\\s*\\(\\s*\"(\\w+)\"\\s*\\)\\s*\\]");
    for (std::sregex_iterator it(text.begin(), text.end(), attributePattern); it != std::sregex_iterator(); ++it)
    {
        const std::string stageName = (*it)[1].str();
        ShaderCompileDesc shader{};
        if (!shaderParseStage(stageName, &shader.stage))
        {
            fprintf(stderr, "%s: unsupported shader stage '%s'.\n", sourcePath.c_str(), stageName.c_str());
            return false;
        }

        shader.entryPoint = findFunctionName(text, static_cast<usize>(it->position() + it->length()));
        if (shader.entryPoint.empty())
        {
            fprintf(stderr, "%s: no function follows [shader(\"%s\")].\n", sourcePath.c_str(), stageName.c_str());
            return false;
        }

        fs::path outputPath = fs::path(desc.outputDir) / sourcePath.lexically_relative(desc.sourceDir);
        outputPath.replace_extension(ShaderStageLut[static_cast<u32>(shader.stage)].pFileSuffix);
        shader.inputPath = sourcePath.string();
        shader.outputPath = outputPath.string() + ".shdr";
        shader.depfilePath = shader.outputPath + ".dep";
        shader.includeDir = desc.includeDir;
        shader.slangcPath = desc.slangcPath;
        shader.debugInfo = desc.debugInfo;
        pOutShaders->push_back(shader);
    }
    return true;
}

static std::string stripComments(const std::string &text)
{
    std::string result;
    result.reserve(text.size());
    bool isInString = false;
    usize i = 0u;
    while (i < text.size())
    {
        if (!isInString && (text.compare(i, 2u, "//") == 0))
        {
            i = std::min(text.find('\n', i), text.size());
            continue;
        }
        if (!isInString && (text.compare(i, 2u, "/*") == 0))
        {
            const usize endPos = text.find("*/", i + 2u);
            i = (endPos == std::string::npos) ? text.size() : (endPos + 2u);
            result.push_back(' ');
            continue;
        }

        const bool isEscaped = (i > 0u) && (text[i - 1u] == '\\');
        if ((text[i] == '"') && !isEscaped)
        {
            isInString = !isInString;
        }
        result.push_back(text[i]);
        i += 1u;
    }
    return result;
}

// Returns the identifier before the first '(' that is not part of an attribute such as [numthreads(8, 8, 1)].
static std::string findFunctionName(const std::string &text, usize startPos)
{
    u32 bracketDepth = 0u;
    for (usize i = startPos; i < text.size(); i += 1u)
    {
        const char character = text[i];
        if (character == '[')
        {
            bracketDepth += 1u;
        }
        else if ((character == ']') && (bracketDepth > 0u))
        {
            bracketDepth -= 1u;
        }
        else if ((bracketDepth == 0u) && ((character == ';') || (character == '{')))
        {
            break;
        }
        else if ((bracketDepth == 0u) && (character == '('))
        {
            usize endPos = i;
            while ((endPos > startPos) && (isspace(static_cast<u8>(text[endPos - 1u])) != 0))
            {
                endPos -= 1u;
            }
            usize namePos = endPos;
            while ((namePos > startPos) &&
                   ((isalnum(static_cast<u8>(text[namePos - 1u])) != 0) || (text[namePos - 1u] == '_')))
            {
                namePos -= 1u;
            }
            return text.substr(namePos, endPos - namePos);
        }
    }
    return std::string();
}

static bool validateOutputPaths(const std::vector<ShaderCompileDesc> &shaders)
{
    // Entry points of one file are adjacent, and different files never share an output path.
    for (usize i = 0u; i < shaders.size(); i += 1u)
    {
        for (usize j = i + 1u; (j < shaders.size()) && (shaders[j].inputPath == shaders[i].inputPath); j += 1u)
        {
            if (shaders[j].outputPath == shaders[i].outputPath)
            {
                fprintf(stderr, "%s: '%s' and '%s' are both %s entry points; only one per stage is allowed.\n",
                        shaders[i].inputPath.c_str(), shaders[i].entryPoint.c_str(), shaders[j].entryPoint.c_str(),
                        ShaderStageLut[static_cast<u32>(shaders[i].stage)].pName);
                return false;
            }
        }
    }
    return true;
}

static bool isUpToDate(const ShaderCompileDesc &shader)
{
    std::error_code error;
    const fs::file_time_type outputTime = fs::last_write_time(shader.outputPath, error);
    if (error || !fs::exists(shader.depfilePath, error))
    {
        return false;
    }

    std::vector<u8> blob;
    if (!kitchenReadEntireFile(shader.outputPath, blob) || (blob.size() < sizeof(AssetShaderHeader)))
    {
        return false;
    }

    AssetShaderHeader header{};
    memcpy(&header, blob.data(), sizeof(AssetShaderHeader));
    const u32 expectedFlags = shader.debugInfo ? AssetShaderFlagDebugInfo : 0u;
    const bool isHeaderCurrent = assetValidateBlobHeader(&header.blob, AssetMagicShdr, AssetFormatVersionShdr,
                                                         static_cast<u32>(sizeof(AssetShaderHeader)), blob.size()) &&
                                 (header.blob.flags == expectedFlags) &&
                                 (header.stage == static_cast<u32>(shader.stage)) &&
                                 (strncmp(header.entryPoint, shader.entryPoint.c_str(), AssetEntryPointMaxBytes) == 0);
    if (!isHeaderCurrent)
    {
        return false;
    }

    // Rebuilding the cooker or updating slangc can change the output without any source change.
    if (isNewerThan("/proc/self/exe", outputTime) ||
        (fs::exists(shader.slangcPath, error) && isNewerThan(shader.slangcPath, outputTime)))
    {
        return false;
    }

    const std::vector<std::string> dependencies = readDependencies(shader);
    for (const std::string &dependency : dependencies)
    {
        if (isNewerThan(dependency, outputTime))
        {
            return false;
        }
    }
    return !dependencies.empty();
}

// A missing file counts as newer, so the shader is recompiled and slangc reports the error.
static bool isNewerThan(const std::string &path, fs::file_time_type time)
{
    std::error_code error;
    const fs::file_time_type fileTime = fs::last_write_time(path, error);
    return error || (fileTime > time);
}

static std::vector<std::string> readDependencies(const ShaderCompileDesc &shader)
{
    std::vector<std::string> dependencies;
    std::vector<u8> bytes;
    const std::string target = shader.outputPath + ":";
    if (!kitchenReadEntireFile(shader.depfilePath, bytes))
    {
        return dependencies;
    }

    const std::string text(bytes.begin(), bytes.end());
    if (text.compare(0u, target.size(), target) != 0)
    {
        return dependencies;
    }

    std::string path;
    for (usize i = target.size(); i <= text.size(); i += 1u)
    {
        const char character = (i < text.size()) ? text[i] : '\n';
        const bool isEscapedSpace = (character == '\\') && ((i + 1u) < text.size()) && (text[i + 1u] == ' ');
        if (isEscapedSpace)
        {
            path.push_back(' ');
            i += 1u;
        }
        else if (isspace(static_cast<u8>(character)) == 0)
        {
            path.push_back(character);
        }
        else if (!path.empty())
        {
            dependencies.push_back(path);
            path.clear();
        }
    }
    return dependencies;
}

static u32 compileShaders(const std::vector<ShaderCompileDesc> &shaders)
{
    const u32 shaderCount = static_cast<u32>(shaders.size());
    const u32 workerCount = std::min(shaderCount, std::max(std::thread::hardware_concurrency(), 1u));
    const fs::file_time_type startTime = fs::file_time_type::clock::now();
    std::vector<std::vector<u8>> blobs(shaderCount);
    std::atomic<u32> nextIndex = 0u;

    std::vector<std::thread> workers;
    for (u32 i = 0u; i < workerCount; i += 1u)
    {
        workers.emplace_back(compileWorker, &shaders, &nextIndex, &blobs);
    }
    for (std::thread &worker : workers)
    {
        worker.join();
    }
    return publishShaders(shaders, blobs, startTime);
}

static void compileWorker(const std::vector<ShaderCompileDesc> *pShaders, std::atomic<u32> *pNextIndex,
                          std::vector<std::vector<u8>> *pOutBlobs)
{
    for (u32 i = pNextIndex->fetch_add(1u); i < pShaders->size(); i = pNextIndex->fetch_add(1u))
    {
        const ShaderCompileDesc &shader = (*pShaders)[i];
        if (!shaderCompile(shader, &(*pOutBlobs)[i]))
        {
            fprintf(stderr, "Failed to cook '%s' (%s).\n", shader.inputPath.c_str(), shader.entryPoint.c_str());
        }
    }
}

// Writes all outputs together once compiled, so a running renderer never reloads mismatched stages of one file.
static u32 publishShaders(const std::vector<ShaderCompileDesc> &shaders, const std::vector<std::vector<u8>> &blobs,
                          fs::file_time_type startTime)
{
    std::set<std::string> brokenInputs;
    for (usize i = 0u; i < shaders.size(); i += 1u)
    {
        if (blobs[i].empty())
        {
            brokenInputs.insert(shaders[i].inputPath);
        }
    }

    u32 failedCount = 0u;
    for (usize i = 0u; i < shaders.size(); i += 1u)
    {
        const ShaderCompileDesc &shader = shaders[i];
        if ((brokenInputs.count(shader.inputPath) != 0u) ||
            !kitchenWriteFileAtomic(shader.outputPath, blobs[i].data(), blobs[i].size()))
        {
            failedCount += 1u;
            continue;
        }

        // Stamp the output with the start time, so an edit made during the compile still counts as newer.
        std::error_code error;
        fs::last_write_time(shader.outputPath, startTime, error);
        printf("Cooked %s\n", shader.outputPath.c_str());
    }
    return failedCount;
}

static void collectDependencyDirs(const std::vector<ShaderCompileDesc> &shaders, std::vector<std::string> *pOutDirs)
{
    for (const ShaderCompileDesc &shader : shaders)
    {
        // A shader that never compiled has no depfile yet.
        std::error_code error;
        if (!fs::exists(shader.depfilePath, error))
        {
            continue;
        }
        for (const std::string &dependency : readDependencies(shader))
        {
            pOutDirs->push_back(fs::path(dependency).parent_path().string());
        }
    }
    std::sort(pOutDirs->begin(), pOutDirs->end());
    pOutDirs->erase(std::unique(pOutDirs->begin(), pOutDirs->end()), pOutDirs->end());
}
