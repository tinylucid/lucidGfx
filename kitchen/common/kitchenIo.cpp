#include "common/kitchenIo.h"

#include <errno.h>
#include <fcntl.h>
#include <filesystem>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>


bool kitchenEnsureParentDirs(const std::string &outputPath)
{
    const std::filesystem::path parent = std::filesystem::path(outputPath).parent_path();
    if (parent.empty())
    {
        return true;
    }

    std::error_code ec;
    std::filesystem::create_directories(parent, ec);
    if (ec)
    {
        fprintf(stderr, "Failed to create directory '%s': %s\n", parent.c_str(), ec.message().c_str());
        return false;
    }

    return true;
}

bool kitchenReadEntireFile(const std::string &path, std::vector<u8> &outBytes)
{
    outBytes.clear();

    const int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0)
    {
        fprintf(stderr, "Failed to open '%s' for reading: %s\n", path.c_str(), strerror(errno));
        return false;
    }

    struct stat fileStat{};
    if ((fstat(fd, &fileStat) != 0) || (fileStat.st_size < 0))
    {
        fprintf(stderr, "Failed to stat '%s': %s\n", path.c_str(), strerror(errno));
        close(fd);
        return false;
    }

    const usize fileSize = static_cast<usize>(fileStat.st_size);
    outBytes.resize(fileSize);

    usize totalRead = 0u;
    while (totalRead < fileSize)
    {
        const isize result = read(fd, outBytes.data() + totalRead, fileSize - totalRead);
        if (result < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            fprintf(stderr, "Failed to read '%s': %s\n", path.c_str(), strerror(errno));
            close(fd);
            outBytes.clear();
            return false;
        }
        if (result == 0)
        {
            break;
        }
        totalRead += static_cast<usize>(result);
    }

    close(fd);
    if (totalRead != fileSize)
    {
        fprintf(stderr, "Short read on '%s'.\n", path.c_str());
        outBytes.clear();
        return false;
    }

    return true;
}

bool kitchenWriteFileAtomic(const std::string &outputPath, const void *pData, usize sizeBytes)
{
    if (!kitchenEnsureParentDirs(outputPath))
    {
        return false;
    }

    const std::string tempPath = outputPath + ".tmp." + std::to_string(static_cast<u64>(getpid()));
    const int fd = open(tempPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0)
    {
        fprintf(stderr, "Failed to open temp file '%s': %s\n", tempPath.c_str(), strerror(errno));
        return false;
    }

    const u8 *pBytes = static_cast<const u8*>(pData);
    usize totalWritten = 0u;
    while (totalWritten < sizeBytes)
    {
        const isize result = write(fd, pBytes + totalWritten, sizeBytes - totalWritten);
        if (result < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            fprintf(stderr, "Failed to write '%s': %s\n", tempPath.c_str(), strerror(errno));
            close(fd);
            unlink(tempPath.c_str());
            return false;
        }
        totalWritten += static_cast<usize>(result);
    }

    if (close(fd) != 0)
    {
        fprintf(stderr, "Failed to close '%s': %s\n", tempPath.c_str(), strerror(errno));
        unlink(tempPath.c_str());
        return false;
    }

    if (rename(tempPath.c_str(), outputPath.c_str()) != 0)
    {
        fprintf(stderr, "Failed to rename '%s' -> '%s': %s\n",
                tempPath.c_str(), outputPath.c_str(), strerror(errno));
        unlink(tempPath.c_str());
        return false;
    }

    return true;
}

const char *kitchenFindArgValue(int argc, char **ppArgv, const char *pFlag)
{
    for (int i = 1; i + 1 < argc; i += 1)
    {
        if (strcmp(ppArgv[i], pFlag) == 0)
        {
            return ppArgv[i + 1];
        }
    }
    return nullptr;
}

bool kitchenHasArgFlag(int argc, char **ppArgv, const char *pFlag)
{
    for (int i = 1; i < argc; i += 1)
    {
        if (strcmp(ppArgv[i], pFlag) == 0)
        {
            return true;
        }
    }
    return false;
}
