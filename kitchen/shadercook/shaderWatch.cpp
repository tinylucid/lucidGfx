#include "shadercook/shaderWatch.h"

#include <algorithm>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/inotify.h>
#include <unistd.h>


// Editors often save with several file operations; wait for them to settle before cooking.
static constexpr int DebounceMs = 10;
static constexpr u32 WatchMask = IN_CLOSE_WRITE | IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_ONLYDIR;

static bool cookUntilWatched(const ShaderBatchDesc &desc, int inotifyFd, std::vector<int> *pWatches);
static bool addWatches(int inotifyFd, const std::vector<std::string> &dirs, std::vector<int> *pWatches);
static bool waitForChange(int inotifyFd);
static bool readEvents(int inotifyFd, bool *pOutIsRelevant);

bool shaderWatch(const ShaderBatchDesc &desc)
{
    const int inotifyFd = inotify_init1(IN_CLOEXEC);
    if (inotifyFd < 0)
    {
        fprintf(stderr, "inotify_init1 failed: %s\n", strerror(errno));
        return false;
    }

    ShaderBatchDesc cookDesc = desc;
    std::vector<int> watches;
    addWatches(inotifyFd, { desc.sourceDir }, &watches);
    bool ok = cookUntilWatched(cookDesc, inotifyFd, &watches);
    if (ok)
    {
        printf("Watching '%s' for changes (Ctrl+C to stop).\n", desc.sourceDir.c_str());
        fflush(stdout);
    }

    cookDesc.force = false;
    while (ok)
    {
        ok = waitForChange(inotifyFd) && cookUntilWatched(cookDesc, inotifyFd, &watches);
    }

    close(inotifyFd);
    return false;
}

// Broken shaders are reported and retried on the next change; only an unreadable source directory is fatal.
static bool cookUntilWatched(const ShaderBatchDesc &desc, int inotifyFd, std::vector<int> *pWatches)
{
    ShaderBatchDesc cookDesc = desc;
    bool needsCook = true;
    while (needsCook)
    {
        const ShaderBatchResult result = shaderCookAll(cookDesc);
        if (!result.hasScannedSources)
        {
            return false;
        }
        if ((result.cookedCount > 0u) || (result.failedCount > 0u))
        {
            shaderPrintBatchResult(result);
        }

        // Catches edits made to a newly discovered directory before its watch existed.
        needsCook = addWatches(inotifyFd, result.watchDirs, pWatches) && result.ok;
        cookDesc.force = false;
    }
    return true;
}

// Returns true if any directory was not watched before.
static bool addWatches(int inotifyFd, const std::vector<std::string> &dirs, std::vector<int> *pWatches)
{
    bool hasNewWatch = false;
    for (const std::string &dir : dirs)
    {
        // Returns the existing descriptor if the directory is already watched, even through another path.
        const int watch = inotify_add_watch(inotifyFd, dir.c_str(), WatchMask);
        if (watch < 0)
        {
            fprintf(stderr, "Cannot watch '%s': %s\n", dir.c_str(), strerror(errno));
        }
        else if (std::find(pWatches->begin(), pWatches->end(), watch) == pWatches->end())
        {
            pWatches->push_back(watch);
            hasNewWatch = true;
        }
    }
    return hasNewWatch;
}

static bool waitForChange(int inotifyFd)
{
    bool isRelevant = false;
    while (!isRelevant)
    {
        if (!readEvents(inotifyFd, &isRelevant))
        {
            return false;
        }
    }

    pollfd pollDesc{};
    pollDesc.fd = inotifyFd;
    pollDesc.events = POLLIN;
    while (poll(&pollDesc, 1u, DebounceMs) > 0)
    {
        if (!readEvents(inotifyFd, &isRelevant))
        {
            return false;
        }
    }
    return true;
}

static bool readEvents(int inotifyFd, bool *pOutIsRelevant)
{
    alignas(inotify_event) char buffer[4096];
    const isize sizeBytes = read(inotifyFd, buffer, sizeof(buffer));
    if (sizeBytes < 0)
    {
        if (errno == EINTR)
        {
            return true;
        }
        fprintf(stderr, "Failed to read inotify events: %s\n", strerror(errno));
        return false;
    }

    isize offsetBytes = 0;
    while (offsetBytes < sizeBytes)
    {
        inotify_event event{};
        memcpy(&event, buffer + offsetBytes, sizeof(inotify_event));
        const char *pName = buffer + offsetBytes + sizeof(inotify_event);

        // Ignoring cooked files prevents an endless loop if the output directory is itself watched.
        const bool isCookedFile = (event.len > 0u) && (strstr(pName, ".shdr") != nullptr);
        *pOutIsRelevant = *pOutIsRelevant || !isCookedFile;
        offsetBytes += static_cast<isize>(sizeof(inotify_event) + event.len);
    }
    return true;
}
