#include "runtime/src/debugUi.h"
#include "runtime/src/gfx.h"
#include "runtime/src/meshPass.h"
#include "runtime/src/orbitCamera.h"
#include "runtime/src/platform.h"
#include "runtime/src/stringUtil.h"
#include "shared/gpuAbi.h"

#if defined(LUCID_DEBUG)
    #include "runtime/src/debugOverlay.h"
#endif

#include <glm/common.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/trigonometric.hpp>


static constexpr glm::uvec2 DefaultWindowExtent{ 3840u, 2160u };
static constexpr GfxFormat SwapchainFormat = GfxFormat::Bgra8Srgb;
static constexpr u32 SwapchainImageCount = 3u;
static constexpr u32 FramesInFlight = 2u;
static constexpr u64 NanosPerSecond = 1000000000ull;
static constexpr u64 MailboxTargetFps = 144ull;
static constexpr u64 TargetFrameNs = NanosPerSecond / MailboxTargetFps;
static constexpr f64 GpuTimeSmoothing = 0.05; // Weight of the newest frame in the displayed GPU times.
static constexpr u64 MinimizedSleepNs = 16000000ull;
static constexpr u64 ShaderArenaSizeBytes = 1024ull * 1024ull;
static constexpr u32 MaxPathBytes = 1024u;
static constexpr const char *DefaultMeshPaths[] = { "cooked/nymph.meshbin" };
static constexpr f32 VerticalFovRadians = 0.7f;
static constexpr f64 TurntableRadiansPerSecond = 0.4;
static constexpr f32 DefaultLodErrorPixels = 1.0f;

static_assert(FramesInFlight <= MeshPassFrameSlots, "MeshPassFrameSlots must cover FramesInFlight.");
static_assert(FramesInFlight <= GfxTimestampSlots, "GfxTimestampSlots must cover FramesInFlight.");
static_assert(FramesInFlight <= DebugUiFrameSlots, "DebugUiFrameSlots must cover FramesInFlight.");
static_assert(MeshPassMaxMeshes <= MeshPassMaxInstances, "Every mesh must fit as an instance.");

#if defined(LUCID_DEBUG)
static_assert(FramesInFlight <= DebugOverlayFrameSlots, "DebugOverlayFrameSlots must cover FramesInFlight.");

// Lets every file of one cook pass arrive before reloading, so stages are never mixed across versions.
static constexpr u64 ShaderReloadDelayNs = 10000000ull;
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

static constexpr const char *PresentModeNames[] =
{
    FramePaceLut[0].pLabel, FramePaceLut[1].pLabel, FramePaceLut[2].pLabel
};
static_assert(ARRAY_COUNT(PresentModeNames) == static_cast<u32>(FramePaceMode::Count), "Missing present mode.");

// Consecutive GPU timestamps of a frame. Each one marks the end of the pass it is named after.
enum class FrameTimestamp : u32
{
    Begin = 0u,
    ClusterCull = 1u,
    Visibility = 2u,
    VisibilityShade = 3u,
    Blit = 4u,
    DebugUi = 5u,
    Count = 6u
};

static constexpr u32 FrameTimestampCount = static_cast<u32>(FrameTimestamp::Count);
static constexpr u32 FramePassCount = FrameTimestampCount - 1u;
static constexpr const char *FramePassNames[FramePassCount] =
{
    "clusterCull", "visibility", "visibilityShade", "blitToBackbuffer", "debugUi"
};

static_assert(FrameTimestampCount <= GfxTimestampsPerSlot, "Too many timestamps per frame.");
static_assert((static_cast<u32>(FrameTimestamp::ClusterCull) + MeshPassTimestampCount) ==
              static_cast<u32>(FrameTimestamp::Blit), "The mesh pass writes the timestamps before the blit.");

static constexpr const char *ShaderDirs[] =
{
    "cooked/shaders/"
#if defined(LUCID_SHADER_DIR)
    , LUCID_SHADER_DIR "/"
#endif
};

static constexpr u32 MaxShadersPerSet = 4u;

enum class ShaderSet : u32
{
    Triangle = 0u,
    MeshPass = 1u,
    DebugText = 2u,
    DebugUi = 3u,
    Count = 4u
};

// Shaders that are created and reloaded together.
struct ShaderSetInfo
{
    const char *pName;
    const char *pFiles[MaxShadersPerSet];
    u32 fileCount;
};

static constexpr ShaderSetInfo ShaderSetLut[static_cast<u32>(ShaderSet::Count)] =
{
    { "triangle", { "triangle.vert.shdr", "triangle.frag.shdr" }, 2u },
    { "meshPass", { "clusterCull.comp.shdr", "visibility.mesh.shdr", "visibility.frag.shdr",
                    "visibilityShade.comp.shdr" }, 4u },
    { "debugText", { "debugText.vert.shdr", "debugText.frag.shdr" }, 2u },
    { "debugUi", { "debugUi.vert.shdr", "debugUi.frag.shdr" }, 2u }
};

// Stages in the file order of the shader set.
struct LoadedShaders
{
    GfxShaderStage stages[MaxShadersPerSet];
};

struct MeshList
{
    const char *const *ppPaths;
    u32 count;
};

// Bump arena for shader blobs; released once their PSOs are created.
struct ShaderArena
{
    u8 *pBytes;
    u64 capacityBytes;
    u64 usedBytes;
};

struct FrameStats
{
    u64 lastFrameStartNs;
    u64 frameIntervalNs;
    u64 cpuWorkNs;
    u64 gpuFrameNs;
    f64 smoothedPassTimesNs[FramePassCount];
    MeshPassCounters counters;
    u64 fpsWindowStartNs;
    u64 fpsFrameCount;
    u64 fps;
};

#if defined(LUCID_DEBUG)
struct ShaderReloadState
{
    u64 lastChangeNs;
    bool isStale[static_cast<u32>(ShaderSet::Count)];
};
#endif

struct App
{
    DISALLOW_COPY_AND_MOVE(App);

    App() = default;

    PlatformWindow window{};
    GfxDevice *pDevice = nullptr;
    GfxPso *pTrianglePso = nullptr;
    MeshPass meshPass{};
    GfxTimelineSemaphore *pFrameTimeline = nullptr;
    GfxCommandPool *pCommandPools[FramesInFlight]{};
    FramePaceMode paceMode = FramePaceMode::Vsync;
    u64 submittedFrameCount = 0u;
    u64 nextFrameNs = 0u;
    bool hasMesh = false;

    OrbitCamera camera{};
    OrbitCameraLens cameraLens{};
    MeshPassInstance meshInstances[MeshPassMaxInstances]{};
    f64 turntableAngle = 0.0;
    u32 shadingMode = GpuShadingModeLit;
    f32 lodErrorPixels = DefaultLodErrorPixels;
    u64 lastSceneUpdateNs = 0u;

    DebugUi debugUi{};
    FrameStats stats{};
    bool hasDebugUi = false;

#if defined(LUCID_DEBUG)
    DebugOverlay debugOverlay{};
    bool hasDebugOverlay = false;
    bool isDebugOverlayVisible = false;
    PlatformDirWatch shaderWatch{};
    ShaderReloadState shaderReload{};
#endif
};

static bool createApp(App *pApp, const MeshList &meshList);
static bool createPsos(App *pApp, const MeshList &meshList);
static bool createShaderArena(ShaderArena *pOutArena);
static GfxPso *createTrianglePso(GfxDevice *pDevice, ShaderArena *pArena);
static bool createMeshPass(App *pApp, const MeshList &meshList, ShaderArena *pArena);
static bool createDebugUi(App *pApp, ShaderArena *pArena);
static bool loadShaders(ShaderSet shaderSet, ShaderArena *pArena, LoadedShaders *pOutShaders);
static MeshPassShaders toMeshPassShaders(const LoadedShaders &shaders);
static bool loadShaderStage(const char *pFileName, ShaderArena *pArena, GfxShaderStage *pOutStage);
static void destroyApp(App *pApp);
static void beginFrameStats(FrameStats *pStats);
static void readGpuStats(App *pApp, u32 slotIndex);
static void updateDebugUi(App *pApp);
static DebugUiStats buildDebugUiStats(const App &app, DebugUiPassTime *pPassTimes);
static void updatePaceMode(App *pApp);
static void setPaceMode(App *pApp, FramePaceMode mode);
static void updateScene(App *pApp);
static f32 layoutMeshes(App *pApp, f32 aspect);
static GfxResult renderFrame(App *pApp, bool *pOutPresented);
static bool resizeMeshPass(App *pApp, GfxCommandBuffer *pCommands, glm::uvec2 extent);
static void waitForSubmittedFrames(const App *pApp);
static void renderMeshes(App *pApp, GfxCommandBuffer *pCommands, u32 slotIndex, const GfxRenderView *pBackbuffer);
static void paceFrame(App *pApp, bool wasPresented);
static void endFrameStats(FrameStats *pStats, bool wasPresented);

#if defined(LUCID_DEBUG)
static bool createDebugOverlay(App *pApp, ShaderArena *pArena);
static void updateShaderReload(App *pApp);
static bool isShaderFileOf(const ShaderSetInfo &shaderSet, const char *pFileName);
static void reloadShaderSet(App *pApp, ShaderSet shaderSet, ShaderArena *pArena);
static bool reloadTrianglePso(App *pApp, ShaderArena *pArena);
static bool reloadMeshPass(App *pApp, ShaderArena *pArena);
static bool reloadDebugOverlay(App *pApp, ShaderArena *pArena);
static bool reloadDebugUi(App *pApp, ShaderArena *pArena);
static void updateDebugOverlay(App *pApp);
static void drawDebugOverlay(App *pApp, GfxCommandBuffer *pCommands, u32 slotIndex, glm::uvec2 extent);
#endif

static bool createApp(App *pApp, const MeshList &meshList)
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

#if defined(LUCID_DEBUG)
    // Watch before loading so that no change can slip in between.
    if (platformCreateDirWatch(ShaderDirs, ARRAY_COUNT(ShaderDirs), &pApp->shaderWatch) != PlatformResult::Success)
    {
        platformLogError("Shader hot reload disabled (cannot watch the cooked shader directory).");
    }
#endif

    if (!createPsos(pApp, meshList))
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
    pApp->lastSceneUpdateNs = pApp->nextFrameNs;
    pApp->stats.lastFrameStartNs = pApp->nextFrameNs;
    pApp->stats.fpsWindowStartNs = pApp->nextFrameNs;
    return true;
}

static bool createPsos(App *pApp, const MeshList &meshList)
{
    ShaderArena arena{};
    if (!createShaderArena(&arena))
    {
        return false;
    }

    pApp->pTrianglePso = createTrianglePso(pApp->pDevice, &arena);
    pApp->hasMesh = createMeshPass(pApp, meshList, &arena);
    if (!pApp->hasMesh)
    {
        platformLogInfo("No mesh loaded; drawing the test triangle. Pass .meshbin paths as arguments.");
    }
    pApp->hasDebugUi = createDebugUi(pApp, &arena);
    if (!pApp->hasDebugUi)
    {
        platformLogError("Debug UI disabled (failed to load/create debugUi shaders).");
    }
#if defined(LUCID_DEBUG)
    if (pApp->pTrianglePso != nullptr)
    {
        pApp->hasDebugOverlay = createDebugOverlay(pApp, &arena);
        if (!pApp->hasDebugOverlay)
        {
            platformLogError("Debug text overlay disabled (failed to load/create debugText shaders).");
        }
    }
#endif

    platformMemoryFree(arena.pBytes, arena.capacityBytes);
    return pApp->pTrianglePso != nullptr;
}

static bool createShaderArena(ShaderArena *pOutArena)
{
    pOutArena->pBytes = static_cast<u8*>(platformMemoryAlloc(ShaderArenaSizeBytes));
    pOutArena->capacityBytes = ShaderArenaSizeBytes;
    pOutArena->usedBytes = 0u;
    if (pOutArena->pBytes == nullptr)
    {
        platformLogError("Failed to allocate shader arena.");
        return false;
    }
    return true;
}

static GfxPso *createTrianglePso(GfxDevice *pDevice, ShaderArena *pArena)
{
    LoadedShaders shaders{};
    if (!loadShaders(ShaderSet::Triangle, pArena, &shaders))
    {
        return nullptr;
    }

    GfxColorTargetDesc colorTarget{};
    colorTarget.format = SwapchainFormat;
    colorTarget.writeMask = 0x0Fu;

    GfxGraphicsPsoDesc psoDesc{};
    psoDesc.vertex = shaders.stages[0];
    psoDesc.fragment = shaders.stages[1];
    psoDesc.pColorTargets = &colorTarget;
    psoDesc.colorTargetCount = 1u;
    psoDesc.depthMode = GfxDepthMode::Disabled;
    psoDesc.cullMode = GfxCullMode::None;
    return gfxCreateGraphicsPso(pDevice, &psoDesc);
}

static bool createMeshPass(App *pApp, const MeshList &meshList, ShaderArena *pArena)
{
    LoadedShaders shaders{};
    if (!loadShaders(ShaderSet::MeshPass, pArena, &shaders))
    {
        return false;
    }

    const MeshPassShaders meshPassShaders = toMeshPassShaders(shaders);
    if (!meshPassCreate(pApp->pDevice, &meshPassShaders, &pApp->meshPass))
    {
        return false;
    }

    for (u32 i = 0u; i < meshList.count; i += 1u)
    {
        if (!meshPassAddMesh(&pApp->meshPass, meshList.ppPaths[i]))
        {
            char message[MaxPathBytes];
            stringConcatBounded(message, sizeof(message), "Skipping mesh ", meshList.ppPaths[i]);
            platformLogError(message);
        }
    }

    if (pApp->meshPass.meshCount == 0u)
    {
        meshPassDestroy(&pApp->meshPass);
        return false;
    }
    return true;
}

static bool createDebugUi(App *pApp, ShaderArena *pArena)
{
    LoadedShaders shaders{};
    return loadShaders(ShaderSet::DebugUi, pArena, &shaders) &&
           debugUiCreate(pApp->pDevice, &shaders.stages[0], &shaders.stages[1], SwapchainFormat, &pApp->debugUi);
}

static bool loadShaders(ShaderSet shaderSet, ShaderArena *pArena, LoadedShaders *pOutShaders)
{
    const ShaderSetInfo &info = ShaderSetLut[static_cast<u32>(shaderSet)];
    for (u32 i = 0u; i < info.fileCount; i += 1u)
    {
        if (!loadShaderStage(info.pFiles[i], pArena, &pOutShaders->stages[i]))
        {
            return false;
        }
    }
    return true;
}

static MeshPassShaders toMeshPassShaders(const LoadedShaders &shaders)
{
    MeshPassShaders result{};
    result.clusterCull = shaders.stages[0];
    result.visibilityMesh = shaders.stages[1];
    result.visibilityFragment = shaders.stages[2];
    result.visibilityShade = shaders.stages[3];
    return result;
}

static bool loadShaderStage(const char *pFileName, ShaderArena *pArena, GfxShaderStage *pOutStage)
{
    char text[MaxPathBytes];
    for (u32 i = 0u; i < ARRAY_COUNT(ShaderDirs); i += 1u)
    {
        if (!stringConcatBounded(text, MaxPathBytes, ShaderDirs[i], pFileName))
        {
            continue;
        }

        u8 *pBlobBytes = nullptr;
        u64 blobSizeBytes = 0u;
        const PlatformResult result = platformReadEntireFile(text, pArena->pBytes + pArena->usedBytes,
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

    stringConcatBounded(text, MaxPathBytes, "Failed to load shader ", pFileName);
    platformLogError(text);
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
    platformDestroyDirWatch(&pApp->shaderWatch);
#endif
    debugUiDestroy(&pApp->debugUi);
    meshPassDestroy(&pApp->meshPass);
    gfxDestroyPso(pApp->pTrianglePso);
    gfxDestroyDevice(pApp->pDevice);
    platformDestroyWindow(&pApp->window);
}

static void beginFrameStats(FrameStats *pStats)
{
    const u64 nowNs = platformGetTimeNs();
    pStats->frameIntervalNs = nowNs - pStats->lastFrameStartNs;
    pStats->lastFrameStartNs = nowNs;
}

// The GPU must have finished the last frame of the slot.
static void readGpuStats(App *pApp, u32 slotIndex)
{
    FrameStats *pStats = &pApp->stats;
    pStats->counters = meshPassReadCounters(&pApp->meshPass, slotIndex);

    u64 timesNs[FrameTimestampCount];
    if (gfxReadTimestampsNs(pApp->pDevice, slotIndex, FrameTimestampCount, timesNs))
    {
        const bool isFirstFrame = pStats->gpuFrameNs == 0u;
        pStats->gpuFrameNs = timesNs[FrameTimestampCount - 1u];
        for (u32 i = 0u; i < FramePassCount; i += 1u)
        {
            const f64 passTimeNs = static_cast<f64>(timesNs[i + 1u]) - static_cast<f64>(timesNs[i]);
            pStats->smoothedPassTimesNs[i] = isFirstFrame
                ? passTimeNs
                : glm::mix(pStats->smoothedPassTimesNs[i], passTimeNs, GpuTimeSmoothing);
        }
    }
    gfxResetTimestamps(pApp->pDevice, slotIndex);
}

// Runs before the rest of the frame update, so that changed settings and pointer capture apply immediately.
static void updateDebugUi(App *pApp)
{
    const PlatformInputState input = platformGetInputState(&pApp->window);
    if (input.debugUiTogglePressed && pApp->hasDebugUi)
    {
        pApp->debugUi.isVisible = !pApp->debugUi.isVisible;
    }

    DebugUiInput uiInput{};
    uiInput.screenExtent = platformGetNativeWindow(&pApp->window).extent;
    uiInput.pointerPos = input.pointerPos;
    uiInput.scrollDelta = input.scrollDelta;
    uiInput.deltaSeconds = static_cast<f32>(pApp->stats.frameIntervalNs) / static_cast<f32>(NanosPerSecond);
    uiInput.pointerInside = input.pointerInside;
    uiInput.leftButtonDown = input.leftButtonDown;
    uiInput.middleButtonDown = input.middleButtonDown;
    uiInput.rightButtonDown = input.rightButtonDown;
    debugUiBeginFrame(&pApp->debugUi, &uiInput);

    DebugUiPassTime passTimes[FramePassCount];
    const DebugUiStats stats = buildDebugUiStats(*pApp, passTimes);
    DebugUiSettings settings{};
    settings.shadingMode = pApp->shadingMode;
    settings.lodErrorPixels = pApp->lodErrorPixels;
    settings.presentMode = static_cast<u32>(pApp->paceMode);
    settings.isTurntableEnabled = !pApp->camera.isUserControlled;
    debugUiBuild(&pApp->debugUi, &stats, &settings);

    pApp->shadingMode = settings.shadingMode;
    pApp->lodErrorPixels = settings.lodErrorPixels;
    pApp->camera.isUserControlled = !settings.isTurntableEnabled;
    if (settings.isCameraResetRequested)
    {
        pApp->camera = OrbitCamera{};
    }
    if (settings.presentMode != static_cast<u32>(pApp->paceMode))
    {
        setPaceMode(pApp, static_cast<FramePaceMode>(settings.presentMode));
    }
}

// pPassTimes needs room for FramePassCount elements and must outlive the result.
static DebugUiStats buildDebugUiStats(const App &app, DebugUiPassTime *pPassTimes)
{
    DebugUiStats stats{};
    stats.pGpuName = gfxGetDeviceCaps(app.pDevice)->deviceName;
    stats.screenExtent = platformGetNativeWindow(&app.window).extent;
    stats.fps = app.stats.fps;
    stats.frameIntervalNs = app.stats.frameIntervalNs;
    stats.cpuWorkNs = app.stats.cpuWorkNs;
    stats.gpuBudgetNs = TargetFrameNs;
    for (u32 i = 0u; i < FramePassCount; i += 1u)
    {
        pPassTimes[i].pName = FramePassNames[i];
        pPassTimes[i].gpuTimeNs = static_cast<u64>(app.stats.smoothedPassTimesNs[i]);
        stats.gpuFrameNs += pPassTimes[i].gpuTimeNs;
    }
    stats.pPassTimes = pPassTimes;
    stats.passCount = FramePassCount;
    stats.visibleClusterCount = app.stats.counters.clusterCount;
    stats.renderedTriangleCount = app.stats.counters.triangleCount;
    for (u32 i = 0u; i < app.meshPass.meshCount; i += 1u)
    {
        const MeshPassMesh &mesh = app.meshPass.meshes[i];
        stats.totalClusterCount += mesh.meshletCount;
        stats.sourceTriangleCount += mesh.sourceTriangleCount;
        stats.lodLevelCount = glm::max(stats.lodLevelCount, mesh.lodLevelCount);
    }
    stats.ppPresentModeNames = PresentModeNames;
    stats.presentModeCount = ARRAY_COUNT(PresentModeNames);
    return stats;
}

static void updatePaceMode(App *pApp)
{
    if (platformGetInputState(&pApp->window).vsyncTogglePressed)
    {
        const u32 nextIndex = (static_cast<u32>(pApp->paceMode) + 1u) % static_cast<u32>(FramePaceMode::Count);
        setPaceMode(pApp, static_cast<FramePaceMode>(nextIndex));
    }
}

static void setPaceMode(App *pApp, FramePaceMode mode)
{
    if (gfxSetPresentMode(pApp->pDevice, FramePaceLut[static_cast<u32>(mode)].presentMode) == GfxResult::Success)
    {
        pApp->paceMode = mode;
    }
}

static void updateScene(App *pApp)
{
    const u64 nowNs = platformGetTimeNs();
    const f64 deltaSeconds = static_cast<f64>(nowNs - pApp->lastSceneUpdateNs) / static_cast<f64>(NanosPerSecond);
    pApp->lastSceneUpdateNs = nowNs;

    const glm::uvec2 extent = platformGetNativeWindow(&pApp->window).extent;
    if (!pApp->hasMesh || (extent.x == 0u) || (extent.y == 0u))
    {
        return;
    }

    if (!pApp->camera.isUserControlled)
    {
        pApp->turntableAngle = glm::mod(pApp->turntableAngle + (deltaSeconds * TurntableRadiansPerSecond),
                                        glm::two_pi<f64>());
    }

    const glm::vec2 viewExtent = glm::vec2(extent);
    pApp->cameraLens.verticalFov = VerticalFovRadians;
    pApp->cameraLens.viewExtent = viewExtent;
    pApp->cameraLens.fitDistance = layoutMeshes(pApp, viewExtent.x / viewExtent.y);

    const PlatformInputState input = platformGetInputState(&pApp->window);
    OrbitCameraInput cameraInput{};
    cameraInput.pointerPos = input.pointerPos;
    if (!pApp->debugUi.wantsPointer)
    {
        cameraInput.scrollDelta = input.scrollDelta;
        cameraInput.rotateHeld = input.leftButtonDown;
        cameraInput.panHeld = input.rightButtonDown || input.middleButtonDown;
    }
    cameraInput.resetPressed = input.cameraResetPressed;
    orbitCameraUpdate(&pApp->camera, pApp->cameraLens, cameraInput);

    if (input.shadingModePressed)
    {
        pApp->shadingMode = (pApp->shadingMode + 1u) % GpuShadingModeCount;
    }
}

// Lines the meshes up side by side, each turned around its vertical axis. Returns the distance that fits them all.
static f32 layoutMeshes(App *pApp, f32 aspect)
{
    const f32 angle = static_cast<f32>(pApp->turntableAngle);
    const f32 sinAngle = glm::sin(angle);
    const f32 cosAngle = glm::cos(angle);
    const glm::mat3 rotation(glm::vec3(cosAngle, 0.0f, -sinAngle),
                             glm::vec3(0.0f, 1.0f, 0.0f),
                             glm::vec3(sinAngle, 0.0f, cosAngle));

    const MeshPass &meshPass = pApp->meshPass;
    f32 totalWidth = 0.0f;
    for (u32 i = 0u; i < meshPass.meshCount; i += 1u)
    {
        totalWidth += meshPass.meshes[i].boundsRadius * 2.0f;
    }

    // Each bounding sphere must fit inside the horizontal and vertical field of view.
    const f32 halfFovY = VerticalFovRadians * 0.5f;
    const f32 halfFovX = glm::atan(glm::tan(halfFovY) * aspect);
    f32 leftEdge = totalWidth * -0.5f;
    f32 fitDistance = 0.0f;
    for (u32 i = 0u; i < meshPass.meshCount; i += 1u)
    {
        const MeshPassMesh &mesh = meshPass.meshes[i];
        const f32 centerX = leftEdge + mesh.boundsRadius;
        leftEdge += mesh.boundsRadius * 2.0f;
        const f32 distanceX = (mesh.boundsRadius / glm::sin(halfFovX)) + (glm::abs(centerX) / glm::tan(halfFovX));
        const f32 distanceY = mesh.boundsRadius / glm::sin(halfFovY);
        fitDistance = glm::max(fitDistance, glm::max(distanceX, distanceY));

        MeshPassInstance *pInstance = &pApp->meshInstances[i];
        pInstance->position = glm::dvec3(glm::vec3(centerX, 0.0f, 0.0f) - (rotation * mesh.boundsCenter));
        pInstance->rotation = rotation;
        pInstance->meshIndex = i;
    }
    return fitDistance;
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
        readGpuStats(pApp, slotIndex);
    }

    gfxResetCommandPool(pApp->pCommandPools[slotIndex]);
    GfxCommandBuffer *pCommands = gfxBeginCommands(pApp->pCommandPools[slotIndex]);
    if (pCommands == nullptr)
    {
        return GfxResult::DriverError;
    }

    // Frames share render targets and GPU-written buffers. Placed before the acquire so that only the swapchain image
    // itself has to wait for the presentation engine.
    gfxBarrier(pCommands, GfxStageAll, GfxStageAll);

    const PlatformNativeWindow nativeWindow = platformGetNativeWindow(&pApp->window);
    const GfxSwapchainFrame frame = gfxAcquire(pCommands, &nativeWindow);
    if (frame.pRenderView == nullptr)
    {
        gfxEndCommands(pCommands);
        return frame.result;
    }

    if (pApp->hasMesh && !resizeMeshPass(pApp, pCommands, frame.extent))
    {
        gfxEndCommands(pCommands);
        return GfxResult::OutOfMemory;
    }

    const u64 cpuWorkStartNs = platformGetTimeNs();
    gfxWriteTimestamp(pCommands, slotIndex, static_cast<u32>(FrameTimestamp::Begin));

    if (pApp->hasMesh)
    {
        renderMeshes(pApp, pCommands, slotIndex, frame.pRenderView);
    }
    else
    {
        // Passes that do not run take no time.
        for (u32 i = 0u; i < MeshPassTimestampCount; i += 1u)
        {
            gfxWriteTimestamp(pCommands, slotIndex, static_cast<u32>(FrameTimestamp::ClusterCull) + i);
        }
    }
    gfxWriteTimestamp(pCommands, slotIndex, static_cast<u32>(FrameTimestamp::Blit));

    GfxColorAttachment colorAttachment{};
    colorAttachment.pRenderView = frame.pRenderView;
    colorAttachment.load = pApp->hasMesh ? GfxLoadOp::Load : GfxLoadOp::Clear;
    colorAttachment.store = GfxStoreOp::Store;
    colorAttachment.clear = glm::vec4(0.06f, 0.08f, 0.12f, 1.0f);

    GfxRenderingDesc renderingDesc{};
    renderingDesc.pColors = &colorAttachment;
    renderingDesc.colorCount = 1u;

    gfxBeginRendering(pCommands, &renderingDesc);
    if (!pApp->hasMesh)
    {
        gfxBindPso(pCommands, pApp->pTrianglePso);
        gfxDraw(pCommands, 0u, 3u, 1u, 0u, 0u);
    }
#if defined(LUCID_DEBUG)
    drawDebugOverlay(pApp, pCommands, slotIndex, frame.extent);
#endif
    gfxBeginLabel(pCommands, "debugUi");
    debugUiDraw(&pApp->debugUi, pCommands, slotIndex);
    gfxEndLabel(pCommands);
    gfxEndRendering(pCommands);
    gfxWriteTimestamp(pCommands, slotIndex, static_cast<u32>(FrameTimestamp::DebugUi));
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

    pApp->stats.cpuWorkNs = platformGetTimeNs() - cpuWorkStartNs;
    return GfxResult::Success;
}

static bool resizeMeshPass(App *pApp, GfxCommandBuffer *pCommands, glm::uvec2 extent)
{
    if (pApp->meshPass.targetExtent == extent)
    {
        return true;
    }

    waitForSubmittedFrames(pApp);
    return meshPassResize(&pApp->meshPass, pCommands, extent);
}

static void waitForSubmittedFrames(const App *pApp)
{
    GfxTimelinePoint lastFrame{};
    lastFrame.pSemaphore = pApp->pFrameTimeline;
    lastFrame.value = pApp->submittedFrameCount;
    gfxWaitTimeline(lastFrame);
}

static void renderMeshes(App *pApp, GfxCommandBuffer *pCommands, u32 slotIndex, const GfxRenderView *pBackbuffer)
{
    const OrbitCameraView view = orbitCameraGetView(pApp->camera, pApp->cameraLens);

    MeshPassDrawDesc drawDesc{};
    drawDesc.cameraPosition = view.position;
    drawDesc.relativeToClip = view.relativeToClip;
    drawDesc.pInstances = pApp->meshInstances;
    drawDesc.instanceCount = pApp->meshPass.meshCount;
    drawDesc.frameSlot = slotIndex;
    drawDesc.shadingMode = pApp->shadingMode;
    drawDesc.lodErrorPixels = pApp->lodErrorPixels;
    drawDesc.firstTimestamp = static_cast<u32>(FrameTimestamp::ClusterCull);

    const GfxRenderView *pColor = meshPassRender(&pApp->meshPass, pCommands, &drawDesc);
    gfxBeginLabel(pCommands, "blitToBackbuffer");
    gfxBlit(pCommands, pColor, pBackbuffer);
    gfxEndLabel(pCommands);
    gfxBarrier(pCommands, GfxStageBlit, GfxStageRaster);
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

#if defined(LUCID_DEBUG)
static bool createDebugOverlay(App *pApp, ShaderArena *pArena)
{
    LoadedShaders shaders{};
    return loadShaders(ShaderSet::DebugText, pArena, &shaders) &&
           debugOverlayCreate(pApp->pDevice, &shaders.stages[0], &shaders.stages[1], SwapchainFormat,
                              &pApp->debugOverlay);
}

static void updateShaderReload(App *pApp)
{
    ShaderReloadState *pReload = &pApp->shaderReload;
    char fileName[MaxPathBytes];
    while (platformNextChangedFile(&pApp->shaderWatch, fileName, MaxPathBytes))
    {
        for (u32 i = 0u; i < ARRAY_COUNT(ShaderSetLut); i += 1u)
        {
            if (isShaderFileOf(ShaderSetLut[i], fileName))
            {
                pReload->isStale[i] = true;
                pReload->lastChangeNs = platformGetTimeNs();
            }
        }
    }

    bool isAnyStale = false;
    for (u32 i = 0u; i < ARRAY_COUNT(pReload->isStale); i += 1u)
    {
        isAnyStale = isAnyStale || pReload->isStale[i];
    }
    if (!isAnyStale || ((platformGetTimeNs() - pReload->lastChangeNs) < ShaderReloadDelayNs))
    {
        return;
    }

    // In-flight frames may still use the shaders that are about to be destroyed.
    waitForSubmittedFrames(pApp);

    ShaderArena arena{};
    const bool hasArena = createShaderArena(&arena);
    for (u32 i = 0u; i < ARRAY_COUNT(pReload->isStale); i += 1u)
    {
        if (hasArena && pReload->isStale[i])
        {
            reloadShaderSet(pApp, static_cast<ShaderSet>(i), &arena);
        }
        pReload->isStale[i] = false;
    }
    platformMemoryFree(arena.pBytes, arena.capacityBytes);
}

static bool isShaderFileOf(const ShaderSetInfo &shaderSet, const char *pFileName)
{
    bool isMatch = pFileName[0] == '\0';
    for (u32 i = 0u; i < shaderSet.fileCount; i += 1u)
    {
        isMatch = isMatch || stringEquals(pFileName, shaderSet.pFiles[i]);
    }
    return isMatch;
}

static void reloadShaderSet(App *pApp, ShaderSet shaderSet, ShaderArena *pArena)
{
    bool isReloaded = false;
    switch (shaderSet)
    {
        case ShaderSet::Triangle:
            isReloaded = reloadTrianglePso(pApp, pArena);
            break;
        case ShaderSet::MeshPass:
            if (!pApp->hasMesh)
            {
                return;
            }
            isReloaded = reloadMeshPass(pApp, pArena);
            break;
        case ShaderSet::DebugText:
            isReloaded = reloadDebugOverlay(pApp, pArena);
            break;
        case ShaderSet::DebugUi:
            isReloaded = reloadDebugUi(pApp, pArena);
            break;
        case ShaderSet::Count:
            return;
    }

    char message[128];
    const char *pShaderName = ShaderSetLut[static_cast<u32>(shaderSet)].pName;
    if (isReloaded)
    {
        stringConcatBounded(message, sizeof(message), "Reloaded shader ", pShaderName);
        platformLogInfo(message);
    }
    else
    {
        stringConcatBounded(message, sizeof(message), "Keeping the previous version of shader ", pShaderName);
        platformLogError(message);
    }
}

static bool reloadTrianglePso(App *pApp, ShaderArena *pArena)
{
    GfxPso *pNewPso = createTrianglePso(pApp->pDevice, pArena);
    if (pNewPso == nullptr)
    {
        return false;
    }

    gfxDestroyPso(pApp->pTrianglePso);
    pApp->pTrianglePso = pNewPso;
    return true;
}

static bool reloadMeshPass(App *pApp, ShaderArena *pArena)
{
    LoadedShaders shaders{};
    if (!loadShaders(ShaderSet::MeshPass, pArena, &shaders))
    {
        return false;
    }

    const MeshPassShaders meshPassShaders = toMeshPassShaders(shaders);
    return meshPassSetShaders(&pApp->meshPass, &meshPassShaders);
}

static bool reloadDebugOverlay(App *pApp, ShaderArena *pArena)
{
    if (!pApp->hasDebugOverlay)
    {
        pApp->hasDebugOverlay = createDebugOverlay(pApp, pArena);
        return pApp->hasDebugOverlay;
    }

    LoadedShaders shaders{};
    return loadShaders(ShaderSet::DebugText, pArena, &shaders) &&
           debugOverlaySetShaders(&pApp->debugOverlay, &shaders.stages[0], &shaders.stages[1], SwapchainFormat);
}

static bool reloadDebugUi(App *pApp, ShaderArena *pArena)
{
    if (!pApp->hasDebugUi)
    {
        pApp->hasDebugUi = createDebugUi(pApp, pArena);
        return pApp->hasDebugUi;
    }

    LoadedShaders shaders{};
    return loadShaders(ShaderSet::DebugUi, pArena, &shaders) &&
           debugUiSetShaders(&pApp->debugUi, &shaders.stages[0], &shaders.stages[1], SwapchainFormat);
}

static void updateDebugOverlay(App *pApp)
{
    if (platformGetInputState(&pApp->window).debugTextTogglePressed)
    {
        pApp->isDebugOverlayVisible = !pApp->isDebugOverlayVisible;
    }
}

static void drawDebugOverlay(App *pApp, GfxCommandBuffer *pCommands, u32 slotIndex, glm::uvec2 extent)
{
    if (!pApp->hasDebugOverlay || !pApp->isDebugOverlayVisible)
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
    metrics.visibleClusterCount = pApp->stats.counters.clusterCount;
    for (u32 i = 0u; i < pApp->meshPass.meshCount; i += 1u)
    {
        metrics.totalClusterCount += pApp->meshPass.meshes[i].meshletCount;
    }
    metrics.extent = extent;
    metrics.swapchainImageCount = gfxGetSwapchainImageCount(pApp->pDevice);
    metrics.pPresentMode = FramePaceLut[static_cast<u32>(pApp->paceMode)].pLabel;

    debugOverlayBeginFrame(&pApp->debugOverlay, slotIndex, extent);
    debugOverlayAddMetrics(&pApp->debugOverlay, &metrics);
    gfxBeginLabel(pCommands, "debugText");
    debugOverlayDraw(&pApp->debugOverlay, pCommands);
    gfxEndLabel(pCommands);
}
#endif

int main(int argc, char **ppArgv)
{
    MeshList meshList{ DefaultMeshPaths, ARRAY_COUNT(DefaultMeshPaths) };
    if (argc > 1)
    {
        meshList.ppPaths = ppArgv + 1;
        meshList.count = static_cast<u32>(argc - 1);
    }

    App app{};
    if (!createApp(&app, meshList))
    {
        destroyApp(&app);
        return 1;
    }

    GfxResult result = GfxResult::Success;
    while (platformPumpEvents(&app.window))
    {
        beginFrameStats(&app.stats);
#if defined(LUCID_DEBUG)
        updateShaderReload(&app);
        updateDebugOverlay(&app);
#endif
        updateDebugUi(&app);
        updatePaceMode(&app);
        updateScene(&app);

        bool wasPresented = false;
        result = renderFrame(&app, &wasPresented);
        if (result != GfxResult::Success)
        {
            platformLogError("Fatal gfx error; shutting down.");
            break;
        }

        paceFrame(&app, wasPresented);
        endFrameStats(&app.stats, wasPresented);
    }

    destroyApp(&app);
    return (result == GfxResult::Success) ? 0 : 1;
}
