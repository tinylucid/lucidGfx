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
        (void)platformConsumeResizeFlag(&window);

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
