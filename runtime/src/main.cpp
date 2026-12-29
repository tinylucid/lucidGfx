#include "runtime/src/gfx.h"
#include "runtime/src/platform.h"

#if defined(LUCID_DEBUG)
    #include "runtime/src/debugOverlay.h"
#endif


static constexpr glm::uvec2 DefaultWindowExtent{ 3840u, 2160u };
static constexpr GfxFormat SwapchainFormat = GfxFormat::Bgra8Srgb;
static constexpr u32 SwapchainImageCount = 3u;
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

struct FramePaceInfo
{
    const char *pLabel;
    GfxPresentMode presentMode;
};

static constexpr FramePaceInfo FramePaceLut[static_cast<u32>(FramePaceMode::Count)] =
{
    { "VSYNC", GfxPresentMode::Vsync },
    { "MAILBOX 144", GfxPresentMode::Mailbox },
    { "UNCAPPED", GfxPresentMode::Immediate }
};

static constexpr const char *TriangleVertexPaths[] =
{
    "cooked/shaders/triangle.vert.shdr"
#if defined(LUCID_SHADER_DIR)
    , LUCID_SHADER_DIR "/triangle.vert.shdr"
#endif
};

static constexpr const char *TriangleFragmentPaths[] =
{
    "cooked/shaders/triangle.frag.shdr"
#if defined(LUCID_SHADER_DIR)
    , LUCID_SHADER_DIR "/triangle.frag.shdr"
#endif
};

#if defined(LUCID_DEBUG)
static constexpr const char *DebugTextVertexPaths[] =
{
    "cooked/shaders/debugText.vert.shdr"
#if defined(LUCID_SHADER_DIR)
    , LUCID_SHADER_DIR "/debugText.vert.shdr"
#endif
};

static constexpr const char *DebugTextFragmentPaths[] =
{
    "cooked/shaders/debugText.frag.shdr"
#if defined(LUCID_SHADER_DIR)
    , LUCID_SHADER_DIR "/debugText.frag.shdr"
#endif
};
#endif

// Bump arena for startup shader blobs; released once every PSO is created.
struct ShaderArena
{
    u8 *pBytes;
    u64 capacityBytes;
    u64 usedBytes;
};

#if defined(LUCID_DEBUG)
struct FrameStats
{
    u64 lastFrameStartNs;
    u64 frameIntervalNs;
    u64 cpuWorkNs;
    u64 gpuFrameNs;
    u64 fpsWindowStartNs;
    u64 fpsFrameCount;
    u64 fps;
};
#endif

struct App
{
    DISALLOW_COPY_AND_MOVE(App);

    App() = default;

    PlatformWindow window{};
    GfxDevice *pDevice = nullptr;
    GfxPso *pTrianglePso = nullptr;
    GfxTimelineSemaphore *pFrameTimeline = nullptr;
    GfxCommandPool *pCommandPools[FramesInFlight]{};
    FramePaceMode paceMode = FramePaceMode::Vsync;
    u64 submittedFrameCount = 0u;
    u64 nextFrameNs = 0u;

#if defined(LUCID_DEBUG)
    DebugOverlay debugOverlay{};
    FrameStats stats{};
    bool hasDebugOverlay = false;
#endif
};

static bool createApp(App *pApp);
static bool createPsos(App *pApp);
static bool createTrianglePso(App *pApp, ShaderArena *pArena);
static bool loadShaderStage(const char *const *ppPaths, u32 pathCount, ShaderArena *pArena, GfxShaderStage *pOutStage);
static void destroyApp(App *pApp);
static void updatePaceMode(App *pApp);
static GfxResult renderFrame(App *pApp, bool *pOutPresented);
static void paceFrame(App *pApp, bool wasPresented);

#if defined(LUCID_DEBUG)
static bool createDebugOverlay(App *pApp, ShaderArena *pArena);
static void beginFrameStats(FrameStats *pStats);
static void drawDebugOverlay(App *pApp, GfxCommandBuffer *pCommands, u32 slotIndex, glm::uvec2 extent);
static void endFrameStats(FrameStats *pStats, bool wasPresented);
#endif

static bool createApp(App *pApp)
{
    PlatformWindowDesc windowDesc{};
    windowDesc.pTitle = "lucidGfx";
    windowDesc.extent = DefaultWindowExtent;
    if (platformCreateWindow(&windowDesc, &pApp->window) != PlatformResult::Success)
    {
        return false;
    }

    const PlatformNativeWindow nativeWindow = platformGetNativeWindow(&pApp->window);

    GfxDeviceDesc deviceDesc{};
    deviceDesc.pNativeWindow = &nativeWindow;
    deviceDesc.swapchainFormat = SwapchainFormat;
    deviceDesc.presentMode = FramePaceLut[static_cast<u32>(pApp->paceMode)].presentMode;
    deviceDesc.desiredSwapchainImageCount = SwapchainImageCount;
    deviceDesc.enableValidation = true;

    const GfxDeviceInit init = gfxCreateDevice(&deviceDesc);
    if (init.result != GfxResult::Success)
    {
        platformLogError("Failed to create gfx device.");
        return false;
    }
    pApp->pDevice = init.pDevice;
    platformLogInfo(gfxGetDeviceCaps(pApp->pDevice)->deviceName);

    if (!createPsos(pApp))
    {
        return false;
    }

    pApp->pFrameTimeline = gfxCreateTimelineSemaphore(pApp->pDevice, 0u);
    if (pApp->pFrameTimeline == nullptr)
    {
        platformLogError("Failed to create frame timeline.");
        return false;
    }

    for (u32 i = 0u; i < FramesInFlight; i += 1u)
    {
        pApp->pCommandPools[i] = gfxCreateCommandPool(pApp->pDevice);
        if (pApp->pCommandPools[i] == nullptr)
        {
            platformLogError("Failed to create command pool.");
            return false;
        }
    }

    pApp->nextFrameNs = platformGetTimeNs();
#if defined(LUCID_DEBUG)
    pApp->stats.lastFrameStartNs = pApp->nextFrameNs;
    pApp->stats.fpsWindowStartNs = pApp->nextFrameNs;
#endif
    return true;
}

static bool createPsos(App *pApp)
{
    ShaderArena arena{};
    arena.pBytes = static_cast<u8*>(platformMemoryAlloc(ShaderArenaSizeBytes));
    arena.capacityBytes = ShaderArenaSizeBytes;
    if (arena.pBytes == nullptr)
    {
        platformLogError("Failed to allocate shader arena.");
        return false;
    }

    const bool hasTrianglePso = createTrianglePso(pApp, &arena);
#if defined(LUCID_DEBUG)
    if (hasTrianglePso)
    {
        pApp->hasDebugOverlay = createDebugOverlay(pApp, &arena);
        if (!pApp->hasDebugOverlay)
        {
            platformLogError("Debug text overlay disabled (failed to load/create debugText shaders).");
        }
    }
#endif

    platformMemoryFree(arena.pBytes, arena.capacityBytes);
    return hasTrianglePso;
}

static bool createTrianglePso(App *pApp, ShaderArena *pArena)
{
    GfxColorTargetDesc colorTarget{};
    colorTarget.format = SwapchainFormat;
    colorTarget.writeMask = 0x0Fu;

    GfxGraphicsPsoDesc psoDesc{};
    psoDesc.pColorTargets = &colorTarget;
    psoDesc.colorTargetCount = 1u;
    psoDesc.depthFormat = GfxFormat::Undefined;
    psoDesc.cullMode = GfxCullMode::None;

    if (!loadShaderStage(TriangleVertexPaths, ARRAY_COUNT(TriangleVertexPaths), pArena, &psoDesc.vertex))
    {
        platformLogError("Failed to load triangle.vert.shdr.");
        return false;
    }

    if (!loadShaderStage(TriangleFragmentPaths, ARRAY_COUNT(TriangleFragmentPaths), pArena, &psoDesc.fragment))
    {
        platformLogError("Failed to load triangle.frag.shdr.");
        return false;
    }

    pApp->pTrianglePso = gfxCreateGraphicsPso(pApp->pDevice, &psoDesc);
    return pApp->pTrianglePso != nullptr;
}

static bool loadShaderStage(const char *const *ppPaths, u32 pathCount, ShaderArena *pArena, GfxShaderStage *pOutStage)
{
    for (u32 i = 0u; i < pathCount; i += 1u)
    {
        u8 *pBlobBytes = nullptr;
        u64 blobSizeBytes = 0u;
        const PlatformResult result = platformReadEntireFile(ppPaths[i], pArena->pBytes + pArena->usedBytes,
                                                             pArena->capacityBytes - pArena->usedBytes,
                                                             alignof(AssetShaderHeader), &pBlobBytes, &blobSizeBytes);
        if (result == PlatformResult::Success)
        {
            pArena->usedBytes = static_cast<u64>(pBlobBytes - pArena->pBytes) + blobSizeBytes;
            pOutStage->pBlobBytes = pBlobBytes;
            pOutStage->blobSizeBytes = blobSizeBytes;
            return true;
        }
    }
    return false;
}

static void destroyApp(App *pApp)
{
    gfxWaitIdle(pApp->pDevice);
    for (u32 i = 0u; i < FramesInFlight; i += 1u)
    {
        gfxDestroyCommandPool(pApp->pCommandPools[i]);
    }
    gfxDestroyTimelineSemaphore(pApp->pFrameTimeline);
#if defined(LUCID_DEBUG)
    debugOverlayDestroy(&pApp->debugOverlay);
#endif
    gfxDestroyPso(pApp->pTrianglePso);
    gfxDestroyDevice(pApp->pDevice);
    platformDestroyWindow(&pApp->window);
}

static void updatePaceMode(App *pApp)
{
    if (!platformGetInputState(&pApp->window).vsyncTogglePressed)
    {
        return;
    }

    const u32 nextIndex = (static_cast<u32>(pApp->paceMode) + 1u) % static_cast<u32>(FramePaceMode::Count);
    if (gfxSetPresentMode(pApp->pDevice, FramePaceLut[nextIndex].presentMode) == GfxResult::Success)
    {
        pApp->paceMode = static_cast<FramePaceMode>(nextIndex);
    }
}

static GfxResult renderFrame(App *pApp, bool *pOutPresented)
{
    *pOutPresented = false;

    const u32 slotIndex = static_cast<u32>(pApp->submittedFrameCount % FramesInFlight);
    if (pApp->submittedFrameCount >= FramesInFlight)
    {
        GfxTimelinePoint waitPoint{};
        waitPoint.pSemaphore = pApp->pFrameTimeline;
        waitPoint.value = pApp->submittedFrameCount - (FramesInFlight - 1u);
        gfxWaitTimeline(waitPoint);

#if defined(LUCID_DEBUG)
        const u64 gpuFrameNs = gfxReadGpuTimeNs(pApp->pDevice, slotIndex);
        if (gpuFrameNs > 0u)
        {
            pApp->stats.gpuFrameNs = gpuFrameNs;
        }
#endif
    }

    gfxResetCommandPool(pApp->pCommandPools[slotIndex]);
    GfxCommandBuffer *pCommands = gfxBeginCommands(pApp->pCommandPools[slotIndex]);
    if (pCommands == nullptr)
    {
        return GfxResult::DriverError;
    }

    const PlatformNativeWindow nativeWindow = platformGetNativeWindow(&pApp->window);
    const GfxSwapchainFrame frame = gfxAcquire(pCommands, &nativeWindow);
    if (frame.pRenderView == nullptr)
    {
        gfxEndCommands(pCommands);
        return frame.result;
    }

#if defined(LUCID_DEBUG)
    const u64 cpuWorkStartNs = platformGetTimeNs();
    gfxBeginGpuTimer(pCommands, slotIndex);
#endif

    GfxColorAttachment colorAttachment{};
    colorAttachment.pRenderView = frame.pRenderView;
    colorAttachment.load = GfxLoadOp::Clear;
    colorAttachment.store = GfxStoreOp::Store;
    colorAttachment.clear = glm::vec4(0.06f, 0.08f, 0.12f, 1.0f);

    GfxRenderingDesc renderingDesc{};
    renderingDesc.pColors = &colorAttachment;
    renderingDesc.colorCount = 1u;

    gfxBeginRendering(pCommands, &renderingDesc);
    gfxBindPso(pCommands, pApp->pTrianglePso);
    gfxDraw(pCommands, 0u, 3u, 1u, 0u, 0u);
#if defined(LUCID_DEBUG)
    drawDebugOverlay(pApp, pCommands, slotIndex, frame.extent);
#endif
    gfxEndRendering(pCommands);

#if defined(LUCID_DEBUG)
    gfxEndGpuTimer(pCommands, slotIndex);
#endif
    gfxEndCommands(pCommands);

    GfxSubmitDesc submitDesc{};
    submitDesc.ppCommands = &pCommands;
    submitDesc.commandCount = 1u;
    submitDesc.completion.pSemaphore = pApp->pFrameTimeline;
    submitDesc.completion.value = pApp->submittedFrameCount + 1u;

    const GfxResult result = gfxSubmitAndPresent(pApp->pDevice, &submitDesc, pOutPresented);
    if (result != GfxResult::Success)
    {
        return result;
    }
    pApp->submittedFrameCount += 1u;

#if defined(LUCID_DEBUG)
    pApp->stats.cpuWorkNs = platformGetTimeNs() - cpuWorkStartNs;
#endif
    return GfxResult::Success;
}

static void paceFrame(App *pApp, bool wasPresented)
{
    if (!wasPresented)
    {
        platformSleepUntilNs(platformGetTimeNs() + MinimizedSleepNs);
    }
    else if (pApp->paceMode == FramePaceMode::Mailbox144)
    {
        pApp->nextFrameNs += TargetFrameNs;
        if (platformGetTimeNs() < pApp->nextFrameNs)
        {
            platformSleepUntilNs(pApp->nextFrameNs);
            return;
        }
    }

    // Restart the cadence from now whenever the frame was not paced by the deadline above.
    pApp->nextFrameNs = platformGetTimeNs();
}

#if defined(LUCID_DEBUG)
static bool createDebugOverlay(App *pApp, ShaderArena *pArena)
{
    GfxShaderStage vertexShader{};
    GfxShaderStage fragmentShader{};
    if (!loadShaderStage(DebugTextVertexPaths, ARRAY_COUNT(DebugTextVertexPaths), pArena, &vertexShader) ||
        !loadShaderStage(DebugTextFragmentPaths, ARRAY_COUNT(DebugTextFragmentPaths), pArena, &fragmentShader))
    {
        return false;
    }

    return debugOverlayCreate(pApp->pDevice, &vertexShader, &fragmentShader, SwapchainFormat, &pApp->debugOverlay);
}

static void beginFrameStats(FrameStats *pStats)
{
    const u64 nowNs = platformGetTimeNs();
    pStats->frameIntervalNs = nowNs - pStats->lastFrameStartNs;
    pStats->lastFrameStartNs = nowNs;
}

static void drawDebugOverlay(App *pApp, GfxCommandBuffer *pCommands, u32 slotIndex, glm::uvec2 extent)
{
    if (!pApp->hasDebugOverlay)
    {
        return;
    }

    DebugOverlayMetrics metrics{};
    metrics.pGpuName = gfxGetDeviceCaps(pApp->pDevice)->deviceName;
    metrics.fps = pApp->stats.fps;
    metrics.frameIntervalNs = pApp->stats.frameIntervalNs;
    metrics.cpuWorkNs = pApp->stats.cpuWorkNs;
    metrics.gpuFrameNs = pApp->stats.gpuFrameNs;
    metrics.frameIndex = pApp->submittedFrameCount;
    metrics.extent = extent;
    metrics.swapchainImageCount = gfxGetSwapchainImageCount(pApp->pDevice);
    metrics.pPresentMode = FramePaceLut[static_cast<u32>(pApp->paceMode)].pLabel;

    debugOverlayBeginFrame(&pApp->debugOverlay, slotIndex, extent);
    debugOverlayAddMetrics(&pApp->debugOverlay, &metrics);
    debugOverlayDraw(&pApp->debugOverlay, pCommands);
}

static void endFrameStats(FrameStats *pStats, bool wasPresented)
{
    if (wasPresented)
    {
        pStats->fpsFrameCount += 1u;
    }

    const u64 nowNs = platformGetTimeNs();
    const u64 elapsedNs = nowNs - pStats->fpsWindowStartNs;
    if (elapsedNs >= NanosPerSecond)
    {
        pStats->fps = (pStats->fpsFrameCount * NanosPerSecond) / elapsedNs;
        pStats->fpsWindowStartNs = nowNs;
        pStats->fpsFrameCount = 0u;
    }
}
#endif

int main()
{
    App app{};
    if (!createApp(&app))
    {
        destroyApp(&app);
        return 1;
    }

    GfxResult result = GfxResult::Success;
    while (platformPumpEvents(&app.window))
    {
#if defined(LUCID_DEBUG)
        beginFrameStats(&app.stats);
#endif
        updatePaceMode(&app);

        bool wasPresented = false;
        result = renderFrame(&app, &wasPresented);
        if (result != GfxResult::Success)
        {
            platformLogError("Fatal gfx error; shutting down.");
            break;
        }

        paceFrame(&app, wasPresented);
#if defined(LUCID_DEBUG)
        endFrameStats(&app.stats, wasPresented);
#endif
    }

    destroyApp(&app);
    return (result == GfxResult::Success) ? 0 : 1;
}
