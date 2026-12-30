#include "runtime/src/debugUi.h"
#include "runtime/src/platform.h"
#include "shared/gpuAbi.h"

#include <glm/common.hpp>
#include <glm/gtc/color_space.hpp>
#include <glm/vec3.hpp>
#include <imgui.h>


static constexpr u64 HeapSizeBytes = 64ull * 1024ull * 1024ull; // Only touched pages use memory.
static constexpr u64 HeapMinBlockBytes = 32ull;
static constexpr u64 HeapHeaderBytes = 16ull;
static constexpr u32 MaxDraws = 512u;
static constexpr u32 MaxVertices = 1u << 16u;
static constexpr u32 MaxIndices = 1u << 17u;
static constexpr f32 FontSize = 14.0f;
static constexpr f32 WindowWidth = 360.0f;
static constexpr f32 ScaleReferenceHeight = 1080.0f;
static constexpr f32 ScaleStep = 0.25f;
static constexpr f32 ScrollUnitsPerNotch = 15.0f;
static constexpr f32 MaxLodErrorPixels = 32.0f;
static constexpr f64 NanosPerMilli = 1000000.0;

static constexpr const char *ShadingModeNames[] = { "Lit", "Meshlet id", "Triangle id", "Normal", "LOD level" };
static_assert(ARRAY_COUNT(ShadingModeNames) == GpuShadingModeCount, "Every shading mode needs a name.");

static_assert(sizeof(ImDrawVert) == sizeof(GpuDebugUiVertex), "GpuDebugUiVertex must match ImDrawVert.");
static_assert(offsetof(ImDrawVert, uv) == offsetof(GpuDebugUiVertex, texCoordU), "ImDrawVert layout mismatch.");
static_assert(offsetof(ImDrawVert, col) == offsetof(GpuDebugUiVertex, colorRgba), "ImDrawVert layout mismatch.");
static_assert(sizeof(ImDrawIdx) == sizeof(u32), "The shader reads 32-bit indices.");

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

static GfxPso *createUiPso(GfxDevice *pDevice, const GfxShaderStage &vertexShader,
                           const GfxShaderStage &fragmentShader, GfxFormat colorFormat);
static void *allocateBlock(usize sizeBytes, void *pUserData);
static void freeBlock(void *pBlock, void *pUserData);
static void applyScale(DebugUi *pUi, glm::uvec2 screenExtent);
static void buildPerformance(DebugUi *pUi, const DebugUiStats &stats);
static void buildGeometry(const DebugUiStats &stats, DebugUiSettings *pSettings);
static void buildLodLegend(u32 lodLevelCount);
static void buildView(const DebugUiStats &stats, DebugUiSettings *pSettings);
static void buildCombo(const char *pLabel, const char *const *ppNames, u32 nameCount, u32 *pIndex);
static void updateTexture(DebugUi *pUi, ImTextureData *pTextureData);
static void createTexture(DebugUi *pUi, ImTextureData *pTextureData);
static void copyTexels(const ImTextureData &textureData, const ImTextureRect &rect, DebugUiTexture *pTexture);
static void drawLists(const DebugUi &ui, const ImDrawData &drawData, GfxCommandBuffer *pCommands, u32 frameSlot);
static bool setScissor(GfxCommandBuffer *pCommands, const ImVec4 &clipRect, glm::vec2 screenExtent);
static f64 toMillis(u64 timeNs);
static FrameGeometry *asFrameGeometry(u8 *pBytes);
static DebugUiFreeBlock *asFreeBlock(u8 *pBytes);
static u32 *asUint(u8 *pBytes);

bool debugUiCreate(GfxDevice *pDevice, const GfxShaderStage *pVertexShader, const GfxShaderStage *pFragmentShader,
                   GfxFormat colorFormat, DebugUi *pOutUi)
{
    if ((pDevice == nullptr) || (pVertexShader == nullptr) || (pFragmentShader == nullptr) || (pOutUi == nullptr))
    {
        return false;
    }

    pOutUi->pDevice = pDevice;
    pOutUi->pPso = createUiPso(pDevice, *pVertexShader, *pFragmentShader, colorFormat);
    pOutUi->heap.pBytes = static_cast<u8*>(platformMemoryAlloc(HeapSizeBytes));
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
    io.Fonts->AddFontDefaultVector();
    return true;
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
    platformMemoryFree(pUi->heap.pBytes, HeapSizeBytes);
    pUi->heap = DebugUiHeap{};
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
    ImGui::StyleColorsDark(&style);
    style.ScaleAllSizes(scale);
    style.FontSizeBase = FontSize;
    style.FontScaleDpi = scale;
    ImGui::GetStyle() = style;
}

void debugUiBuild(DebugUi *pUi, const DebugUiStats *pStats, DebugUiSettings *pSettings)
{
    if ((pUi == nullptr) || (pStats == nullptr) || (pSettings == nullptr) || (pUi->pContext == nullptr) ||
        !pUi->isVisible || (pStats->screenExtent.x == 0u) || (pStats->screenExtent.y == 0u))
    {
        return;
    }

    pUi->gpuTimeHistoryMs[pUi->historyIndex] = static_cast<f32>(toMillis(pStats->gpuFrameNs));
    pUi->historyIndex = (pUi->historyIndex + 1u) % DebugUiHistoryLength;

    const f32 margin = 12.0f * pUi->scale;
    const f32 screenWidth = static_cast<f32>(pStats->screenExtent.x);
    // The debug text is on the left.
    ImGui::SetNextWindowPos(ImVec2(screenWidth - margin, margin), ImGuiCond_FirstUseEver, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(WindowWidth * pUi->scale, 0.0f)); // Height 0 fits the content.
    if (ImGui::Begin("lucidGfx (F2)"))
    {
        ImGui::PushItemWidth(ImGui::GetFontSize() * 11.0f);
        buildPerformance(pUi, *pStats);
        buildGeometry(*pStats, pSettings);
        buildView(*pStats, pSettings);
        ImGui::PopItemWidth();
    }
    ImGui::End();
    ImGui::Render();
}

static void buildPerformance(DebugUi *pUi, const DebugUiStats &stats)
{
    ImGui::TextUnformatted(stats.pGpuName);
    ImGui::Text("%u x %u, %llu fps", stats.screenExtent.x, stats.screenExtent.y,
                static_cast<unsigned long long>(stats.fps));
    if (!ImGui::CollapsingHeader("Performance", ImGuiTreeNodeFlags_DefaultOpen))
    {
        return;
    }

    ImGui::Text("Frame %.2f ms, CPU %.2f ms", toMillis(stats.frameIntervalNs), toMillis(stats.cpuWorkNs));
    if (stats.gpuFrameNs == 0u)
    {
        ImGui::TextUnformatted("GPU n/a");
        return;
    }

    const f64 budgetShare = static_cast<f64>(stats.gpuFrameNs) / static_cast<f64>(stats.gpuBudgetNs);
    ImGui::Text("GPU %.3f ms, %.0f%% of %.2f ms", toMillis(stats.gpuFrameNs), budgetShare * 100.0,
                toMillis(stats.gpuBudgetNs));

    f32 maxMs = 0.0f;
    for (u32 i = 0u; i < DebugUiHistoryLength; i += 1u)
    {
        maxMs = glm::max(maxMs, pUi->gpuTimeHistoryMs[i]);
    }
    ImGui::Text("Peak of the last %u frames %.3f ms", DebugUiHistoryLength, static_cast<f64>(maxMs));
    ImGui::PlotLines("##gpuTime", pUi->gpuTimeHistoryMs, static_cast<i32>(DebugUiHistoryLength),
                     static_cast<i32>(pUi->historyIndex), nullptr, 0.0f, maxMs * 1.1f,
                     ImVec2(-FLT_MIN, 48.0f * pUi->scale));

    if (ImGui::BeginTable("passes", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV))
    {
        ImGui::TableSetupColumn("GPU pass", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("ms", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("share", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();
        for (u32 i = 0u; i < stats.passCount; i += 1u)
        {
            const DebugUiPassTime &pass = stats.pPassTimes[i];
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(pass.pName);
            ImGui::TableNextColumn();
            ImGui::Text("%.3f", toMillis(pass.gpuTimeNs));
            ImGui::TableNextColumn();
            ImGui::Text("%3.0f%%", (static_cast<f64>(pass.gpuTimeNs) * 100.0) / static_cast<f64>(stats.gpuFrameNs));
        }
        ImGui::EndTable();
    }
}

static void buildGeometry(const DebugUiStats &stats, DebugUiSettings *pSettings)
{
    if ((stats.totalClusterCount == 0u) || !ImGui::CollapsingHeader("Geometry", ImGuiTreeNodeFlags_DefaultOpen))
    {
        return;
    }

    const f64 triangleShare = static_cast<f64>(stats.renderedTriangleCount) /
                              static_cast<f64>(stats.sourceTriangleCount);
    ImGui::Text("Triangles %u, %.1f%% of source", stats.renderedTriangleCount, triangleShare * 100.0);
    ImGui::Text("Clusters %u of %u in %u LODs", stats.visibleClusterCount, stats.totalClusterCount,
                stats.lodLevelCount);

    ImGui::SliderFloat("LOD error (px)", &pSettings->lodErrorPixels, 0.0f, MaxLodErrorPixels, "%.2f",
                       ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoInput);
    ImGui::SetItemTooltip("Largest simplification error to accept on screen. 0 draws the source triangles.");
}

static void buildLodLegend(u32 lodLevelCount)
{
    const u32 colorCount = glm::min(lodLevelCount, GpuLodLevelColorCount);
    const f32 swatchSize = ImGui::GetFrameHeight();
    for (u32 i = 0u; i < colorCount; i += 1u)
    {
        const ImVec4 linearColor = ImGui::ColorConvertU32ToFloat4(GpuLodLevelColors[i]);
        const glm::vec3 color = glm::convertLinearToSRGB(glm::vec3(linearColor.x, linearColor.y, linearColor.z));
        ImGui::PushID(static_cast<i32>(i));
        if (i > 0u)
        {
            ImGui::SameLine(0.0f, 0.0f);
        }
        ImGui::ColorButton("##lod", ImVec4(color.x, color.y, color.z, 1.0f), ImGuiColorEditFlags_NoTooltip,
                           ImVec2(swatchSize, swatchSize));
        ImGui::PopID();
    }
    ImGui::SameLine();
    ImGui::Text("LOD 0-%u%s", colorCount - 1u, (lodLevelCount > colorCount) ? ", repeats" : "");
}

static void buildView(const DebugUiStats &stats, DebugUiSettings *pSettings)
{
    if (!ImGui::CollapsingHeader("View", ImGuiTreeNodeFlags_DefaultOpen))
    {
        return;
    }

    buildCombo("Present mode (V)", stats.ppPresentModeNames, stats.presentModeCount, &pSettings->presentMode);
    if (stats.totalClusterCount == 0u)
    {
        return;
    }

    buildCombo("Shading (M)", ShadingModeNames, ARRAY_COUNT(ShadingModeNames), &pSettings->shadingMode);
    if (pSettings->shadingMode == GpuShadingModeLodLevel)
    {
        buildLodLegend(stats.lodLevelCount);
    }
    ImGui::Checkbox("Turntable", &pSettings->isTurntableEnabled);
    ImGui::SameLine();
    pSettings->isCameraResetRequested = ImGui::Button("Reset camera (R)");
}

static void buildCombo(const char *pLabel, const char *const *ppNames, u32 nameCount, u32 *pIndex)
{
    if (!ImGui::BeginCombo(pLabel, ppNames[*pIndex]))
    {
        return;
    }

    for (u32 i = 0u; i < nameCount; i += 1u)
    {
        if (ImGui::Selectable(ppNames[i], i == *pIndex))
        {
            *pIndex = i;
        }
    }
    ImGui::EndCombo();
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

            const DebugUiTexture &texture = ui.textures[textureId - 1u];
            GpuDebugUiParams params{};
            params.verticesBda = frameHeap.gpuAddress + offsetof(FrameGeometry, vertices);
            params.indicesBda = frameHeap.gpuAddress + offsetof(FrameGeometry, indices);
            params.textureBda = texture.texels.gpuAddress;
            params.textureWidth = texture.extent.x;
            params.textureHeight = texture.extent.y;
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
