#include "runtime/src/debugUi.h"
#include "runtime/src/platform.h"
#include "runtime/src/uiWidgets.h"
#include "shared/gpuAbi.h"

#include <glm/common.hpp>
#include <glm/exponential.hpp>
#include <glm/gtc/color_space.hpp>
#include <glm/integer.hpp>
#include <glm/vec3.hpp>
#include <imgui.h>
#include <imgui_internal.h>
#include <interFont.h>


static constexpr u64 HeapSizeBytes = 64ull * 1024ull * 1024ull; // Only touched pages use memory.
static constexpr u64 HeapMinBlockBytes = 32ull;
static constexpr u64 HeapHeaderBytes = 16ull;
static constexpr u32 MaxDraws = 512u;
static constexpr u32 MaxVertices = 1u << 16u;
static constexpr u32 MaxIndices = 1u << 18u;
static constexpr f32 FontSize = 15.0f; // Line height; the letters of Inter are about 18% smaller.
static constexpr f32 DigitAdvance = 0.534f * FontSize; // Widest digit of Inter.
static constexpr ImWchar DigitRange[] = { '0', '9', 0 };
static constexpr f32 MinSidebarWidth = 240.0f;
static constexpr f32 MaxSidebarWidth = 640.0f;
static constexpr f32 MaxSidebarShare = 0.5f; // Of the screen width.
static constexpr f32 SidebarHandleWidth = 6.0f;
static constexpr f32 FrameGraphHeight = 40.0f; // Without the line of text above the curve.
static constexpr f32 PassGraphHeight = 22.0f;
static constexpr f32 ScaleReferenceHeight = 1080.0f;
static constexpr f32 ScaleStep = 0.25f;
static constexpr f32 ScrollUnitsPerNotch = 15.0f;
static constexpr f32 MaxLodErrorPixels = 32.0f;
static constexpr f32 MinSunPercent = 0.01f;
static constexpr f32 MaxExposureStops = 4.0f;
static constexpr f64 NanosPerMilli = 1000000.0;
static constexpr f32 MinOcclusionRadius = 0.1f;
static constexpr f32 MaxOcclusionRadius = 10.0f;

static constexpr const char *AntiAliasingNames[] = { "None", "MSAA" };
static_assert(ARRAY_COUNT(AntiAliasingNames) == static_cast<u32>(AntiAliasingMode::Count), "Missing mode name.");

static constexpr const char *SampleCountNames[] = { "2x", "4x", "8x" };

static constexpr const char *OcclusionQualityNames[] = { "8 Samples", "16 Samples" };
static_assert(ARRAY_COUNT(OcclusionQualityNames) == static_cast<u32>(AmbientOcclusionQuality::Count),
              "Missing quality name.");

static constexpr const char *ShadingModeNames[] = { "Lit", "Meshlet ID", "Triangle ID", "Normal", "LOD Level",
                                                    "Material ID", "Depth Pyramid", "Base Color", "Light Count",
                                                    "Ambient Occlusion", "Surface Count", "Sun: Shadow",
                                                    "Sun: Planes", "Sun: Texel Size", "Lamp: Shadow",
                                                    "Lamp: Texel Size" };
static_assert(ARRAY_COUNT(ShadingModeNames) == GpuShadingModeCount, "Every shading mode needs a name.");

struct ControlInfo
{
    const char *pInput;
    const char *pAction;
};

static constexpr ControlInfo Controls[] =
{
    { "W A S D", "Move" }, { "Drag", "Orbit, or turn while moving" }, { "Right-drag", "Pan" }, { "Scroll", "Zoom" },
    { "R", "Reset the camera" }, { "M", "Next shading mode" }, { "P", "Shadow probe" }, { "V", "Next present mode" },
    { "F2", "Debug UI" }, { "Esc", "Quit" }
};

static_assert(DebugUiMaxTextures < ShadowUiFirstMapViewId, "Texture ids must not overlap.");
static_assert(sizeof(ImDrawVert) == sizeof(GpuDebugUiVertex), "GpuDebugUiVertex must match ImDrawVert.");
static_assert(offsetof(ImDrawVert, uv) == offsetof(GpuDebugUiVertex, texCoordU), "ImDrawVert layout mismatch.");
static_assert(offsetof(ImDrawVert, col) == offsetof(GpuDebugUiVertex, colorRgba), "ImDrawVert layout mismatch.");
static_assert(sizeof(ImDrawIdx) == sizeof(u32), "The shader reads 32-bit indices.");

struct ThemeColor
{
    ImGuiCol slot;
    u32 color;
};

static constexpr ThemeColor ThemeColors[] =
{
    { ImGuiCol_Text, UiTextColor },
    { ImGuiCol_TextDisabled, UiDimTextColor },
    { ImGuiCol_WindowBg, UiWindowColor },
    { ImGuiCol_ChildBg, UiPanelColor },
    { ImGuiCol_PopupBg, IM_COL32(0x12, 0x12, 0x12, 0xFF) },
    { ImGuiCol_Border, IM_COL32(0x0A, 0x0A, 0x0A, 0xFF) },
    { ImGuiCol_TitleBg, IM_COL32(0x12, 0x12, 0x12, 0xFF) },
    { ImGuiCol_TitleBgActive, IM_COL32(0x12, 0x12, 0x12, 0xFF) },
    { ImGuiCol_TitleBgCollapsed, IM_COL32(0x12, 0x12, 0x12, 0xFF) },
    { ImGuiCol_ResizeGrip, UiFieldColor },
    { ImGuiCol_ResizeGripHovered, UiAccentHoveredColor },
    { ImGuiCol_ResizeGripActive, UiAccentColor },
    { ImGuiCol_TableHeaderBg, UiPanelColor },
    { ImGuiCol_TableRowBgAlt, IM_COL32(0xFF, 0xFF, 0xFF, 0x08) },
    { ImGuiCol_FrameBg, UiFieldColor },
    { ImGuiCol_FrameBgHovered, UiFieldHoveredColor },
    { ImGuiCol_FrameBgActive, UiFieldHoveredColor },
    { ImGuiCol_CheckMark, IM_COL32(0xFF, 0xFF, 0xFF, 0xFF) },
    { ImGuiCol_CheckboxSelectedBg, UiAccentColor },
    { ImGuiCol_SliderGrab, UiAccentColor },
    { ImGuiCol_SliderGrabActive, UiAccentHoveredColor },
    { ImGuiCol_Button, UiFieldColor },
    { ImGuiCol_ButtonHovered, UiFieldHoveredColor },
    { ImGuiCol_ButtonActive, UiAccentColor },
    { ImGuiCol_Header, UiAccentColor },
    { ImGuiCol_HeaderHovered, UiAccentHoveredColor },
    { ImGuiCol_HeaderActive, UiAccentColor },
    { ImGuiCol_Tab, UiWindowColor },
    { ImGuiCol_TabHovered, UiFieldHoveredColor },
    { ImGuiCol_TabSelected, UiPanelColor },
    { ImGuiCol_TabSelectedOverline, UiAccentColor },
    { ImGuiCol_TabDimmed, UiWindowColor },
    { ImGuiCol_TabDimmedSelected, UiPanelColor },
    { ImGuiCol_TabDimmedSelectedOverline, UiAccentColor },
    { ImGuiCol_ScrollbarBg, IM_COL32(0x00, 0x00, 0x00, 0x00) },
    { ImGuiCol_ScrollbarGrab, UiFieldColor },
    { ImGuiCol_ScrollbarGrabHovered, UiFieldHoveredColor },
    { ImGuiCol_ScrollbarGrabActive, UiFieldHoveredColor }
};

struct DebugUiFreeBlock
{
    DebugUiFreeBlock *pNext;
};

struct FrameGeometry
{
    GpuDebugUiParams params[MaxDraws];
    ImDrawVert vertices[MaxVertices];
    u32 indices[MaxIndices];
};

struct SidebarTab
{
    const char *pName;
    void (*pBuild)(DebugUi *pUi, const DebugUiStats &stats, DebugUiSettings *pSettings);
};

static GfxPso *createUiPso(GfxDevice *pDevice, const GfxShaderStage &vertexShader,
                           const GfxShaderStage &fragmentShader, GfxFormat colorFormat);
static void *allocateBlock(usize sizeBytes, void *pUserData);
static void freeBlock(void *pBlock, void *pUserData);
static void addFonts();
static void applyScale(DebugUi *pUi, glm::uvec2 screenExtent);
static void applyTheme(ImGuiStyle *pStyle);
static void resizeSidebar(DebugUi *pUi, glm::vec2 screenExtent);
static void buildTabs(DebugUi *pUi, const DebugUiStats &stats, DebugUiSettings *pSettings);
static void buildRendererTab(DebugUi *pUi, const DebugUiStats &stats, DebugUiSettings *pSettings);
static void buildProfilerTab(DebugUi *pUi, const DebugUiStats &stats, DebugUiSettings *pSettings);
static void buildShadowsTab(DebugUi *pUi, const DebugUiStats &stats, DebugUiSettings *pSettings);
static void buildOcclusionTab(DebugUi *pUi, const DebugUiStats &stats, DebugUiSettings *pSettings);
static void buildAntiAliasingTab(DebugUi *pUi, const DebugUiStats &stats, DebugUiSettings *pSettings);
static void buildMsaaSettings(AntiAliasingSettings *pSettings);
static void buildSummary(const DebugUi &ui, const DebugUiStats &stats);
static void buildSummaryCell(const char *pLabel, const char *pValue);
static void recordHistory(const DebugUiStats &stats, DebugUiHistory *pHistory);
static f64 averageOf(const DebugUiHistory &history, const f32 *pTimesMs);
static void buildFrameGraphs(const DebugUi &ui, const DebugUiStats &stats);
static void buildPassGraphs(const DebugUi &ui, const DebugUiStats &stats);
static void buildGraph(const DebugUi &ui, const char *pName, const f32 *pTimesMs, f32 height, f32 budgetMs);
static void buildGeometry(const DebugUiStats &stats, DebugUiSettings *pSettings);
static void buildCulling(const DebugUiStats &stats, DebugUiSettings *pSettings);
static void buildLighting(const DebugUiStats &stats, DebugUiSettings *pSettings);
static void buildLodErrorSlider(f32 *pErrorPixels);
static void buildLodLegend(u32 lodLevelCount);
static void buildView(const DebugUiStats &stats, DebugUiSettings *pSettings);
static void buildControls();
static void updateTexture(DebugUi *pUi, ImTextureData *pTextureData);
static void createTexture(DebugUi *pUi, ImTextureData *pTextureData);
static void copyTexels(const ImTextureData &textureData, const ImTextureRect &rect, DebugUiTexture *pTexture);
static void drawLists(const DebugUi &ui, const ImDrawData &drawData, GfxCommandBuffer *pCommands, u32 frameSlot);
static bool setScissor(GfxCommandBuffer *pCommands, const ImVec4 &clipRect, glm::vec2 screenExtent);
static f64 toMillis(u64 timeNs);
static FrameGeometry *asFrameGeometry(u8 *pBytes);
static DebugUiFreeBlock *asFreeBlock(u8 *pBytes);
static u32 *asUint(u8 *pBytes);

static constexpr const char *ShadowsTabName = "Shadows";
static constexpr SidebarTab SidebarTabs[] =
{
    { "Renderer", buildRendererTab },
    { ShadowsTabName, buildShadowsTab },
    { "AO", buildOcclusionTab },
    { "AA", buildAntiAliasingTab },
    { "Profiler", buildProfilerTab }
};

bool debugUiCreate(GfxDevice *pDevice, Arena *pArena, const GfxShaderStage *pVertexShader,
                   const GfxShaderStage *pFragmentShader, GfxFormat colorFormat, DebugUi *pOutUi)
{
    if ((pDevice == nullptr) || (pVertexShader == nullptr) || (pFragmentShader == nullptr) || (pOutUi == nullptr))
    {
        return false;
    }

    pOutUi->pDevice = pDevice;
    pOutUi->pPso = createUiPso(pDevice, *pVertexShader, *pFragmentShader, colorFormat);
    if (pOutUi->heap.pBytes == nullptr)
    {
        pOutUi->heap.pBytes = static_cast<u8*>(arenaAlloc(pArena, HeapSizeBytes, HeapHeaderBytes));
    }
    bool ok = (pOutUi->pPso != nullptr) && (pOutUi->heap.pBytes != nullptr);
    for (u32 i = 0u; i < DebugUiFrameSlots; i += 1u)
    {
        pOutUi->frameHeaps[i] = gfxCreateGpuHeap(pDevice, sizeof(FrameGeometry), GfxMemoryType::CpuVisible);
        ok = ok && (pOutUi->frameHeaps[i].pCpu != nullptr);
    }
    if (!ok)
    {
        debugUiDestroy(pOutUi);
        return false;
    }

    ImGui::SetAllocatorFunctions(allocateBlock, freeBlock, &pOutUi->heap);
    pOutUi->pContext = ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.BackendRendererName = "lucidGfx";
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    addFonts();
    return true;
}

// Inter's digits have different widths, which makes changing numbers jitter. They come from a second copy of the font
// that centers them in cells of equal width.
static void addFonts()
{
    ImFontAtlas *pFonts = ImGui::GetIO().Fonts;

    ImFontConfig textConfig{};
    textConfig.GlyphExcludeRanges = DigitRange;
    pFonts->AddFontFromMemoryCompressedTTF(InterFont_compressed_data, static_cast<i32>(InterFont_compressed_size),
                                           FontSize, &textConfig);

    ImFontConfig digitConfig{};
    digitConfig.MergeMode = true;
    digitConfig.GlyphMinAdvanceX = DigitAdvance;
    pFonts->AddFontFromMemoryCompressedTTF(InterFont_compressed_data, static_cast<i32>(InterFont_compressed_size),
                                           FontSize, &digitConfig);
}

static GfxPso *createUiPso(GfxDevice *pDevice, const GfxShaderStage &vertexShader,
                           const GfxShaderStage &fragmentShader, GfxFormat colorFormat)
{
    GfxColorTargetDesc colorTarget{};
    colorTarget.format = colorFormat;
    colorTarget.writeMask = 0x0Fu;
    colorTarget.alphaBlend = true;

    GfxGraphicsPsoDesc psoDesc{};
    psoDesc.vertex = vertexShader;
    psoDesc.fragment = fragmentShader;
    psoDesc.pColorTargets = &colorTarget;
    psoDesc.colorTargetCount = 1u;
    psoDesc.depthMode = GfxDepthMode::Disabled;
    psoDesc.cullMode = GfxCullMode::None;
    return gfxCreateGraphicsPso(pDevice, &psoDesc);
}

// The size class is stored in front of the returned block.
static void *allocateBlock(usize sizeBytes, void *pUserData)
{
    DebugUiHeap *pHeap = static_cast<DebugUiHeap*>(pUserData);
    u32 sizeClass = 0u;
    while ((sizeClass < DebugUiHeapSizeClassCount) &&
           ((HeapMinBlockBytes << sizeClass) < (static_cast<u64>(sizeBytes) + HeapHeaderBytes)))
    {
        sizeClass += 1u;
    }

    if ((sizeClass < DebugUiHeapSizeClassCount) && (pHeap->pFreeBlocks[sizeClass] != nullptr))
    {
        DebugUiFreeBlock *pFreeBlock = pHeap->pFreeBlocks[sizeClass];
        pHeap->pFreeBlocks[sizeClass] = pFreeBlock->pNext;
        return pFreeBlock;
    }

    const u64 blockSizeBytes = HeapMinBlockBytes << sizeClass;
    if ((sizeClass >= DebugUiHeapSizeClassCount) || (blockSizeBytes > (HeapSizeBytes - pHeap->usedBytes)))
    {
        platformLogError("The debug UI is out of memory.");
        return nullptr;
    }

    u8 *pBlockBytes = pHeap->pBytes + pHeap->usedBytes;
    pHeap->usedBytes += blockSizeBytes;
    *asUint(pBlockBytes) = sizeClass;
    return pBlockBytes + HeapHeaderBytes;
}

static void freeBlock(void *pBlock, void *pUserData)
{
    if (pBlock == nullptr)
    {
        return;
    }

    DebugUiHeap *pHeap = static_cast<DebugUiHeap*>(pUserData);
    u8 *pPayload = static_cast<u8*>(pBlock);
    const u32 sizeClass = *asUint(pPayload - HeapHeaderBytes);
    DebugUiFreeBlock *pFreeBlock = asFreeBlock(pPayload);
    pFreeBlock->pNext = pHeap->pFreeBlocks[sizeClass];
    pHeap->pFreeBlocks[sizeClass] = pFreeBlock;
}

bool debugUiSetShaders(DebugUi *pUi, const GfxShaderStage *pVertexShader, const GfxShaderStage *pFragmentShader,
                       GfxFormat colorFormat)
{
    if ((pUi == nullptr) || (pVertexShader == nullptr) || (pFragmentShader == nullptr))
    {
        return false;
    }

    GfxPso *pNewPso = createUiPso(pUi->pDevice, *pVertexShader, *pFragmentShader, colorFormat);
    if (pNewPso == nullptr)
    {
        return false;
    }

    gfxDestroyPso(pUi->pPso);
    pUi->pPso = pNewPso;
    return true;
}

void debugUiDestroy(DebugUi *pUi)
{
    if (pUi == nullptr)
    {
        return;
    }

    if (pUi->pContext != nullptr)
    {
        // ImGui insists that the renderer lets go of its textures first.
        for (ImTextureData *pTextureData : ImGui::GetPlatformIO().Textures)
        {
            pTextureData->SetTexID(ImTextureID_Invalid);
            pTextureData->SetStatus(ImTextureStatus_Destroyed);
        }
        ImGui::DestroyContext(pUi->pContext);
        pUi->pContext = nullptr;
    }

    for (u32 i = 0u; i < DebugUiMaxTextures; i += 1u)
    {
        gfxDestroyGpuHeap(&pUi->textures[i].texels);
    }
    for (u32 i = 0u; i < DebugUiFrameSlots; i += 1u)
    {
        gfxDestroyGpuHeap(&pUi->frameHeaps[i]);
    }
    gfxDestroyPso(pUi->pPso);
    pUi->pPso = nullptr;

    // The arena cannot take the block back, so it is kept for the next attempt to create the UI.
    u8 *pHeapBytes = pUi->heap.pBytes;
    pUi->heap = DebugUiHeap{};
    pUi->heap.pBytes = pHeapBytes;
    pUi->pDevice = nullptr;
}

void debugUiBeginFrame(DebugUi *pUi, const DebugUiInput *pInput)
{
    if ((pUi == nullptr) || (pInput == nullptr) || (pUi->pContext == nullptr))
    {
        return;
    }

    if (!pUi->isVisible || (pInput->screenExtent.x == 0u) || (pInput->screenExtent.y == 0u))
    {
        pUi->wantsPointer = false;
        return;
    }

    applyScale(pUi, pInput->screenExtent);
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2(static_cast<f32>(pInput->screenExtent.x), static_cast<f32>(pInput->screenExtent.y));
    io.DeltaTime = glm::max(pInput->deltaSeconds, 0.000001f);
    if (pInput->pointerInside)
    {
        io.AddMousePosEvent(pInput->pointerPos.x, pInput->pointerPos.y);
    }
    else
    {
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    }
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, pInput->leftButtonDown);
    io.AddMouseButtonEvent(ImGuiMouseButton_Right, pInput->rightButtonDown);
    io.AddMouseButtonEvent(ImGuiMouseButton_Middle, pInput->middleButtonDown);
    if (pInput->scrollDelta != 0.0f)
    {
        io.AddMouseWheelEvent(0.0f, -pInput->scrollDelta / ScrollUnitsPerNotch);
    }

    ImGui::NewFrame();
    pUi->wantsPointer = io.WantCaptureMouse;
}

// Keeps the UI readable at high resolutions.
static void applyScale(DebugUi *pUi, glm::uvec2 screenExtent)
{
    const f32 idealScale = static_cast<f32>(screenExtent.y) / ScaleReferenceHeight;
    const f32 scale = glm::max(glm::round(idealScale / ScaleStep) * ScaleStep, 1.0f);
    if (scale == pUi->scale)
    {
        return;
    }

    pUi->scale = scale;
    ImGuiStyle style{};
    applyTheme(&style);
    style.ScaleAllSizes(scale);
    style.FontSizeBase = FontSize;
    style.FontScaleDpi = scale;
    ImGui::GetStyle() = style;
}

static void applyTheme(ImGuiStyle *pStyle)
{
    ImGui::StyleColorsDark(pStyle);
    for (u32 i = 0u; i < ARRAY_COUNT(ThemeColors); i += 1u)
    {
        pStyle->Colors[ThemeColors[i].slot] = ImGui::ColorConvertU32ToFloat4(ThemeColors[i].color);
    }

    pStyle->WindowPadding = ImVec2(6.0f, 5.0f);
    pStyle->FramePadding = ImVec2(6.0f, 2.0f);
    pStyle->ItemSpacing = ImVec2(6.0f, 3.0f);
    pStyle->ItemInnerSpacing = ImVec2(5.0f, 3.0f);
    pStyle->WindowRounding = 6.0f;
    pStyle->ChildRounding = 4.0f;
    pStyle->PopupRounding = 4.0f;
    pStyle->FrameRounding = 3.0f;
    pStyle->SelectableRounding = 3.0f;
    pStyle->WindowBorderSize = 1.0f;
    pStyle->ChildBorderSize = 0.0f;
    pStyle->PopupBorderSize = 1.0f;
    pStyle->ScrollbarSize = 10.0f;
    pStyle->TabRounding = 3.0f;
    pStyle->TabBarOverlineSize = 2.0f;
}

void debugUiBuild(DebugUi *pUi, const DebugUiStats *pStats, DebugUiSettings *pSettings)
{
    if ((pUi == nullptr) || (pStats == nullptr) || (pSettings == nullptr) || (pUi->pContext == nullptr))
    {
        return;
    }

    // Also while hidden, so that opening the UI shows what has just happened.
    recordHistory(*pStats, &pUi->history);
    if (!pUi->isVisible || (pStats->screenExtent.x == 0u) || (pStats->screenExtent.y == 0u))
    {
        return;
    }

    const ShadowUiInput *pShadows = pStats->pShadows;
    if (pShadows != nullptr)
    {
        shadowUiBeginFrame(&pUi->shadows, *pShadows, &pSettings->shadows);
    }

    const glm::vec2 screenExtent = glm::vec2(pStats->screenExtent);
    const f32 width = glm::round(glm::min(pUi->sidebarWidth * pUi->scale, screenExtent.x * MaxSidebarShare));
    ImGui::SetNextWindowPos(ImVec2(screenExtent.x - width, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(width, screenExtent.y));

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    const bool isOpen = ImGui::Begin("Sidebar", nullptr,
                                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                         ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);
    if (isOpen)
    {
        resizeSidebar(pUi, screenExtent);
        buildSummary(*pUi, *pStats);
        buildTabs(pUi, *pStats, pSettings);
    }
    ImGui::End();
    if (pShadows != nullptr)
    {
        shadowUiEndFrame(&pUi->shadows, *pShadows, &pSettings->shadows, &pSettings->shadingMode);
    }
    ImGui::Render();
}

// The left edge is a handle. A new width applies from the next frame on, as this one has already been laid out.
static void resizeSidebar(DebugUi *pUi, glm::vec2 screenExtent)
{
    const ImVec2 contentPos = ImGui::GetCursorPos();
    const f32 handleWidth = SidebarHandleWidth * pUi->scale;
    ImGui::SetCursorPos(ImVec2(0.0f, 0.0f));
    ImGui::InvisibleButton("##resize", ImVec2(handleWidth, screenExtent.y));
    ImGui::SetCursorPos(contentPos);

    const bool isActive = ImGui::IsItemActive();
    const bool isHighlighted = isActive || ImGui::IsItemHovered();
    if (isActive)
    {
        const f32 width = (screenExtent.x - ImGui::GetIO().MousePos.x) + (handleWidth * 0.5f);
        pUi->sidebarWidth = glm::clamp(width / pUi->scale, MinSidebarWidth, MaxSidebarWidth);
    }

    const f32 lineWidth = isHighlighted ? (2.0f * pUi->scale) : pUi->scale;
    const u32 lineColor = isHighlighted ? UiAccentColor : ImGui::GetColorU32(ImGuiCol_Border);
    const ImVec2 windowMin = ImGui::GetWindowPos();
    ImGui::GetWindowDrawList()->AddRectFilled(windowMin, ImVec2(windowMin.x + lineWidth, screenExtent.y), lineColor);
}

static void buildTabs(DebugUi *pUi, const DebugUiStats &stats, DebugUiSettings *pSettings)
{
    if (!ImGui::BeginTabBar("tabs", ImGuiTabBarFlags_Reorderable | ImGuiTabBarFlags_DrawSelectedOverline))
    {
        return;
    }

    for (u32 i = 0u; i < ARRAY_COUNT(SidebarTabs); i += 1u)
    {
        const bool isRequested = pUi->shadows.isTabRequested && (SidebarTabs[i].pName == ShadowsTabName);
        if (!ImGui::BeginTabItem(SidebarTabs[i].pName, nullptr, isRequested ? ImGuiTabItemFlags_SetSelected : 0))
        {
            continue;
        }

        // Only the content scrolls, so the summary and the tabs stay in place.
        ImGui::PushStyleColor(ImGuiCol_ChildBg, UiWindowColor);
        ImGui::BeginChild("content");
        ImGui::PopStyleColor();
        SidebarTabs[i].pBuild(pUi, stats, pSettings);
        ImGui::EndChild();
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
    pUi->shadows.isTabRequested = false;
}

static void buildRendererTab(DebugUi *pUi, const DebugUiStats &stats, DebugUiSettings *pSettings)
{
    buildGeometry(stats, pSettings);
    buildCulling(stats, pSettings);
    buildLighting(stats, pSettings);
    buildView(stats, pSettings);
    buildControls();
}

static void buildProfilerTab(DebugUi *pUi, const DebugUiStats &stats, DebugUiSettings *pSettings)
{
    buildFrameGraphs(*pUi, stats);
    buildPassGraphs(*pUi, stats);
}

static void buildShadowsTab(DebugUi *pUi, const DebugUiStats &stats, DebugUiSettings *pSettings)
{
    if (stats.pShadows == nullptr)
    {
        ImGui::TextDisabled("Only scenes from a .pak have shadows.");
        return;
    }
    shadowUiBuildTab(&pUi->shadows, *stats.pShadows, &pSettings->shadows, &pSettings->shadingMode);
}

static void buildOcclusionTab(DebugUi *pUi, const DebugUiStats &stats, DebugUiSettings *pSettings)
{
    if (stats.totalClusterCount == 0u)
    {
        ImGui::TextDisabled("There is no mesh to occlude.");
        return;
    }
    if (!uiBeginPanel("Ambient Occlusion"))
    {
        uiEndPanel();
        return;
    }

    AmbientOcclusionSettings *pOcclusion = &pSettings->ambientOcclusion;
    uiCheckbox("Occlusion", "Dims the light of the sky where surfaces nearby block it. The sun and lamps have shadows.",
               "Enabled", &pOcclusion->isEnabled);
    bool isShown = pSettings->shadingMode == GpuShadingModeAmbientOcclusion;
    if (uiCheckbox("View", "White sees all of the sky, black none of it.", "Show in Scene", &isShown))
    {
        pSettings->shadingMode = isShown ? GpuShadingModeAmbientOcclusion : GpuShadingModeLit;
    }

    ImGui::BeginDisabled(!pOcclusion->isEnabled);
    u32 quality = static_cast<u32>(pOcclusion->quality);
    uiCombo("Quality", "Per pixel, at half the resolution. Fewer are faster, but miss small details.",
            OcclusionQualityNames, ARRAY_COUNT(OcclusionQualityNames), &quality);
    pOcclusion->quality = static_cast<AmbientOcclusionQuality>(quality);
    uiCheckbox("History", "Blends with earlier frames, which stops the flicker in motion.\n"
               "The image itself has no history.",
               "Enabled##history", &pOcclusion->hasHistory);
    uiSlider("Radius", "Surfaces farther away do not occlude. Close to the camera, the size on screen limits it too.\n"
             "Only for scenes, as single meshes have no common scale.", "%.1f m", MinOcclusionRadius,
             MaxOcclusionRadius, &pOcclusion->radius);
    uiBeginRow("");
    if (ImGui::Button("Reset", ImVec2(-FLT_MIN, 0.0f)))
    {
        *pOcclusion = AmbientOcclusionSettings{};
    }
    ImGui::EndDisabled();
    uiEndPanel();
}

static void buildAntiAliasingTab(DebugUi *pUi, const DebugUiStats &stats, DebugUiSettings *pSettings)
{
    if (stats.totalClusterCount == 0u)
    {
        ImGui::TextDisabled("There is no mesh to smooth.");
        return;
    }
    if (!uiBeginPanel("Anti-Aliasing"))
    {
        uiEndPanel();
        return;
    }

    AntiAliasingSettings *pAntiAliasing = &pSettings->antiAliasing;
    u32 mode = static_cast<u32>(pAntiAliasing->mode);
    uiCombo("Technique", "The Profiler tab shows what each costs.", AntiAliasingNames, ARRAY_COUNT(AntiAliasingNames),
            &mode);
    pAntiAliasing->mode = static_cast<AntiAliasingMode>(mode);
    switch (pAntiAliasing->mode)
    {
        case AntiAliasingMode::Msaa:
            buildMsaaSettings(pAntiAliasing);
            break;
        case AntiAliasingMode::None:
        case AntiAliasingMode::Count:
            break;
    }

    bool isShown = pSettings->shadingMode == GpuShadingModeSurfaceCount;
    if (uiCheckbox("View", "Pixels that are shaded for more than one surface, from green for 2 to red for 4.",
                   "Surface Count", &isShown))
    {
        pSettings->shadingMode = isShown ? GpuShadingModeSurfaceCount : GpuShadingModeLit;
    }

    uiBeginRow("");
    if (ImGui::Button("Reset", ImVec2(-FLT_MIN, 0.0f)))
    {
        *pAntiAliasing = AntiAliasingSettings{};
    }
    uiEndPanel();
}

static void buildMsaaSettings(AntiAliasingSettings *pSettings)
{
    u32 index = static_cast<u32>(glm::findMSB(pSettings->msaaSampleCount)) - 1u;
    uiCombo("Samples", "Of the visibility buffer and the depth, per pixel.", SampleCountNames,
            ARRAY_COUNT(SampleCountNames), &index);
    pSettings->msaaSampleCount = 2u << index;
    uiCheckbox("Shade", "Otherwise, neighbors from the same cluster are shaded once. That is faster, but edges\n"
               "between two sides of a small object may stay jagged.", "Every Triangle", &pSettings->shadesTriangles);
}

static void buildSummary(const DebugUi &ui, const DebugUiStats &stats)
{
    ImGui::PushStyleColor(ImGuiCol_Text, UiDimTextColor);
    ImGui::TextUnformatted(stats.pGpuName);
    ImGui::PopStyleColor();

    char value[32];
    if (ImGui::BeginTable("summary", 3, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoPadOuterX))
    {
        ImFormatString(value, sizeof(value), "%llu", static_cast<unsigned long long>(stats.fps));
        buildSummaryCell("FPS", value);
        uiFormatMillis(value, sizeof(value), averageOf(ui.history, ui.history.gpuMs));
        buildSummaryCell("GPU", value);
        uiFormatMillis(value, sizeof(value), averageOf(ui.history, ui.history.cpuMs));
        buildSummaryCell("CPU", value);
        ImGui::EndTable();
    }
}

static void buildSummaryCell(const char *pLabel, const char *pValue)
{
    ImGui::TableNextColumn();
    ImGui::PushStyleColor(ImGuiCol_Text, UiDimTextColor);
    ImGui::TextUnformatted(pLabel);
    ImGui::PopStyleColor();
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::TextUnformatted(pValue);
}

static void recordHistory(const DebugUiStats &stats, DebugUiHistory *pHistory)
{
    const u32 index = pHistory->nextIndex;
    pHistory->frameMs[index] = static_cast<f32>(toMillis(stats.frameIntervalNs));
    pHistory->cpuMs[index] = static_cast<f32>(toMillis(stats.cpuWorkNs));
    pHistory->gpuMs[index] = static_cast<f32>(toMillis(stats.gpuFrameNs));
    for (u32 i = 0u; i < glm::min(stats.passCount, DebugUiMaxPasses); i += 1u)
    {
        pHistory->passMs[i][index] = static_cast<f32>(toMillis(stats.pPassTimes[i].gpuTimeNs));
    }
    pHistory->nextIndex = (index + 1u) % DebugUiHistoryLength;
    pHistory->count = glm::min(pHistory->count + 1u, DebugUiHistoryLength);
}

static f64 averageOf(const DebugUiHistory &history, const f32 *pTimesMs)
{
    f64 sumMs = 0.0;
    for (u32 i = 0u; i < history.count; i += 1u)
    {
        sumMs += static_cast<f64>(pTimesMs[i]);
    }
    return sumMs / static_cast<f64>(glm::max(history.count, 1u));
}

static void buildFrameGraphs(const DebugUi &ui, const DebugUiStats &stats)
{
    if (uiBeginPanel("Frame"))
    {
        const f32 budgetMs = static_cast<f32>(toMillis(stats.gpuBudgetNs));
        buildGraph(ui, "Frame Time", ui.history.frameMs, FrameGraphHeight, budgetMs);
        ImGui::SetItemTooltip("Time between frames. The red line is the %.2f ms budget.", toMillis(stats.gpuBudgetNs));
        buildGraph(ui, "GPU", ui.history.gpuMs, FrameGraphHeight, 0.0f);
        buildGraph(ui, "CPU", ui.history.cpuMs, FrameGraphHeight, 0.0f);

        const f64 budgetShare = averageOf(ui.history, ui.history.gpuMs) / toMillis(stats.gpuBudgetNs);
        uiBeginRow("GPU Budget");
        ImGui::Text("%.0f%% of %.2f ms", budgetShare * 100.0, toMillis(stats.gpuBudgetNs));
    }
    uiEndPanel();
}

static void buildPassGraphs(const DebugUi &ui, const DebugUiStats &stats)
{
    if (uiBeginPanel("GPU Passes"))
    {
        for (u32 i = 0u; i < glm::min(stats.passCount, DebugUiMaxPasses); i += 1u)
        {
            buildGraph(ui, stats.pPassTimes[i].pName, ui.history.passMs[i], PassGraphHeight, 0.0f);
        }
    }
    uiEndPanel();
}

// Draws the history from the oldest frame on the left to the newest on the right. Every graph has its own scale from
// zero to its peak, or to the budget if that is higher. A budget of 0 draws no budget line.
static void buildGraph(const DebugUi &ui, const char *pName, const f32 *pTimesMs, f32 height, f32 budgetMs)
{
    f32 peakMs = 0.0f;
    for (u32 i = 0u; i < DebugUiHistoryLength; i += 1u)
    {
        peakMs = glm::max(peakMs, pTimesMs[i]);
    }

    const f32 plotHeight = height * ui.scale;
    const f32 textHeight = ImGui::GetFrameHeight();
    const ImVec2 size(ImGui::GetContentRegionAvail().x, textHeight + plotHeight + ui.scale);
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + size.x, min.y + size.y);
    ImDrawList *pDrawList = ImGui::GetWindowDrawList();
    pDrawList->AddRectFilled(min, max, UiTrackColor, ImGui::GetStyle().FrameRounding);

    const f32 bottomY = max.y - ui.scale;
    const f32 topMs = glm::max(peakMs, budgetMs);
    const f32 pixelsPerMs = (topMs > 0.0f) ? (plotHeight / topMs) : 0.0f;
    if (budgetMs > 0.0f)
    {
        const f32 budgetY = bottomY - (budgetMs * pixelsPerMs);
        pDrawList->AddRectFilled(ImVec2(min.x, budgetY), ImVec2(max.x, budgetY + ui.scale), UiBudgetLineColor);
    }

    const f32 stepX = size.x / static_cast<f32>(DebugUiHistoryLength - 1u);
    const u32 firstRecorded = DebugUiHistoryLength - ui.history.count;
    ImVec2 points[DebugUiHistoryLength];
    for (u32 i = firstRecorded; i < DebugUiHistoryLength; i += 1u)
    {
        const f32 timeMs = pTimesMs[(ui.history.nextIndex + i) % DebugUiHistoryLength];
        points[i] = ImVec2(min.x + (static_cast<f32>(i) * stepX), bottomY - (timeMs * pixelsPerMs));
    }
    pDrawList->AddPolyline(points + firstRecorded, static_cast<i32>(ui.history.count), UiGraphLineColor, ui.scale);

    char text[64];
    ImFormatString(text, sizeof(text), (peakMs < 1.0f) ? "avg %.3f  peak %.3f ms" : "avg %.2f  peak %.2f ms",
                   averageOf(ui.history, pTimesMs), static_cast<f64>(peakMs));
    uiDrawBarText(min, ImVec2(max.x, min.y + textHeight), pName, text);
    ImGui::Dummy(size);
}

static void buildGeometry(const DebugUiStats &stats, DebugUiSettings *pSettings)
{
    if (stats.totalClusterCount == 0u)
    {
        return;
    }
    if (!uiBeginPanel("Geometry"))
    {
        uiEndPanel();
        return;
    }

    char rendered[32];
    char total[32];
    uiFormatCount(rendered, sizeof(rendered), stats.renderedTriangleCount);
    uiFormatCount(total, sizeof(total), stats.sourceTriangleCount);
    uiBeginRow("Triangles");
    ImGui::Text("%s / %s", rendered, total);
    ImGui::SetItemTooltip("Rendered / in the source meshes");

    uiFormatCount(rendered, sizeof(rendered), stats.visibleClusterCount);
    uiFormatCount(total, sizeof(total), stats.totalClusterCount);
    uiBeginRow("Clusters");
    ImGui::Text("%s / %s", rendered, total);
    ImGui::SetItemTooltip("Rendered / in all LODs");

    uiBeginRow("LOD Levels");
    ImGui::Text("%u", stats.lodLevelCount);

    if (stats.textureCount > 0u)
    {
        uiBeginRow("Textures");
        ImGui::Text("%u, %.2f GB", stats.textureCount, static_cast<f64>(stats.textureSizeBytes) / 1000000000.0);
    }

    uiBeginRow("LOD Error");
    buildLodErrorSlider(&pSettings->lodErrorPixels);
    uiEndPanel();
}

static void buildCulling(const DebugUiStats &stats, DebugUiSettings *pSettings)
{
    if (stats.totalClusterCount == 0u)
    {
        return;
    }
    if (!uiBeginPanel("Culling"))
    {
        uiEndPanel();
        return;
    }

    char count[32];
    uiFormatCount(count, sizeof(count), stats.occludedClusterCount);
    uiBeginRow("Occluded");
    ImGui::Text("%s clusters", count);
    ImGui::SetItemTooltip("In view, but hidden behind something else");

    uiFormatCount(count, sizeof(count), stats.secondPhaseClusterCount);
    uiBeginRow("Second Pass");
    ImGui::Text("%s clusters", count);
    ImGui::SetItemTooltip("Hidden in the last frame, but visible now");

    uiBeginRow("Occlusion");
    ImGui::Checkbox("Enabled", &pSettings->isOcclusionEnabled);
    uiBeginRow("");
    ImGui::Checkbox("Freeze", &pSettings->isCullingFrozen);
    ImGui::SetItemTooltip("Keeps drawing the current clusters, to look at them from elsewhere.");
    uiEndPanel();
}

static void buildLighting(const DebugUiStats &stats, DebugUiSettings *pSettings)
{
    if (stats.totalClusterCount == 0u)
    {
        return;
    }
    if (!uiBeginPanel("Lighting"))
    {
        uiEndPanel();
        return;
    }

    f32 sunPercent = pSettings->sunScale * 100.0f;
    uiBeginRow("Sun");
    if (ImGui::SliderFloat("##sun", &sunPercent, MinSunPercent, 100.0f, "%.2f %%",
                           ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoInput))
    {
        pSettings->sunScale = sunPercent / 100.0f;
    }
    ImGui::SetItemTooltip("Dims the sun and the sky. The exposure follows, so that lamps show at night.");

    uiBeginRow("Exposure");
    ImGui::SliderFloat("##exposure", &pSettings->exposureStops, -MaxExposureStops, MaxExposureStops, "%+.1f stops",
                       ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoInput);

    if (stats.lightCount > 0u)
    {
        uiBeginRow("Lights");
        ImGui::Text("%u", stats.lightCount);
        uiBeginRow("");
        ImGui::Checkbox("Clusters", &pSettings->isLightCullingEnabled);
        ImGui::SetItemTooltip("Without them, every pixel tests all lights. The image must stay the same.");
    }
    uiEndPanel();
}

// A field that fills up with its value. The scale is logarithmic, as small thresholds need finer control.
static void buildLodErrorSlider(f32 *pErrorPixels)
{
    const f32 logRange = glm::log2(1.0f + MaxLodErrorPixels);
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 size(glm::max(ImGui::GetContentRegionAvail().x, 1.0f), ImGui::GetFrameHeight());
    const ImVec2 max(min.x + size.x, min.y + size.y);

    ImGui::InvisibleButton("##lodError", size);
    if (ImGui::IsItemActive())
    {
        const f32 pointerFraction = glm::clamp((ImGui::GetIO().MousePos.x - min.x) / size.x, 0.0f, 1.0f);
        *pErrorPixels = glm::clamp(glm::exp2(pointerFraction * logRange) - 1.0f, 0.0f, MaxLodErrorPixels);
    }

    const bool isHighlighted = ImGui::IsItemHovered() || ImGui::IsItemActive();
    uiDrawBar(min, max, glm::log2(1.0f + *pErrorPixels) / logRange, isHighlighted ? UiFieldHoveredColor : UiFieldColor,
            isHighlighted ? UiAccentHoveredColor : UiAccentColor);
    char value[32];
    ImFormatString(value, sizeof(value), "%.2f px", static_cast<f64>(*pErrorPixels));
    uiDrawBarText(min, max, "", value);
    if (!ImGui::IsItemActive())
    {
        ImGui::SetItemTooltip("Largest simplification error to accept on screen.\n0 draws the source triangles.");
    }
}

static void buildLodLegend(u32 lodLevelCount)
{
    const u32 colorCount = glm::min(lodLevelCount, GpuLodLevelColorCount);
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 size(ImGui::GetContentRegionAvail().x, ImGui::GetFrameHeight());
    const f32 cellWidth = size.x / static_cast<f32>(colorCount);
    ImDrawList *pDrawList = ImGui::GetWindowDrawList();
    for (u32 i = 0u; i < colorCount; i += 1u)
    {
        const ImVec4 linearColor = ImGui::ColorConvertU32ToFloat4(GpuLodLevelColors[i]);
        const glm::vec3 color = glm::convertLinearToSRGB(glm::vec3(linearColor.x, linearColor.y, linearColor.z));
        const ImVec2 cellMin(min.x + (static_cast<f32>(i) * cellWidth), min.y);
        const ImVec2 cellMax(cellMin.x + cellWidth, min.y + size.y);
        ImDrawFlags corners = ImDrawFlags_RoundNone;
        corners |= (i == 0u) ? ImDrawFlags_RoundLeft : 0;
        corners |= (i == (colorCount - 1u)) ? ImDrawFlags_RoundRight : 0;
        pDrawList->AddRectFilled(cellMin, cellMax, ImGui::GetColorU32(ImVec4(color.x, color.y, color.z, 1.0f)),
                                 ImGui::GetStyle().FrameRounding, corners);

        char level[8];
        ImFormatString(level, sizeof(level), "%u", i);
        const ImVec2 textSize = ImGui::CalcTextSize(level);
        pDrawList->AddText(ImVec2(cellMin.x + ((cellWidth - textSize.x) * 0.5f),
                                  cellMin.y + ((size.y - textSize.y) * 0.5f)),
                           IM_COL32(0x18, 0x18, 0x18, 0xFF), level);
    }
    ImGui::Dummy(size);
    ImGui::SetItemTooltip("LOD levels, 0 is the finest. Coarser levels than these repeat the colors.");
}

static void buildView(const DebugUiStats &stats, DebugUiSettings *pSettings)
{
    if (!uiBeginPanel("Viewport"))
    {
        uiEndPanel();
        return;
    }

    uiBeginRow("Resolution");
    ImGui::Text("%u x %u", stats.screenExtent.x, stats.screenExtent.y);
    uiCombo("Present Mode", "Shortcut: V", stats.ppPresentModeNames, stats.presentModeCount,
               &pSettings->presentMode);
    if (stats.totalClusterCount > 0u)
    {
        uiCombo("Shading", "Shortcut: M", ShadingModeNames, ARRAY_COUNT(ShadingModeNames),
                   &pSettings->shadingMode);
        if (pSettings->shadingMode == GpuShadingModeLodLevel)
        {
            uiBeginRow("");
            buildLodLegend(stats.lodLevelCount);
        }
        if (pSettings->shadingMode == GpuShadingModeDepthPyramid)
        {
            const u32 firstMip = 0u;
            const u32 lastMip = GpuPyramidMaxMips - 1u;
            uiBeginRow("Mip");
            ImGui::SliderScalar("##mip", ImGuiDataType_U32, &pSettings->debugPyramidMip, &firstMip, &lastMip, "%u",
                                ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoInput);
        }
        uiBeginRow("Camera");
        ImGui::Checkbox("Turntable", &pSettings->isTurntableEnabled);
        ImGui::SameLine();
        pSettings->isCameraResetRequested = ImGui::Button("Reset", ImVec2(-FLT_MIN, 0.0f));
        ImGui::SetItemTooltip("Shortcut: R");
    }
    uiEndPanel();
}

static void buildControls()
{
    if (uiBeginPanel("Controls"))
    {
        for (u32 i = 0u; i < ARRAY_COUNT(Controls); i += 1u)
        {
            uiBeginRow(Controls[i].pInput);
            ImGui::TextUnformatted(Controls[i].pAction);
        }
    }
    uiEndPanel();
}

void debugUiDraw(DebugUi *pUi, GfxCommandBuffer *pCommands, u32 frameSlot)
{
    if ((pUi == nullptr) || (pCommands == nullptr) || (pUi->pContext == nullptr) || !pUi->isVisible ||
        (frameSlot >= DebugUiFrameSlots))
    {
        return;
    }

    const ImDrawData *pDrawData = ImGui::GetDrawData();
    if ((pDrawData == nullptr) || !pDrawData->Valid)
    {
        return;
    }

    if (pDrawData->Textures != nullptr)
    {
        for (ImTextureData *pTextureData : *pDrawData->Textures)
        {
            updateTexture(pUi, pTextureData);
        }
    }
    drawLists(*pUi, *pDrawData, pCommands, frameSlot);
}

static void updateTexture(DebugUi *pUi, ImTextureData *pTextureData)
{
    switch (pTextureData->Status)
    {
        case ImTextureStatus_OK:
        case ImTextureStatus_Destroyed:
            break;
        case ImTextureStatus_WantCreate:
            createTexture(pUi, pTextureData);
            break;
        case ImTextureStatus_WantUpdates:
            // Updates only cover texels that no earlier frame has used, so frames in flight are not affected.
            copyTexels(*pTextureData, pTextureData->UpdateRect, &pUi->textures[pTextureData->GetTexID() - 1u]);
            pTextureData->SetStatus(ImTextureStatus_OK);
            break;
        case ImTextureStatus_WantDestroy:
            if (pTextureData->UnusedFrames > static_cast<i32>(DebugUiFrameSlots))
            {
                gfxDestroyGpuHeap(&pUi->textures[pTextureData->GetTexID() - 1u].texels);
                pTextureData->SetTexID(ImTextureID_Invalid);
                pTextureData->SetStatus(ImTextureStatus_Destroyed);
            }
            break;
    }
}

// Texture ids are slot indices plus one, because ImGui reserves zero.
static void createTexture(DebugUi *pUi, ImTextureData *pTextureData)
{
    for (u32 i = 0u; i < DebugUiMaxTextures; i += 1u)
    {
        DebugUiTexture *pTexture = &pUi->textures[i];
        if (pTexture->texels.pCpu != nullptr)
        {
            continue;
        }

        pTexture->extent = glm::uvec2(static_cast<u32>(pTextureData->Width), static_cast<u32>(pTextureData->Height));
        pTexture->texels = gfxCreateGpuHeap(pUi->pDevice, static_cast<u64>(pTextureData->GetSizeInBytes()),
                                            GfxMemoryType::CpuVisible);
        if (pTexture->texels.pCpu == nullptr)
        {
            break;
        }

        ImTextureRect fullRect{};
        fullRect.w = static_cast<u16>(pTextureData->Width);
        fullRect.h = static_cast<u16>(pTextureData->Height);
        copyTexels(*pTextureData, fullRect, pTexture);
        pTextureData->SetTexID(static_cast<ImTextureID>(i) + 1u);
        pTextureData->SetStatus(ImTextureStatus_OK);
        return;
    }
    platformLogError("Failed to create a debug UI texture.");
}

static void copyTexels(const ImTextureData &textureData, const ImTextureRect &rect, DebugUiTexture *pTexture)
{
    const u64 texelBytes = static_cast<u64>(textureData.BytesPerPixel);
    const u64 pitchBytes = static_cast<u64>(textureData.Width) * texelBytes;
    for (u64 y = rect.y; y < (static_cast<u64>(rect.y) + rect.h); y += 1u)
    {
        const u64 offsetBytes = (y * pitchBytes) + (rect.x * texelBytes);
        for (u64 i = 0u; i < (rect.w * texelBytes); i += 1u)
        {
            pTexture->texels.pCpu[offsetBytes + i] = textureData.Pixels[offsetBytes + i];
        }
    }
}

// Merges all windows into the frame heap and issues one draw per ImGui command.
static void drawLists(const DebugUi &ui, const ImDrawData &drawData, GfxCommandBuffer *pCommands, u32 frameSlot)
{
    const GfxGpuHeap &frameHeap = ui.frameHeaps[frameSlot];
    FrameGeometry *pGeometry = asFrameGeometry(frameHeap.pCpu);
    const glm::vec2 screenExtent(drawData.DisplaySize.x, drawData.DisplaySize.y);

    gfxBindPso(pCommands, ui.pPso);
    u32 drawCount = 0u;
    u32 vertexCount = 0u;
    u32 indexCount = 0u;
    for (const ImDrawList *pList : drawData.CmdLists)
    {
        const u32 listVertexCount = static_cast<u32>(pList->VtxBuffer.Size);
        const u32 listIndexCount = static_cast<u32>(pList->IdxBuffer.Size);
        if ((listVertexCount > (MaxVertices - vertexCount)) || (listIndexCount > (MaxIndices - indexCount)))
        {
            return;
        }

        for (u32 i = 0u; i < listVertexCount; i += 1u)
        {
            pGeometry->vertices[vertexCount + i] = pList->VtxBuffer.Data[i];
        }
        for (u32 i = 0u; i < listIndexCount; i += 1u)
        {
            pGeometry->indices[indexCount + i] = pList->IdxBuffer.Data[i] + vertexCount;
        }

        for (const ImDrawCmd &command : pList->CmdBuffer)
        {
            const ImTextureID textureId = command.GetTexID();
            if ((drawCount >= MaxDraws) || (command.ElemCount == 0u) || (command.UserCallback != nullptr) ||
                (textureId == ImTextureID_Invalid) || !setScissor(pCommands, command.ClipRect, screenExtent))
            {
                continue;
            }

            GpuDebugUiParams params{};
            if (textureId >= ShadowUiFirstMapViewId)
            {
                params.mapView = ui.shadows.mapViews[textureId - ShadowUiFirstMapViewId];
                params.textureWidth = static_cast<u32>(params.mapView.lookup.atlasWidth);
                params.textureHeight = static_cast<u32>(params.mapView.lookup.atlasHeight);
            }
            else
            {
                const DebugUiTexture &texture = ui.textures[textureId - 1u];
                params.textureBda = texture.texels.gpuAddress;
                params.textureWidth = texture.extent.x;
                params.textureHeight = texture.extent.y;
            }
            params.verticesBda = frameHeap.gpuAddress + offsetof(FrameGeometry, vertices);
            params.indicesBda = frameHeap.gpuAddress + offsetof(FrameGeometry, indices);
            params.screenWidth = screenExtent.x;
            params.screenHeight = screenExtent.y;
            pGeometry->params[drawCount] = params;

            const u64 rootAddress = frameHeap.gpuAddress + offsetof(FrameGeometry, params) +
                                    (drawCount * sizeof(GpuDebugUiParams));
            gfxDraw(pCommands, rootAddress, command.ElemCount, 1u, indexCount + command.IdxOffset, 0u);
            drawCount += 1u;
        }
        vertexCount += listVertexCount;
        indexCount += listIndexCount;
    }
}

// Returns false if nothing of the rectangle is on screen.
static bool setScissor(GfxCommandBuffer *pCommands, const ImVec4 &clipRect, glm::vec2 screenExtent)
{
    const glm::vec2 clipMin = glm::clamp(glm::vec2(clipRect.x, clipRect.y), glm::vec2(0.0f), screenExtent);
    const glm::vec2 clipMax = glm::clamp(glm::vec2(clipRect.z, clipRect.w), glm::vec2(0.0f), screenExtent);
    GfxScissor scissor{};
    scissor.offset = glm::ivec2(clipMin);
    scissor.extent = glm::uvec2(glm::max(glm::ivec2(clipMax) - scissor.offset, glm::ivec2(0)));
    if ((scissor.extent.x == 0u) || (scissor.extent.y == 0u))
    {
        return false;
    }
    gfxSetScissor(pCommands, &scissor);
    return true;
}

static f64 toMillis(u64 timeNs)
{
    return static_cast<f64>(timeNs) / NanosPerMilli;
}

// Reinterpret mapped GPU heap and arena bytes as typed structs.
static FrameGeometry *asFrameGeometry(u8 *pBytes)
{
    return reinterpret_cast<FrameGeometry*>(pBytes);
}

static DebugUiFreeBlock *asFreeBlock(u8 *pBytes)
{
    return reinterpret_cast<DebugUiFreeBlock*>(pBytes);
}

static u32 *asUint(u8 *pBytes)
{
    return reinterpret_cast<u32*>(pBytes);
}
