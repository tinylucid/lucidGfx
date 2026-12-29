#include "runtime/src/gfx.h"
#include "runtime/src/platform.h"


static constexpr u32 DefaultWindowWidth = 1280u;
static constexpr u32 DefaultWindowHeight = 720u;
static constexpr u32 FramesInFlight = 2u;
static constexpr u64 NanosPerSecond = 1000000000ull;
static constexpr u64 TargetFrameNs = NanosPerSecond / 144ull;
static constexpr u64 ShaderArenaSizeBytes = 1024ull * 1024ull;

static const char *const VertexShaderPaths[] =
{
    "cooked/shaders/triangle.vert.shdr"
#if defined(LUCID_SHADER_DIR)
    , LUCID_SHADER_DIR "/triangle.vert.shdr"
#endif
};

static const char *const FragmentShaderPaths[] =
{
    "cooked/shaders/triangle.frag.shdr"
#if defined(LUCID_SHADER_DIR)
    , LUCID_SHADER_DIR "/triangle.frag.shdr"
#endif
};

#if defined(LUCID_DEBUG)
static u32 appendText(char *pDst, u32 pos, u32 cap, const char *pText)
{
    u32 i = 0u;
    while ((pText[i] != '\0') && (pos + 1u < cap))
    {
        pDst[pos] = pText[i];
        pos += 1u;
        i += 1u;
    }
    pDst[pos] = '\0';
    return pos;
}

static u32 appendU64(char *pDst, u32 pos, u32 cap, u64 value)
{
    char digits[24];
    u32 digitCount = 0u;
    if (value == 0u)
    {
        digits[digitCount] = '0';
        digitCount += 1u;
    }
    else
    {
        while (value > 0u)
        {
            digits[digitCount] = static_cast<char>('0' + (value % 10u));
            value /= 10u;
            digitCount += 1u;
        }
    }

    while ((digitCount > 0u) && (pos + 1u < cap))
    {
        digitCount -= 1u;
        pDst[pos] = digits[digitCount];
        pos += 1u;
    }
    pDst[pos] = '\0';
    return pos;
}

static void logResizeDebug(u32 width, u32 height)
{
    char line[64];
    u32 pos = 0u;
    pos = appendText(line, pos, static_cast<u32>(ARRAY_COUNT(line)), "Resize: ");
    pos = appendU64(line, pos, static_cast<u32>(ARRAY_COUNT(line)), static_cast<u64>(width));
    pos = appendText(line, pos, static_cast<u32>(ARRAY_COUNT(line)), "x");
    appendU64(line, pos, static_cast<u32>(ARRAY_COUNT(line)), static_cast<u64>(height));
    platformLogInfo(line);
}

static void logFpsDebug(u64 frameCount, u64 elapsedNs)
{
    if ((frameCount == 0u) || (elapsedNs == 0u))
    {
        return;
    }

    const u64 fps = (frameCount * NanosPerSecond) / elapsedNs;
    const u64 avgFrameUs = (elapsedNs / frameCount) / 1000ull;
    const u64 avgMsWhole = avgFrameUs / 1000ull;
    const u64 avgMsFrac = (avgFrameUs % 1000ull) / 10ull;

    char line[96];
    u32 pos = 0u;
    pos = appendText(line, pos, static_cast<u32>(ARRAY_COUNT(line)), "FPS: ");
    pos = appendU64(line, pos, static_cast<u32>(ARRAY_COUNT(line)), fps);
    pos = appendText(line, pos, static_cast<u32>(ARRAY_COUNT(line)), " (");
    pos = appendU64(line, pos, static_cast<u32>(ARRAY_COUNT(line)), avgMsWhole);
    pos = appendText(line, pos, static_cast<u32>(ARRAY_COUNT(line)), ".");
    if (avgMsFrac < 10ull)
    {
        pos = appendText(line, pos, static_cast<u32>(ARRAY_COUNT(line)), "0");
    }
    pos = appendU64(line, pos, static_cast<u32>(ARRAY_COUNT(line)), avgMsFrac);
    appendText(line, pos, static_cast<u32>(ARRAY_COUNT(line)), " ms)");
    platformLogInfo(line);
}
#endif

static bool loadShaderBlob(const char *const *ppPaths, u32 pathCount,
                           void *pDstBuffer, u64 dstCapacityBytes,
                           u8 **ppOutData, u64 *pOutSizeBytes)
{
    for (u32 i = 0u; i < pathCount; i += 1u)
    {
        if (platformReadEntireFile(ppPaths[i], pDstBuffer, dstCapacityBytes,
                                   alignof(AssetShaderHeader), ppOutData, pOutSizeBytes) == PlatformResult::Success)
        {
            return true;
        }
    }
    return false;
}

int main()
{
    PlatformWindowDesc windowDesc{};
    windowDesc.pTitle = "lucidGfx";
    windowDesc.width = DefaultWindowWidth;
    windowDesc.height = DefaultWindowHeight;

    PlatformWindow window{};
    if (platformCreateWindow(&windowDesc, &window) != PlatformResult::Success)
    {
        return 1;
    }

    const PlatformNativeWindow initialNativeWindow = platformGetNativeWindow(&window);

    GfxDeviceDesc deviceDesc{};
    deviceDesc.pNativeWindow = &initialNativeWindow;
    deviceDesc.swapchainFormat = GfxFormat::Bgra8Srgb;
    deviceDesc.desiredSwapchainImageCount = 3u;
    deviceDesc.vsync = true;
    deviceDesc.enableValidation = true;

    const GfxDeviceInit init = gfxCreateDevice(&deviceDesc);
    if ((init.result != GfxResult::Success) || (init.pDevice == nullptr))
    {
        platformDestroyWindow(&window);
        return 1;
    }

    GfxDevice *pDevice = init.pDevice;
    const GfxDeviceCaps *pCaps = gfxGetDeviceCaps(pDevice);
    if (pCaps != nullptr)
    {
        platformLogInfo(pCaps->deviceName);
    }

    void *pShaderArena = platformMemoryAlloc(ShaderArenaSizeBytes);
    if (pShaderArena == nullptr)
    {
        platformLogError("Failed to allocate shader arena.");
        gfxDestroyDevice(pDevice);
        platformDestroyWindow(&window);
        return 1;
    }

    u8 *pVertBytes = nullptr;
    u64 vertSizeBytes = 0u;
    if (!loadShaderBlob(VertexShaderPaths, static_cast<u32>(ARRAY_COUNT(VertexShaderPaths)),
                        pShaderArena, ShaderArenaSizeBytes, &pVertBytes, &vertSizeBytes))
    {
        platformLogError("Failed to load triangle.vert.shdr.");
        platformMemoryFree(pShaderArena, ShaderArenaSizeBytes);
        gfxDestroyDevice(pDevice);
        platformDestroyWindow(&window);
        return 1;
    }

    const u64 vertEndOffset = static_cast<u64>((pVertBytes - static_cast<u8*>(pShaderArena))) + vertSizeBytes;
    const u64 remainingBytes = ShaderArenaSizeBytes - vertEndOffset;

    u8 *pFragBytes = nullptr;
    u64 fragSizeBytes = 0u;
    if (!loadShaderBlob(FragmentShaderPaths, static_cast<u32>(ARRAY_COUNT(FragmentShaderPaths)),
                        static_cast<u8*>(pShaderArena) + vertEndOffset, remainingBytes,
                        &pFragBytes, &fragSizeBytes))
    {
        platformLogError("Failed to load triangle.frag.shdr.");
        platformMemoryFree(pShaderArena, ShaderArenaSizeBytes);
        gfxDestroyDevice(pDevice);
        platformDestroyWindow(&window);
        return 1;
    }

    GfxColorTargetDesc colorTarget{};
    colorTarget.format = GfxFormat::Bgra8Srgb;
    colorTarget.writeMask = 0x0Fu;

    GfxGraphicsPsoDesc psoDesc{};
    psoDesc.vertex.pBlobBytes = pVertBytes;
    psoDesc.vertex.blobSizeBytes = vertSizeBytes;
    psoDesc.fragment.pBlobBytes = pFragBytes;
    psoDesc.fragment.blobSizeBytes = fragSizeBytes;
    psoDesc.pColorTargets = &colorTarget;
    psoDesc.colorTargetCount = 1u;
    psoDesc.depthFormat = GfxFormat::Undefined;
    psoDesc.cullMode = GfxCullMode::None;

    GfxPso *pTrianglePso = gfxCreateGraphicsPso(pDevice, &psoDesc);
    platformMemoryFree(pShaderArena, ShaderArenaSizeBytes);

    if (pTrianglePso == nullptr)
    {
        gfxDestroyDevice(pDevice);
        platformDestroyWindow(&window);
        return 1;
    }

    GfxTimelineSemaphore *pFrameTimeline = gfxCreateTimelineSemaphore(pDevice, 0u);
    GfxCommandPool *pCommandPools[FramesInFlight] =
    {
        gfxCreateCommandPool(pDevice),
        gfxCreateCommandPool(pDevice)
    };

    if ((pFrameTimeline == nullptr) || (pCommandPools[0] == nullptr) || (pCommandPools[1] == nullptr))
    {
        gfxDestroyCommandPool(pCommandPools[1]);
        gfxDestroyCommandPool(pCommandPools[0]);
        gfxDestroyTimelineSemaphore(pFrameTimeline);
        gfxDestroyPso(pTrianglePso);
        gfxDestroyDevice(pDevice);
        platformDestroyWindow(&window);
        return 1;
    }

    u64 frameValue = 0u;
    bool vsyncEnabled = true;
    u64 nextFrameNs = platformGetTimeNs();
    u64 lastFrameNs = nextFrameNs;
#if defined(LUCID_DEBUG)
    static constexpr u64 ResizeLogDebounceNs = 250000000ull;
    u64 fpsWindowStartNs = nextFrameNs;
    u64 fpsFrameCount = 0u;
    u64 lastResizeNs = 0u;
    u32 pendingLogWidth = initialNativeWindow.width;
    u32 pendingLogHeight = initialNativeWindow.height;
    bool hasPendingResizeLog = false;
    logResizeDebug(initialNativeWindow.width, initialNativeWindow.height);
#endif

    while (platformPumpEvents(&window))
    {
        const u64 nowNs = platformGetTimeNs();
        const f64 deltaSeconds = static_cast<f64>(nowNs - lastFrameNs) * 1e-9;
        lastFrameNs = nowNs;
        (void)deltaSeconds;

        const PlatformInputState input = platformGetInputState(&window);
        if (input.vsyncTogglePressed)
        {
            vsyncEnabled = !vsyncEnabled;
            (void)gfxSetSwapchainVsync(pDevice, vsyncEnabled);
        }

        const PlatformNativeWindow nativeWindow = platformGetNativeWindow(&window);
        if (platformConsumeResizeFlag(&window))
        {
#if defined(LUCID_DEBUG)
            pendingLogWidth = nativeWindow.width;
            pendingLogHeight = nativeWindow.height;
            lastResizeNs = nowNs;
            hasPendingResizeLog = true;
#endif
        }

#if defined(LUCID_DEBUG)
        if (hasPendingResizeLog && ((nowNs - lastResizeNs) >= ResizeLogDebounceNs))
        {
            logResizeDebug(pendingLogWidth, pendingLogHeight);
            hasPendingResizeLog = false;
        }
#endif

        if (frameValue >= FramesInFlight)
        {
            GfxTimelinePoint waitPoint{};
            waitPoint.pSemaphore = pFrameTimeline;
            waitPoint.value = frameValue - (FramesInFlight - 1u);
            gfxWaitTimeline(waitPoint);
        }

        GfxCommandPool *pCommandPool = pCommandPools[frameValue % FramesInFlight];
        gfxResetCommandPool(pCommandPool);

        GfxCommandBuffer *pCommands = gfxBeginCommands(pCommandPool);
        if (pCommands != nullptr)
        {
            const GfxSwapchainFrame frame = gfxAcquire(pCommands, &nativeWindow);
            if (frame.pRenderView != nullptr)
            {
                GfxColorAttachment colorAttachment{};
                colorAttachment.pRenderView = frame.pRenderView;
                colorAttachment.load = GfxLoadOp::Clear;
                colorAttachment.store = GfxStoreOp::Store;
                colorAttachment.clear.r = 0.06f;
                colorAttachment.clear.g = 0.08f;
                colorAttachment.clear.b = 0.12f;
                colorAttachment.clear.a = 1.0f;

                GfxRenderingDesc renderingDesc{};
                renderingDesc.pColors = &colorAttachment;
                renderingDesc.colorCount = 1u;

                gfxBeginRendering(pCommands, &renderingDesc);
                gfxBindPso(pCommands, pTrianglePso);
                gfxDraw(pCommands, nullptr, 3u, 1u, 0u, 0u);
                gfxEndRendering(pCommands);
                gfxEndCommands(pCommands);

                frameValue += 1u;

                GfxSubmitDesc submitDesc{};
                submitDesc.ppCommands = &pCommands;
                submitDesc.commandCount = 1u;
                submitDesc.completion.pSemaphore = pFrameTimeline;
                submitDesc.completion.value = frameValue;
                gfxSubmitAndPresent(pDevice, &submitDesc);
            }
            else
            {
                gfxEndCommands(pCommands);
            }
        }

        if (!vsyncEnabled)
        {
            nextFrameNs += TargetFrameNs;
            const u64 afterFrameNs = platformGetTimeNs();
            if (afterFrameNs < nextFrameNs)
            {
                platformSleepUntilNs(nextFrameNs);
            }
            else
            {
                nextFrameNs = afterFrameNs;
            }
        }
        else
        {
            nextFrameNs = platformGetTimeNs();
        }

#if defined(LUCID_DEBUG)
        fpsFrameCount += 1u;
        const u64 fpsNowNs = platformGetTimeNs();
        const u64 fpsElapsedNs = fpsNowNs - fpsWindowStartNs;
        if (fpsElapsedNs >= NanosPerSecond)
        {
            logFpsDebug(fpsFrameCount, fpsElapsedNs);
            fpsWindowStartNs = fpsNowNs;
            fpsFrameCount = 0u;
        }
#endif
    }

    gfxWaitIdle(pDevice);
    gfxDestroyCommandPool(pCommandPools[1]);
    gfxDestroyCommandPool(pCommandPools[0]);
    gfxDestroyTimelineSemaphore(pFrameTimeline);
    gfxDestroyPso(pTrianglePso);
    gfxDestroyDevice(pDevice);
    platformDestroyWindow(&window);
    return 0;
}
