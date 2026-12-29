#include "runtime/src/gfx.h"
#include "runtime/src/platform.h"

#if defined(LUCID_DEBUG)
    #include "runtime/src/debugOverlay.h"
#endif


static constexpr u32 DefaultWindowWidth = 3840u;
static constexpr u32 DefaultWindowHeight = 2160u;
static constexpr u32 FramesInFlight = 2u;
static constexpr u64 NanosPerSecond = 1000000000ull;
static constexpr u64 MailboxTargetFps = 144ull;
static constexpr u64 TargetFrameNs = NanosPerSecond / MailboxTargetFps;
static constexpr u64 MinimizedSleepNs = 16000000ull;
static constexpr u64 ShaderArenaSizeBytes = 1024ull * 1024ull;

#if defined(LUCID_DEBUG)
static_assert(FramesInFlight <= DebugOverlayFrameSlots, "DebugOverlayFrameSlots must cover FramesInFlight.");
#endif

enum class FramePaceMode : u32
{
    Vsync = 0u,
    Mailbox144 = 1u,
    Uncapped = 2u,
    Count = 3u
};

#if defined(LUCID_DEBUG)
static const char *getFramePaceLabel(FramePaceMode mode)
{
    switch (mode)
    {
        case FramePaceMode::Vsync:
            return "VSYNC";
        case FramePaceMode::Mailbox144:
            return "MAILBOX 144";
        case FramePaceMode::Uncapped:
            return "UNCAPPED";
        case FramePaceMode::Count:
            return "VSYNC";
    }
    return "VSYNC";
}
#endif

static GfxPresentMode getGfxPresentMode(FramePaceMode mode)
{
    switch (mode)
    {
        case FramePaceMode::Vsync:
            return GfxPresentMode::Vsync;
        case FramePaceMode::Mailbox144:
            return GfxPresentMode::Mailbox;
        case FramePaceMode::Uncapped:
            return GfxPresentMode::Immediate;
        case FramePaceMode::Count:
            return GfxPresentMode::Vsync;
    }
    return GfxPresentMode::Vsync;
}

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
static const char *const DebugTextVertPaths[] =
{
    "cooked/shaders/debugText.vert.shdr"
#if defined(LUCID_SHADER_DIR)
    , LUCID_SHADER_DIR "/debugText.vert.shdr"
#endif
};

static const char *const DebugTextFragPaths[] =
{
    "cooked/shaders/debugText.frag.shdr"
#if defined(LUCID_SHADER_DIR)
    , LUCID_SHADER_DIR "/debugText.frag.shdr"
#endif
};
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
#if defined(LUCID_DEBUG)
    DebugOverlay debugOverlay{};
    bool hasDebugOverlay = false;

    u8 *pTextVertBytes = nullptr;
    u64 textVertSizeBytes = 0u;
    const u64 fragEndOffset = static_cast<u64>((pFragBytes - static_cast<u8*>(pShaderArena))) + fragSizeBytes;
    const u64 textVertRemBytes = ShaderArenaSizeBytes - fragEndOffset;
    if (loadShaderBlob(DebugTextVertPaths, static_cast<u32>(ARRAY_COUNT(DebugTextVertPaths)),
                       static_cast<u8*>(pShaderArena) + fragEndOffset, textVertRemBytes,
                       &pTextVertBytes, &textVertSizeBytes))
    {
        const u64 textVertEndOffset = static_cast<u64>((pTextVertBytes - static_cast<u8*>(pShaderArena))) +
                                      textVertSizeBytes;
        const u64 textFragRemBytes = ShaderArenaSizeBytes - textVertEndOffset;
        u8 *pTextFragBytes = nullptr;
        u64 textFragSizeBytes = 0u;
        if (loadShaderBlob(DebugTextFragPaths, static_cast<u32>(ARRAY_COUNT(DebugTextFragPaths)),
                           static_cast<u8*>(pShaderArena) + textVertEndOffset, textFragRemBytes,
                           &pTextFragBytes, &textFragSizeBytes))
        {
            hasDebugOverlay = debugOverlayCreate(pDevice, pTextVertBytes, textVertSizeBytes,
                                                 pTextFragBytes, textFragSizeBytes,
                                                 GfxFormat::Bgra8Srgb, &debugOverlay);
        }
    }
    if (!hasDebugOverlay)
    {
        platformLogError("Debug text overlay disabled (failed to load/create debugText shaders).");
    }
#endif
    platformMemoryFree(pShaderArena, ShaderArenaSizeBytes);

    if (pTrianglePso == nullptr)
    {
#if defined(LUCID_DEBUG)
        debugOverlayDestroy(&debugOverlay);
#endif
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
#if defined(LUCID_DEBUG)
        debugOverlayDestroy(&debugOverlay);
#endif
        gfxDestroyPso(pTrianglePso);
        gfxDestroyDevice(pDevice);
        platformDestroyWindow(&window);
        return 1;
    }

    u64 frameValue = 0u;
    FramePaceMode paceMode = FramePaceMode::Vsync;
    u64 nextFrameNs = platformGetTimeNs();
    u64 lastFrameNs = nextFrameNs;
#if defined(LUCID_DEBUG)
    u64 fpsWindowStartNs = nextFrameNs;
    u64 fpsFrameCount = 0u;
    u64 lastPublishedFps = 0u;
    u64 lastFrameIntervalNs = 0u;
    u64 lastCpuWorkNs = 0u;
    u64 lastGpuFrameNs = 0u;
#endif

    while (platformPumpEvents(&window))
    {
        const u64 nowNs = platformGetTimeNs();
        const u64 frameDeltaNs = nowNs - lastFrameNs;
        lastFrameNs = nowNs;
        (void)frameDeltaNs;

#if defined(LUCID_DEBUG)
        lastFrameIntervalNs = frameDeltaNs;
#endif

        const PlatformInputState input = platformGetInputState(&window);
        if (input.vsyncTogglePressed)
        {
            const u32 nextIndex = (static_cast<u32>(paceMode) + 1u) % static_cast<u32>(FramePaceMode::Count);
            paceMode = static_cast<FramePaceMode>(nextIndex);
            (void)gfxSetPresentMode(pDevice, getGfxPresentMode(paceMode));
            nextFrameNs = platformGetTimeNs();
        }

        const PlatformNativeWindow nativeWindow = platformGetNativeWindow(&window);
        (void)platformConsumeResizeFlag(&window);

        if (frameValue >= FramesInFlight)
        {
            GfxTimelinePoint waitPoint{};
            waitPoint.pSemaphore = pFrameTimeline;
            waitPoint.value = frameValue - (FramesInFlight - 1u);
            gfxWaitTimeline(waitPoint);
        }

        const u32 slotIndex = static_cast<u32>(frameValue % FramesInFlight);
#if defined(LUCID_DEBUG)
        if (frameValue >= FramesInFlight)
        {
            const u64 sampledGpuNs = gfxReadGpuTimeNs(pDevice, slotIndex);
            if (sampledGpuNs > 0u)
            {
                lastGpuFrameNs = sampledGpuNs;
            }
        }
#endif

        GfxCommandPool *pCommandPool = pCommandPools[slotIndex];
        gfxResetCommandPool(pCommandPool);

        bool framePresented = false;
        GfxCommandBuffer *pCommands = gfxBeginCommands(pCommandPool);
        if (pCommands != nullptr)
        {
            const GfxSwapchainFrame frame = gfxAcquire(pCommands, &nativeWindow);
            if (frame.pRenderView != nullptr)
            {
#if defined(LUCID_DEBUG)
                const u64 cpuWorkStartNs = platformGetTimeNs();
                gfxBeginGpuTimer(pCommands, slotIndex);
#endif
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
#if defined(LUCID_DEBUG)
                if (hasDebugOverlay)
                {
                    DebugOverlayMetrics metrics{};
                    metrics.pGpuName = (pCaps != nullptr) ? pCaps->deviceName : "Unknown GPU";
                    metrics.fps = lastPublishedFps;
                    metrics.frameIntervalNs = lastFrameIntervalNs;
                    metrics.cpuWorkNs = lastCpuWorkNs;
                    metrics.gpuFrameNs = lastGpuFrameNs;
                    metrics.frameIndex = frameValue;
                    metrics.width = frame.extent.x;
                    metrics.height = frame.extent.y;
                    metrics.swapchainImageCount = gfxGetSwapchainImageCount(pDevice);
                    metrics.pPresentMode = getFramePaceLabel(paceMode);

                    debugOverlayBeginFrame(&debugOverlay, slotIndex, frame.extent.x, frame.extent.y);
                    debugOverlayAddMetrics(&debugOverlay, &metrics);
                    debugOverlayDraw(&debugOverlay, pCommands);
                }
#endif
                gfxEndRendering(pCommands);
#if defined(LUCID_DEBUG)
                gfxEndGpuTimer(pCommands, slotIndex);
#endif
                gfxEndCommands(pCommands);

                frameValue += 1u;

                GfxSubmitDesc submitDesc{};
                submitDesc.ppCommands = &pCommands;
                submitDesc.commandCount = 1u;
                submitDesc.completion.pSemaphore = pFrameTimeline;
                submitDesc.completion.value = frameValue;
                framePresented = gfxSubmitAndPresent(pDevice, &submitDesc);
#if defined(LUCID_DEBUG)
                lastCpuWorkNs = platformGetTimeNs() - cpuWorkStartNs;
#endif
            }
            else
            {
                gfxEndCommands(pCommands);
            }
        }

        if (!framePresented)
        {
            const u64 idleNowNs = platformGetTimeNs();
            platformSleepUntilNs(idleNowNs + MinimizedSleepNs);
            nextFrameNs = platformGetTimeNs();
        }
        else if (paceMode == FramePaceMode::Mailbox144)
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
        if (framePresented)
        {
            fpsFrameCount += 1u;
        }
        const u64 fpsNowNs = platformGetTimeNs();
        const u64 fpsElapsedNs = fpsNowNs - fpsWindowStartNs;
        if (fpsElapsedNs >= NanosPerSecond)
        {
            lastPublishedFps = (fpsFrameCount * NanosPerSecond) / fpsElapsedNs;
            fpsWindowStartNs = fpsNowNs;
            fpsFrameCount = 0u;
        }
#endif
    }

    gfxWaitIdle(pDevice);
#if defined(LUCID_DEBUG)
    debugOverlayDestroy(&debugOverlay);
#endif
    gfxDestroyCommandPool(pCommandPools[1]);
    gfxDestroyCommandPool(pCommandPools[0]);
    gfxDestroyTimelineSemaphore(pFrameTimeline);
    gfxDestroyPso(pTrianglePso);
    gfxDestroyDevice(pDevice);
    platformDestroyWindow(&window);
    return 0;
}
