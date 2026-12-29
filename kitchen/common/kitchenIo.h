#pragma once

#include "shared/baseTypes.h"

#include <string>
#include <vector>


bool kitchenEnsureParentDirs(const std::string &outputPath);
bool kitchenReadEntireFile(const std::string &path, std::vector<u8> &outBytes);
bool kitchenWriteFileAtomic(const std::string &outputPath, const void *pData, usize sizeBytes);
const char *kitchenFindArgValue(int argc, char **ppArgv, const char *pFlag);
bool kitchenHasArgFlag(int argc, char **ppArgv, const char *pFlag);
