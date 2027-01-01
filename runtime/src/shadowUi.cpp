#include "runtime/src/shadowUi.h"
#include "runtime/src/platform.h"
#include "runtime/src/uiWidgets.h"

#include <glm/common.hpp>
#include <glm/exponential.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/matrix.hpp>
#include <glm/trigonometric.hpp>
#include <imgui_internal.h>


static constexpr f64 MaxCanvasZoom = 256.0;
static constexpr f64 ZoomPerNotch = 1.25;
static constexpr f32 ClickDistance = 4.0f; // In pixels. Moving the pointer further is a drag.
static constexpr f32 MinMarkerDepth = 0.05f;
static constexpr u32 CircleSegments = 48u;
static constexpr u32 MagnifierTexels = 12u;
static constexpr f64 MaxDrawnHullLength = 30.0; // In meters. The real end is behind the scene.
static constexpr u64 MinRenderNs = 5000ull; // Passes that are skipped take a little time as well.
static constexpr f64 NanosPerMilli = 1000000.0;
static constexpr f64 BytesPerMegabyte = 1000000.0;

// Layout of an unfolded cube, in faces.
static constexpr u32 CrossColumns = 4u;
static constexpr u32 CrossRows = 3u;

struct CubeFaceView
{
    const char *pName;
    glm::dvec3 forward;
    glm::dvec3 right;
    glm::dvec3 up;
    glm::uvec2 cell;
};

// In the order of the faces on the GPU. Seen from the light, neighbors on the cross share their edge.
static constexpr CubeFaceView CubeFaceViews[GpuShadowFaceCount] =
{
    { "+X", { 1.0, 0.0, 0.0 }, { 0.0, 0.0, 1.0 }, { 0.0, 1.0, 0.0 }, { 2u, 1u } },
    { "-X", { -1.0, 0.0, 0.0 }, { 0.0, 0.0, -1.0 }, { 0.0, 1.0, 0.0 }, { 0u, 1u } },
    { "+Y (up)", { 0.0, 1.0, 0.0 }, { 1.0, 0.0, 0.0 }, { 0.0, 0.0, 1.0 }, { 1u, 0u } },
    { "-Y (down)", { 0.0, -1.0, 0.0 }, { 1.0, 0.0, 0.0 }, { 0.0, 0.0, -1.0 }, { 1u, 2u } },
    { "+Z", { 0.0, 0.0, 1.0 }, { -1.0, 0.0, 0.0 }, { 0.0, 1.0, 0.0 }, { 3u, 1u } },
    { "-Z", { 0.0, 0.0, -1.0 }, { 1.0, 0.0, 0.0 }, { 0.0, 1.0, 0.0 }, { 1u, 1u } }
};

static constexpr const char *PlaneNames[GpuSunShadowMaxFaces] = { "Right", "Left", "Bottom", "Top", "Near" };

static constexpr const char *ViewNames[] = { "Off", "Sun: Shadow", "Sun: Planes", "Sun: Texel Size", "Lamp: Shadow",
                                             "Lamp: Texel Size" };
static_assert(ARRAY_COUNT(ViewNames) == (GpuShadingModeCount - GpuFirstShadowShadingMode + 1u), "Missing view name.");

static constexpr const char *UpdateNames[] = { "When Needed", "Every Frame", "Never (Freeze)" };
static_assert(ARRAY_COUNT(UpdateNames) == static_cast<u32>(SunShadowUpdate::Count), "Missing update mode.");

static constexpr const char *ReasonNames[] = { "-", "new scene", "new settings", "requested", "sun moved",
                                               "camera moved", "camera turned", "every frame" };
static_assert(ARRAY_COUNT(ReasonNames) == static_cast<u32>(SunShadowReason::Count), "Missing reason.");

static constexpr const char *ProbeModeNames[] = { "Off", "Follow", "Pin" };
static_assert(ARRAY_COUNT(ProbeModeNames) == static_cast<u32>(ShadowUiProbeMode::Count), "Missing probe mode.");

static constexpr const char *StateNames[] = { "filtered", "faces away", "out of range", "not on the map",
                                              "no shadows" };
static_assert(ARRAY_COUNT(StateNames) == GpuShadowStateCount, "Missing shadow state.");

static constexpr u32 FaceSizes[] = { 64u, 128u, 256u, 512u };
static constexpr const char *FaceSizeNames[] = { "64", "128", "256", "512" };
static constexpr u32 AtlasSizes[] = { 1024u, 2048u, 4096u, 8192u };
static constexpr const char *AtlasSizeNames[] = { "1024 (4 MB)", "2048 (17 MB)", "4096 (67 MB)", "8192 (268 MB)" };
static constexpr u32 KernelSizes[] = { 1u, 3u, 5u };
static constexpr const char *KernelNames[] = { "1 x 1 (hard)", "3 x 3", "5 x 5 (soft)" };

// Where a canvas is on screen and what it shows. Content coordinates are from 0 to the size of the content.
struct CanvasView
{
    ImVec2 min;
    ImVec2 max;
    glm::dvec2 origin; // On screen.
    f64 scale; // Pixels per unit of content.
    glm::dvec2 pointer; // In content coordinates.
    bool isHovered;
};

static void readResult(ShadowUi *pUi, const ShadowUiInput &input);
static void updateStatus(ShadowUi *pUi, const ShadowUiInput &input);
static void sortLamps(ShadowUi *pUi, const ShadowUiInput &input);
static f64 getLampDistance(const ShadowUiInput &input, u32 lightIndex);
static void buildViewPanel(ShadowUi *pUi, const ShadowUiInput &input, u32 *pShadingMode);
static void buildViewLegend(u32 shadingMode);
static void buildHeatLegend();
static void buildProbePanel(ShadowUi *pUi, const ShadowUiInput &input, ShadowUiSettings *pSettings);
static void buildProbedLamps(ShadowUi *pUi, ShadowUiSettings *pSettings);
static void buildSunPanel(ShadowUi *pUi, const ShadowUiInput &input, ShadowUiSettings *pSettings);
static void buildSunParameters(ShadowUiSettings *pSettings);
static void buildLampPanel(ShadowUi *pUi, const ShadowUiInput &input, ShadowUiSettings *pSettings);
static void buildLampParameters(ShadowUiSettings *pSettings);
static bool buildSizeCombo(const char *pLabel, const char *pTooltip, const char *const *ppNames, const u32 *pSizes,
                           u32 sizeCount, u32 *pSize);
static bool buildInspectorButtons(const char *pOpenText, bool *pIsOpen, bool *pOutReset);
static void describeSample(const GpuShadowProbeSample &sample, char *pOutText, usize capacity);
static const GpuShadowProbeSample *findLampSample(const ShadowUi &ui, u32 lightIndex);
static bool findBlocker(const ShadowUi &ui, const ShadowUiInput &input, const GpuShadowProbeSample &sample, bool isSun,
                        glm::dvec3 *pOutPosition);
static bool beginInspector(const char *pTitle, glm::vec2 sizeInLines, glm::vec2 positionInLines, bool *pIsOpen);
static void buildLampInspector(ShadowUi *pUi, const ShadowUiInput &input, ShadowUiSettings *pSettings,
                               u32 *pShadingMode);
static void buildLampList(ShadowUi *pUi, const ShadowUiInput &input, ShadowUiSettings *pSettings);
static void buildLampDetails(ShadowUi *pUi, const ShadowUiInput &input, ShadowUiSettings *pSettings,
                             u32 *pShadingMode);
static void buildLampCross(ShadowUi *pUi, const ShadowUiInput &input, u32 lightIndex, f32 height);
static void buildSunInspector(ShadowUi *pUi, const ShadowUiInput &input, ShadowUiSettings *pSettings,
                              u32 *pShadingMode);
static void buildSunStatus(const ShadowUi &ui, const ShadowUiInput &input);
static void buildSunMap(ShadowUi *pUi, const ShadowUiInput &input, f32 height);
static void buildMagnifier(ShadowUi *pUi, const GpuShadowProbeSample *pSample, const char *pFaceName);
static CanvasView beginCanvas(const char *pId, f32 height, glm::dvec2 contentSize, ShadowUiCanvas *pCanvas);
static void endCanvas();
static ImVec2 toScreen(const CanvasView &view, glm::dvec2 content);
static void drawCross(ImDrawList *pDrawList, ImVec2 position, u32 color);
static void drawLabel(ImDrawList *pDrawList, ImVec2 position, u32 color, const char *pText);
static ImTextureID addMapView(ShadowUi *pUi, const GpuDebugUiMapView &view);
static GpuDebugUiMapView makeMapView(u32 mode, const GfxRenderView *pAtlas, glm::uvec2 atlasExtent);
static glm::dvec2 getLampTexel(const ShadowPass &pass, u32 lightIndex, u32 face, const glm::dvec3 &direction);
static u32 findCubeFace(const glm::dvec3 &direction);
static glm::dvec3 getLampPosition(const ShadowUiInput &input, u32 lightIndex);
static glm::dvec3 getSunTexelPosition(const SunShadow &shadow, u32 face, glm::dvec2 texel, f64 depth);
static glm::dvec4 getSunInverseW(const SunShadowFace &face);
static bool findHoveredPosition(const ShadowUi &ui, const ShadowUiInput &input, const ShadowUiSettings &settings,
                                glm::dvec3 *pOutPosition);
static void updateScenePointer(ShadowUi *pUi, const ShadowUiInput &input, ShadowUiSettings *pSettings);
static void drawScene(const ShadowUi &ui, const ShadowUiInput &input, const ShadowUiSettings &settings);
static void drawLampMarkers(const ShadowUi &ui, const ShadowUiInput &input, const ShadowUiSettings &settings);
static void drawSphere(const ShadowUiInput &input, const glm::dvec3 &center, f64 radius, u32 color);
static void drawSunHull(const ShadowUiInput &input);
static void drawProbe(const ShadowUi &ui, const ShadowUiInput &input, const ShadowUiSettings &settings);
static void drawLightPath(const ShadowUi &ui, const ShadowUiInput &input, const GpuShadowProbeSample &sample,
                          bool isSun, const glm::dvec3 &surface);
static void drawWorldLine(const ShadowUiInput &input, const glm::dvec3 &start, const glm::dvec3 &end, u32 color,
                          f32 thickness);
static bool projectToScreen(const ShadowUiInput &input, const glm::dvec3 &position, ImVec2 *pOutPosition);
static glm::dvec4 toClip(const ShadowUiInput &input, const glm::dvec3 &position);
static ImVec2 clipToScreen(const ShadowUiInput &input, const glm::dvec4 &clip);
static void writeProbeRequest(const ShadowUi &ui, ShadowUiSettings *pSettings);

void shadowUiToggleProbe(ShadowUi *pUi)
{
    const bool isOff = pUi->probeMode == ShadowUiProbeMode::Off;
    pUi->probeMode = isOff ? ShadowUiProbeMode::Follow : ShadowUiProbeMode::Off;
    pUi->isTabRequested = isOff;
}

void shadowUiBeginFrame(ShadowUi *pUi, const ShadowUiInput &input, ShadowUiSettings *pSettings)
{
    pUi->mapViewCount = 0u;
    const u32 lightCount = input.pMeshPass->lightCount;
    pSettings->inspectedLight = glm::min(pSettings->inspectedLight, glm::max(lightCount, 1u) - 1u);
    readResult(pUi, input);
    updateStatus(pUi, input);
    sortLamps(pUi, input);
}

// Answers arrive two frames after the question, so they are matched with what is asked now.
static void readResult(ShadowUi *pUi, const ShadowUiInput &input)
{
    const ShadowProbeResult &result = *input.pProbeResult;
    if (!result.isValid)
    {
        return;
    }

    pUi->hasHoveredDepth = result.request.hasMapTexel;
    pUi->hoveredDepth = result.data.mapDepth;
    if (pUi->isSunRangeAutomatic && result.request.needsSunRange && (result.data.maxHeight != 0u))
    {
        pUi->sunRangeStart = glm::uintBitsToFloat(result.data.minHeight);
        pUi->sunRangeEnd = glm::uintBitsToFloat(result.data.maxHeight);
    }
    if (!result.request.hasPixel && !result.request.hasReceiver)
    {
        return;
    }

    pUi->probe = result;
    if (pUi->isPinPending && result.request.hasPixel && (result.request.pixel == pUi->probePixel))
    {
        pUi->isPinPending = false;
        if (result.data.hasSurface != 0u)
        {
            const GpuFloat4 &position = result.data.position;
            const GpuFloat4 &normal = result.data.normal;
            pUi->pinnedPosition = result.cameraPosition + glm::dvec3(position.x, position.y, position.z);
            pUi->pinnedNormal = glm::vec3(normal.x, normal.y, normal.z);
            pUi->probeMode = ShadowUiProbeMode::Pinned;
        }
    }
}

static void updateStatus(ShadowUi *pUi, const ShadowUiInput &input)
{
    pUi->lampRenderNs = (input.lampRenderNs > MinRenderNs) ? input.lampRenderNs : pUi->lampRenderNs;
    pUi->sunRenderNs = (input.sunRenderNs > MinRenderNs) ? input.sunRenderNs : pUi->sunRenderNs;
    if (input.pMeshPass->sunShadow.renderCount != pUi->sunRenderCount)
    {
        pUi->sunRenderCount = input.pMeshPass->sunShadow.renderCount;
        pUi->lastSunRenderTime = ImGui::GetTime();
    }
}

// Nearest first. The order hardly changes between frames, so an insertion sort has little to do.
static void sortLamps(ShadowUi *pUi, const ShadowUiInput &input)
{
    const u32 lightCount = input.pMeshPass->lightCount;
    if (pUi->lampOrderCount != lightCount)
    {
        for (u32 i = 0u; i < lightCount; i += 1u)
        {
            pUi->lampOrder[i] = static_cast<u16>(i);
        }
        pUi->lampOrderCount = lightCount;
    }

    for (u32 i = 1u; i < lightCount; i += 1u)
    {
        const u16 lightIndex = pUi->lampOrder[i];
        const f64 distance = getLampDistance(input, lightIndex);
        u32 j = i;
        while ((j > 0u) && (getLampDistance(input, pUi->lampOrder[j - 1u]) > distance))
        {
            pUi->lampOrder[j] = pUi->lampOrder[j - 1u];
            j -= 1u;
        }
        pUi->lampOrder[j] = lightIndex;
    }
}

static f64 getLampDistance(const ShadowUiInput &input, u32 lightIndex)
{
    return glm::distance(getLampPosition(input, lightIndex), input.cameraPosition);
}

void shadowUiBuildTab(ShadowUi *pUi, const ShadowUiInput &input, ShadowUiSettings *pSettings, u32 *pShadingMode)
{
    buildViewPanel(pUi, input, pShadingMode);
    buildProbePanel(pUi, input, pSettings);
    buildSunPanel(pUi, input, pSettings);
    buildLampPanel(pUi, input, pSettings);
}

static void buildViewPanel(ShadowUi *pUi, const ShadowUiInput &input, u32 *pShadingMode)
{
    if (uiBeginPanel("Scene View"))
    {
        const bool isShadowView = *pShadingMode >= GpuFirstShadowShadingMode;
        u32 view = isShadowView ? (*pShadingMode - GpuFirstShadowShadingMode + 1u) : 0u;
        if (uiCombo("Show", "Replaces the image by what one kind of shadow looks like.\n"
                            "The lamp is the one selected in the lamp inspector.", ViewNames, ARRAY_COUNT(ViewNames),
                    &view))
        {
            *pShadingMode = (view > 0u) ? (GpuFirstShadowShadingMode + view - 1u) : GpuShadingModeLit;
        }
        buildViewLegend(*pShadingMode);

        uiBeginRow("Markers");
        ImGui::BeginDisabled(input.pMeshPass->lightCount == 0u);
        ImGui::Checkbox("Lamps", &pUi->showsLampMarkers);
        ImGui::SetItemTooltip("Marks all lamps, even behind walls. Click one to select it.");
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::Checkbox("Sun Hull", &pUi->showsSunHull);
        ImGui::SetItemTooltip("Draws the volume that the sun shadow map covers.\n"
                              "Set its update to \"Never\" to look at it from outside.");
    }
    uiEndPanel();
}

static void buildViewLegend(u32 shadingMode)
{
    if (shadingMode < GpuFirstShadowShadingMode)
    {
        return;
    }

    uiBeginRow("");
    if ((shadingMode == GpuShadingModeSunTexelSize) || (shadingMode == GpuShadingModeLampTexelSize))
    {
        buildHeatLegend();
        return;
    }
    if (shadingMode == GpuShadingModeSunPlane)
    {
        for (u32 i = 0u; i < GpuSunShadowMaxFaces; i += 1u)
        {
            uiSwatch(uiToSrgb(GpuSunPlaneColors[i]));
            ImGui::SetItemTooltip("%s plane", PlaneNames[i]);
            ImGui::SameLine();
        }
        ImGui::TextDisabled("Planes");
        return;
    }

    uiSwatch(UiTextColor);
    ImGui::SameLine();
    ImGui::TextDisabled("Lit");
    ImGui::SameLine();
    uiSwatch(uiToSrgb(GpuShadowStateColors[GpuShadowStateFacesAway]));
    ImGui::SameLine();
    ImGui::TextDisabled("Faces Away");
    if (shadingMode == GpuShadingModeSunShadow)
    {
        uiBeginRow("");
        uiSwatch(uiToSrgb(GpuShadowStateColors[GpuShadowStateOutsideMap]));
        ImGui::SameLine();
        ImGui::TextDisabled("Not on the map");
    }
}

static void buildHeatLegend()
{
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 size(ImGui::GetContentRegionAvail().x, ImGui::GetFrameHeight());
    const f32 stepX = size.x / static_cast<f32>(GpuHeatColorCount - 1u);
    ImDrawList *pDrawList = ImGui::GetWindowDrawList();
    for (u32 i = 0u; (i + 1u) < GpuHeatColorCount; i += 1u)
    {
        const u32 left = uiToSrgb(GpuHeatColors[i]);
        const u32 right = uiToSrgb(GpuHeatColors[i + 1u]);
        const f32 x = min.x + (static_cast<f32>(i) * stepX);
        pDrawList->AddRectFilledMultiColor(ImVec2(x, min.y), ImVec2(x + stepX, min.y + size.y), left, right, right,
                                           left);
    }
    uiDrawBarText(min, ImVec2(min.x + size.x, min.y + size.y), "1/4 px", "8 px");
    ImGui::Dummy(size);
    ImGui::SetItemTooltip("Screen pixels per shadow texel. Green is about one.\n"
                          "Red edges look blocky, and blue ones waste resolution.");
}

static void buildProbePanel(ShadowUi *pUi, const ShadowUiInput &input, ShadowUiSettings *pSettings)
{
    if (!uiBeginPanel("Probe"))
    {
        uiEndPanel();
        return;
    }

    u32 mode = static_cast<u32>(pUi->probeMode);
    uiBeginRow("Point");
    for (u32 i = 0u; i < ARRAY_COUNT(ProbeModeNames); i += 1u)
    {
        // Pinning needs a point, so that one is chosen in the scene.
        const bool isPinned = i == static_cast<u32>(ShadowUiProbeMode::Pinned);
        ImGui::BeginDisabled(isPinned && (pUi->probeMode != ShadowUiProbeMode::Pinned));
        if (ImGui::RadioButton(ProbeModeNames[i], mode == i))
        {
            pUi->probeMode = static_cast<ShadowUiProbeMode>(i);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
    }
    ImGui::NewLine();

    if (pUi->probeMode == ShadowUiProbeMode::Off)
    {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("Explains the shadow on any surface. Press P and point at the scene.");
        ImGui::PopTextWrapPos();
        uiEndPanel();
        return;
    }
    if (!pUi->probe.isValid || (pUi->probe.data.hasSurface == 0u))
    {
        ImGui::TextDisabled("There is no surface under the pointer.");
        uiEndPanel();
        return;
    }
    if (pUi->probeMode == ShadowUiProbeMode::Follow)
    {
        uiBeginRow("");
        ImGui::TextDisabled("Click to pin the point");
    }

    char text[96];
    const GpuShadowProbeSample &sun = pUi->probe.data.sun;
    describeSample(sun, text, sizeof(text));
    uiBeginRow("Sun");
    ImGui::TextUnformatted(text);
    if (sun.state == GpuShadowStateFiltered)
    {
        glm::dvec3 blocker(0.0);
        const GpuFloat4 &relative = pUi->probe.data.position;
        const glm::dvec3 surface = pUi->probe.cameraPosition + glm::dvec3(relative.x, relative.y, relative.z);
        uiBeginRow("Blocker");
        if (findBlocker(*pUi, input, sun, true, &blocker))
        {
            ImGui::Text("%.2f m towards the sun", glm::distance(blocker, surface));
        }
        else
        {
            ImGui::TextDisabled("None at this texel");
        }
        uiBeginRow("Texel Size");
        ImGui::Text("%.1f cm", static_cast<f64>(sun.texelSize) * 100.0);
        ImGui::SetItemTooltip("Of the sun map, measured on this surface");

        const GpuFloat4 &normal = pUi->probe.data.normal;
        const f32 sine = glm::clamp(glm::dot(glm::vec3(normal.x, normal.y, normal.z), input.sunDirection), 0.0f, 1.0f);
        const f32 angle = glm::degrees(glm::asin(sine));
        uiBeginRow("Sun Angle");
        ImGui::Text("%.1f deg%s", static_cast<f64>(angle), (angle < pSettings->sun.fadeAngle) ? ", faded" : "");
        ImGui::SetItemTooltip("Between the light and the surface. Small angles stretch texels and leak light.");
    }
    buildProbedLamps(pUi, pSettings);
    uiEndPanel();
}

static void buildProbedLamps(ShadowUi *pUi, ShadowUiSettings *pSettings)
{
    const GpuShadowProbeResult &data = pUi->probe.data;
    const u32 listedCount = glm::min(data.lampCount, GpuShadowProbeMaxLamps);
    u32 litCount = 0u;
    for (u32 i = 0u; i < listedCount; i += 1u)
    {
        litCount += (data.lamps[i].visibility > 0.0f) ? 1u : 0u;
    }
    uiBeginRow("Lamps");
    ImGui::Text("%u of %u in range arrive", litCount, data.lampCount);
    for (u32 i = 0u; i < listedCount; i += 1u)
    {
        const GpuShadowProbeSample &lamp = data.lamps[i];
        char description[64];
        char text[96];
        describeSample(lamp, description, sizeof(description));
        ImFormatString(text, sizeof(text), "Lamp %u: %s", lamp.lightIndex, description);
        uiBeginRow("");
        ImGui::PushID(static_cast<i32>(lamp.lightIndex));
        if (ImGui::Selectable(text, pUi->isLampInspectorOpen && (pSettings->inspectedLight == lamp.lightIndex)))
        {
            pSettings->inspectedLight = lamp.lightIndex;
            pUi->isLampInspectorOpen = true;
            pUi->isSelectionStale = true;
        }
        ImGui::SetItemTooltip("Click to inspect its maps.");
        ImGui::PopID();
    }
}

static void buildSunPanel(ShadowUi *pUi, const ShadowUiInput &input, ShadowUiSettings *pSettings)
{
    if (!uiBeginPanel("Sun Shadow"))
    {
        uiEndPanel();
        return;
    }

    uiCheckbox("Shadow", "Of the sun", "Enabled##sun", &pSettings->isSunShadowEnabled);
    bool isResetRequested = false;
    buildInspectorButtons("Inspect Map", &pUi->isSunInspectorOpen, &isResetRequested);
    if (isResetRequested)
    {
        pSettings->sun = SunShadowSettings{};
        pSettings->isSunDirectionCustom = false;
        pSettings->haveMapSettingsChanged = true;
    }

    const glm::vec3 &direction = input.sunDirection;
    if (!pSettings->isSunDirectionCustom)
    {
        pSettings->sunAzimuth = glm::degrees(glm::atan(direction.x, direction.z));
        pSettings->sunElevation = glm::degrees(glm::asin(glm::clamp(direction.y, -1.0f, 1.0f)));
    }
    bool hasMoved = uiSlider("Azimuth", "Direction of the sun. Reset returns to that of the scene.", "%.0f deg",
                             -180.0f, 180.0f, &pSettings->sunAzimuth);
    hasMoved = uiSlider("Elevation", "Height of the sun above the horizon. Low sunlight makes long shadows and\n"
                                     "stretches texels.", "%.0f deg", 1.0f, 89.0f, &pSettings->sunElevation) ||
               hasMoved;
    pSettings->isSunDirectionCustom = pSettings->isSunDirectionCustom || hasMoved;
    buildSunParameters(pSettings);
    uiEndPanel();
}

static void buildSunParameters(ShadowUiSettings *pSettings)
{
    SunShadowSettings *pSun = &pSettings->sun;
    u32 update = static_cast<u32>(pSun->update);
    bool hasChanged = uiCombo("Update", "When the map is rendered again.\n"
                                        "When Needed: once the camera leaves the hull.\n"
                                        "Every Frame: sharpest, but the edges crawl in motion.\n"
                                        "Never: keeps the hull, to look at it from outside.",
                              UpdateNames, ARRAY_COUNT(UpdateNames), &update);
    pSun->update = static_cast<SunShadowUpdate>(update);
    hasChanged = buildSizeCombo("Resolution", "Of the whole map. Costs memory and time for every rendering.",
                                AtlasSizeNames, AtlasSizes, ARRAY_COUNT(AtlasSizes), &pSun->atlasSize) || hasChanged;
    hasChanged = uiSlider("Hull Width", "Relative to the view. Wider hulls are kept for longer while turning,\n"
                                        "but have larger texels.", "%.2f x", 1.1f, 3.0f, &pSun->hullWidening) ||
                 hasChanged;
    hasChanged = uiSlider("Hull Margin", "How far the camera may move before the map is rendered again.", "%.2f m",
                          0.1f, 10.0f, &pSun->maxMoveDistance) || hasChanged;
    hasChanged = uiSlider("Warp", "Small values give more texels to what is close, large ones to what is far.",
                          "%.1f m", 1.0f, 40.0f, &pSun->warpDistance) || hasChanged;
    hasChanged = uiSlider("Equal Share", "Part of the map that is split equally between the planes.\n"
                                         "The rest depends on how much of the view each one covers.", "%.2f", 0.05f,
                          1.0f, &pSun->equalShare) || hasChanged;
    hasChanged = buildSizeCombo("Filter", "Texels that are averaged for soft edges", KernelNames, KernelSizes,
                                ARRAY_COUNT(KernelSizes), &pSun->kernelSize) || hasChanged;

    f32 biasMillimeters = pSun->bias * 1000.0f;
    if (uiSlider("Bias", "Too little: surfaces shadow themselves in patterns.\n"
                         "Too much: shadows detach from what casts them.", "%.1f mm", 0.0f, 50.0f, &biasMillimeters))
    {
        pSun->bias = biasMillimeters / 1000.0f;
        hasChanged = true;
    }
    hasChanged = uiSlider("Fade Angle", "Fades out sunlight that only skims a surface, where shadows leak light\n"
                                        "in the shape of saw teeth. Higher hides more of them, but darkens walls\n"
                                        "along the sun. The probe shows the angle of a surface.", "%.1f deg", 0.0f,
                          30.0f, &pSun->fadeAngle) || hasChanged;
    pSettings->haveMapSettingsChanged = pSettings->haveMapSettingsChanged || hasChanged;
}

static void buildLampPanel(ShadowUi *pUi, const ShadowUiInput &input, ShadowUiSettings *pSettings)
{
    const ShadowPass &shadows = input.pMeshPass->shadows;
    if (!uiBeginPanel("Lamp Shadows"))
    {
        uiEndPanel();
        return;
    }
    if (input.pMeshPass->lightCount == 0u)
    {
        ImGui::TextDisabled("This scene has no lamps.");
        uiEndPanel();
        return;
    }

    uiCheckbox("Shadows", "Of all point and spot lights", "Enabled##lamps", &pSettings->areLampShadowsEnabled);
    bool isResetRequested = false;
    if (buildInspectorButtons("Inspect Maps", &pUi->isLampInspectorOpen, &isResetRequested))
    {
        pUi->isSelectionStale = true;
    }
    if (isResetRequested)
    {
        pSettings->lamps = ShadowPassSettings{};
        pSettings->haveMapSettingsChanged = true;
    }
    buildLampParameters(pSettings);

    const f64 sizeBytes = static_cast<f64>(shadows.atlasExtent.x) * static_cast<f64>(shadows.atlasExtent.y) * 2.0;
    uiBeginRow("Maps");
    ImGui::Text("%u x %u, %.0f MB", input.pMeshPass->lightCount * GpuShadowFaceCount, shadows.faceSize,
                sizeBytes / BytesPerMegabyte);
    if (shadows.faceSize < pSettings->lamps.faceSize)
    {
        ImGui::SetItemTooltip("Smaller than asked for, as more would not fit into the atlas");
    }
    uiBeginRow("Rendered");
    ImGui::Text("%u times, %.1f ms", shadows.renderCount, static_cast<f64>(pUi->lampRenderNs) / NanosPerMilli);
    ImGui::SetItemTooltip("All maps at once, and only after a change");
    uiBeginRow("");
    if (ImGui::Button("Render Again", ImVec2(-FLT_MIN, 0.0f)))
    {
        pSettings->isLampRenderRequested = true;
    }
    uiEndPanel();
}

static void buildLampParameters(ShadowUiSettings *pSettings)
{
    ShadowPassSettings *pLamps = &pSettings->lamps;
    bool hasChanged = buildSizeCombo("Resolution", "Texels per axis of each of the six maps of a lamp", FaceSizeNames,
                                     FaceSizes, ARRAY_COUNT(FaceSizes), &pLamps->faceSize);
    hasChanged = uiSlider("LOD Error", "Largest simplification error of shadow casters, in texels.\n"
                                       "Larger errors render faster, but may cause false shadows.", "%.2f", 0.0f, 4.0f,
                          &pLamps->lodErrorTexels) || hasChanged;
    f32 nearPercent = pLamps->nearPlaneShare * 100.0f;
    if (uiSlider("Near Plane", "Relative to the range of a lamp. Whatever is closer casts no shadow.\n"
                               "Small values cost depth precision.", "%.2f %%", 0.2f, 10.0f, &nearPercent))
    {
        pLamps->nearPlaneShare = nearPercent / 100.0f;
        hasChanged = true;
    }
    hasChanged = buildSizeCombo("Filter", "Texels that are averaged for soft edges", KernelNames, KernelSizes,
                                ARRAY_COUNT(KernelSizes), &pLamps->kernelSize) || hasChanged;
    f32 biasMillimeters = pLamps->bias * 1000.0f;
    if (uiSlider("Bias", "Too little: surfaces shadow themselves in patterns.\n"
                         "Too much: shadows detach from what casts them.", "%.1f mm", 0.0f, 50.0f, &biasMillimeters))
    {
        pLamps->bias = biasMillimeters / 1000.0f;
        hasChanged = true;
    }
    pSettings->haveMapSettingsChanged = pSettings->haveMapSettingsChanged || hasChanged;
}

static bool buildSizeCombo(const char *pLabel, const char *pTooltip, const char *const *ppNames, const u32 *pSizes,
                           u32 sizeCount, u32 *pSize)
{
    u32 index = 0u;
    while (((index + 1u) < sizeCount) && (pSizes[index] != *pSize))
    {
        index += 1u;
    }
    const bool hasChanged = uiCombo(pLabel, pTooltip, ppNames, sizeCount, &index);
    *pSize = pSizes[index];
    return hasChanged;
}

// Returns true if the inspector has just been opened.
static bool buildInspectorButtons(const char *pOpenText, bool *pIsOpen, bool *pOutReset)
{
    uiBeginRow("");
    const f32 width = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.6f;
    const bool wasClicked = ImGui::Button(*pIsOpen ? "Close" : pOpenText, ImVec2(width, 0.0f));
    ImGui::SetItemTooltip("Opens a window with the depth that the shadows are based on.");
    ImGui::SameLine();
    *pOutReset = ImGui::Button("Reset", ImVec2(-FLT_MIN, 0.0f));
    ImGui::SetItemTooltip("Returns all parameters below to their defaults.");
    *pIsOpen = wasClicked ? !*pIsOpen : *pIsOpen;
    return wasClicked && *pIsOpen;
}

static void describeSample(const GpuShadowProbeSample &sample, char *pOutText, usize capacity)
{
    const f64 percent = static_cast<f64>(sample.visibility) * 100.0;
    if (sample.state != GpuShadowStateFiltered)
    {
        ImFormatString(pOutText, capacity, "%s, %s", (sample.visibility > 0.0f) ? "lit" : "dark",
                       StateNames[glm::min(sample.state, GpuShadowStateCount - 1u)]);
    }
    else if (sample.visibility <= 0.0f)
    {
        ImFormatString(pOutText, capacity, "in shadow");
    }
    else
    {
        ImFormatString(pOutText, capacity, (sample.visibility >= 1.0f) ? "fully lit" : "%.0f%% lit", percent);
    }
}

// Null if the probed point is out of the range of the light.
static const GpuShadowProbeSample *findLampSample(const ShadowUi &ui, u32 lightIndex)
{
    if ((ui.probeMode == ShadowUiProbeMode::Off) || !ui.probe.isValid || (ui.probe.data.hasSurface == 0u))
    {
        return nullptr;
    }

    const u32 listedCount = glm::min(ui.probe.data.lampCount, GpuShadowProbeMaxLamps);
    for (u32 i = 0u; i < listedCount; i += 1u)
    {
        if (ui.probe.data.lamps[i].lightIndex == lightIndex)
        {
            return &ui.probe.data.lamps[i];
        }
    }
    return nullptr;
}

// Finds what the texel of the probed point has recorded, if that is closer to the light than the point.
static bool findBlocker(const ShadowUi &ui, const ShadowUiInput &input, const GpuShadowProbeSample &sample, bool isSun,
                        glm::dvec3 *pOutPosition)
{
    const GpuShadowLookup &lookup = sample.lookup;
    const f64 receiverDepth = glm::max(static_cast<f64>(lookup.pointDepth),
                                       static_cast<f64>(lookup.planeDepth) +
                                           (static_cast<f64>(lookup.planeSlopeX) * static_cast<f64>(lookup.texelX)) +
                                           (static_cast<f64>(lookup.planeSlopeY) * static_cast<f64>(lookup.texelY)));
    const f64 mapDepth = static_cast<f64>(sample.mapDepth);
    if ((sample.state != GpuShadowStateFiltered) || (mapDepth <= (receiverDepth + static_cast<f64>(lookup.depthBias))))
    {
        return false;
    }

    const GpuFloat4 &relative = ui.probe.data.position;
    const glm::dvec3 surface = ui.probe.cameraPosition + glm::dvec3(relative.x, relative.y, relative.z);
    if (isSun)
    {
        const SunShadow &shadow = input.pMeshPass->sunShadow;
        if (sample.face >= shadow.hull.faceCount)
        {
            return false;
        }
        *pOutPosition = getSunTexelPosition(shadow, sample.face, glm::dvec2(static_cast<f64>(lookup.texelX),
                                                                           static_cast<f64>(lookup.texelY)), mapDepth);
    }
    else
    {
        const glm::dvec3 light = getLampPosition(input, sample.lightIndex);
        *pOutPosition = light + ((surface - light) * (static_cast<f64>(lookup.pointDepth) / mapDepth));
    }
    return true;
}

void shadowUiEndFrame(ShadowUi *pUi, const ShadowUiInput &input, ShadowUiSettings *pSettings, u32 *pShadingMode)
{
    pUi->hoveredLampTexel.isValid = false;
    pUi->hoveredSunTexel.isValid = false;
    if (input.pMeshPass->lightCount == 0u)
    {
        pUi->isLampInspectorOpen = false;
    }
    buildLampInspector(pUi, input, pSettings, pShadingMode);
    buildSunInspector(pUi, input, pSettings, pShadingMode);
    updateScenePointer(pUi, input, pSettings);
    drawScene(*pUi, input, *pSettings);
    writeProbeRequest(*pUi, pSettings);
}

// Sizes are in lines of text, which scale with the UI.
static bool beginInspector(const char *pTitle, glm::vec2 sizeInLines, glm::vec2 positionInLines, bool *pIsOpen)
{
    const f32 line = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(sizeInLines.x * line, sizeInLines.y * line), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(positionInLines.x * line, positionInLines.y * line), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(30.0f * line, 22.0f * line), ImVec2(FLT_MAX, FLT_MAX));
    return ImGui::Begin(pTitle, pIsOpen, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
}

static void buildLampInspector(ShadowUi *pUi, const ShadowUiInput &input, ShadowUiSettings *pSettings,
                               u32 *pShadingMode)
{
    if (!pUi->isLampInspectorOpen)
    {
        return;
    }

    if (beginInspector("Lamp Shadow Maps", glm::vec2(64.0f, 40.0f), glm::vec2(2.0f, 2.0f), &pUi->isLampInspectorOpen))
    {
        ImGui::BeginChild("lamps", ImVec2(16.0f * ImGui::GetFontSize(), 0.0f));
        buildLampList(pUi, input, pSettings);
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild("maps", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        buildLampDetails(pUi, input, pSettings, pShadingMode);
        ImGui::EndChild();
    }
    ImGui::End();
}

static void buildLampList(ShadowUi *pUi, const ShadowUiInput &input, ShadowUiSettings *pSettings)
{
    const bool isProbing = pUi->probeMode != ShadowUiProbeMode::Off;
    ImGui::BeginDisabled(!isProbing);
    ImGui::Checkbox("Only in reach of the probe", &pUi->listsOnlyProbedLamps);
    ImGui::EndDisabled();

    const ImGuiTableFlags flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp;
    if (!ImGui::BeginTable("list", 4, flags))
    {
        return;
    }
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Lamp");
    ImGui::TableSetupColumn("Distance");
    ImGui::TableSetupColumn("Range");
    ImGui::TableSetupColumn("Probe");
    ImGui::TableHeadersRow();
    for (u32 i = 0u; i < pUi->lampOrderCount; i += 1u)
    {
        const u32 lightIndex = pUi->lampOrder[i];
        const AssetPakLight &light = input.pMeshPass->pLights[lightIndex];
        const GpuShadowProbeSample *pSample = findLampSample(*pUi, lightIndex);
        if (isProbing && pUi->listsOnlyProbedLamps && (pSample == nullptr))
        {
            continue;
        }

        char name[16];
        ImFormatString(name, sizeof(name), "%u", lightIndex);
        const bool isSelected = lightIndex == pSettings->inspectedLight;
        const f32 peak = glm::max(glm::max(light.intensity[0], light.intensity[1]),
                                  glm::max(light.intensity[2], 0.001f));
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        uiSwatch(ImGui::ColorConvertFloat4ToU32(ImVec4(light.intensity[0] / peak, light.intensity[1] / peak,
                                                       light.intensity[2] / peak, 1.0f)));
        ImGui::SameLine();
        if (ImGui::Selectable(name, isSelected, ImGuiSelectableFlags_SpanAllColumns))
        {
            pSettings->inspectedLight = lightIndex;
        }
        if (isSelected && pUi->isSelectionStale)
        {
            ImGui::SetScrollHereY();
            pUi->isSelectionStale = false;
        }
        ImGui::TableNextColumn();
        ImGui::Text("%.1f m", getLampDistance(input, lightIndex));
        ImGui::TableNextColumn();
        ImGui::Text("%.1f m", static_cast<f64>(light.range));
        ImGui::TableNextColumn();
        if (pSample == nullptr)
        {
            ImGui::TextDisabled("-");
        }
        else
        {
            const u32 color = (pSample->visibility > 0.0f) ? UiGoodColor : UiBadColor;
            ImGui::PushStyleColor(ImGuiCol_Text, color);
            ImGui::Text("%.0f%%", static_cast<f64>(pSample->visibility) * 100.0);
            ImGui::PopStyleColor();
            ImGui::SetItemTooltip("%s", StateNames[glm::min(pSample->state, GpuShadowStateCount - 1u)]);
        }
    }
    ImGui::EndTable();
}

static void buildLampDetails(ShadowUi *pUi, const ShadowUiInput &input, ShadowUiSettings *pSettings,
                             u32 *pShadingMode)
{
    const u32 lightIndex = pSettings->inspectedLight;
    const AssetPakLight &light = input.pMeshPass->pLights[lightIndex];
    const ShadowPass &shadows = input.pMeshPass->shadows;
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Lamp %u", lightIndex);
    ImGui::SameLine();
    ImGui::TextDisabled("at %.1f, %.1f, %.1f", light.position[0], light.position[1], light.position[2]);
    ImGui::SameLine();
    if (ImGui::Button("Fly To"))
    {
        pSettings->isLampFocusRequested = true;
    }
    ImGui::SetItemTooltip("Moves the camera to the lamp. R returns to the start.");
    ImGui::SameLine();
    bool isShown = *pShadingMode == GpuShadingModeLampShadow;
    if (ImGui::Checkbox("Show in Scene", &isShown))
    {
        *pShadingMode = isShown ? GpuShadingModeLampShadow : GpuShadingModeLit;
    }
    ImGui::SetItemTooltip("Shows where the light of this lamp arrives.");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-FLT_MIN);
    f32 viewDistance = pUi->lampViewShare * light.range;
    if (ImGui::SliderFloat("##contrast", &viewDistance, light.range * 0.05f, light.range, "Colors up to %.1f m",
                           ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoInput))
    {
        pUi->lampViewShare = viewDistance / light.range;
    }

    if (!pSettings->areLampShadowsEnabled || (shadows.pAtlas == nullptr))
    {
        ImGui::TextDisabled("Shadows of lamps are switched off.");
        return;
    }
    const f32 magnifierHeight = 11.0f * ImGui::GetFontSize();
    buildLampCross(pUi, input, lightIndex, ImGui::GetContentRegionAvail().y - magnifierHeight);
    const GpuShadowProbeSample *pSample = findLampSample(*pUi, lightIndex);
    buildMagnifier(pUi, pSample, (pSample != nullptr) ? CubeFaceViews[pSample->face].pName : "");
}

static void buildLampCross(ShadowUi *pUi, const ShadowUiInput &input, u32 lightIndex, f32 height)
{
    const ShadowPass &shadows = input.pMeshPass->shadows;
    const AssetPakLight &light = input.pMeshPass->pLights[lightIndex];
    const glm::dvec2 atlasExtent = glm::dvec2(shadows.atlasExtent);
    GpuDebugUiMapView mapView = makeMapView(GpuMapViewLampDistance, shadows.pAtlas, shadows.atlasExtent);
    mapView.rangeEnd = light.range * pUi->lampViewShare;
    mapView.faceSize = static_cast<f32>(shadows.faceSize);
    mapView.faceScale = 1.0f - (static_cast<f32>(2u * GpuShadowBorderTexels) / mapView.faceSize);
    mapView.nearPlaneDistance = light.range * shadows.settings.nearPlaneShare;
    const ImTextureID texture = addMapView(pUi, mapView);

    const CanvasView view = beginCanvas("cross", height, glm::dvec2(CrossColumns, CrossRows), &pUi->lampCanvas);
    ImDrawList *pDrawList = ImGui::GetWindowDrawList();
    for (u32 i = 0u; i < GpuShadowFaceCount; i += 1u)
    {
        const CubeFaceView &face = CubeFaceViews[i];
        ImVec2 corners[4];
        ImVec2 texCoords[4];
        for (u32 j = 0u; j < 4u; j += 1u)
        {
            // Clockwise from the top left.
            const glm::dvec2 corner(((j == 1u) || (j == 2u)) ? 1.0 : 0.0, (j >= 2u) ? 1.0 : 0.0);
            const glm::dvec3 direction = face.forward + (face.right * ((corner.x * 2.0) - 1.0)) +
                                         (face.up * (1.0 - (corner.y * 2.0)));
            const glm::dvec2 texCoord = getLampTexel(shadows, lightIndex, i, direction) / atlasExtent;
            corners[j] = toScreen(view, glm::dvec2(face.cell) + corner);
            texCoords[j] = ImVec2(static_cast<f32>(texCoord.x), static_cast<f32>(texCoord.y));
        }
        pDrawList->AddImageQuad(texture, corners[0], corners[1], corners[2], corners[3], texCoords[0], texCoords[1],
                                texCoords[2], texCoords[3]);
        pDrawList->AddRect(corners[0], corners[2], ImGui::GetColorU32(ImGuiCol_Border));
        drawLabel(pDrawList, corners[0], UiTextColor, face.pName);

        const glm::dvec2 local = view.pointer - glm::dvec2(face.cell);
        if (view.isHovered && (glm::min(local.x, local.y) >= 0.0) && (glm::max(local.x, local.y) < 1.0))
        {
            pUi->hoveredLampTexel.direction = face.forward + (face.right * ((local.x * 2.0) - 1.0)) +
                                              (face.up * (1.0 - (local.y * 2.0)));
            pUi->hoveredLampTexel.texel = glm::uvec2(getLampTexel(shadows, lightIndex, i,
                                                                  pUi->hoveredLampTexel.direction));
            pUi->hoveredLampTexel.face = i;
            pUi->hoveredLampTexel.isValid = true;
        }
    }

    const GpuShadowProbeSample *pSample = findLampSample(*pUi, lightIndex);
    if (pSample != nullptr)
    {
        const GpuFloat4 &relative = pUi->probe.data.position;
        const glm::dvec3 toPoint = pUi->probe.cameraPosition + glm::dvec3(relative.x, relative.y, relative.z) -
                                   getLampPosition(input, lightIndex);
        const CubeFaceView &face = CubeFaceViews[findCubeFace(toPoint)];
        const glm::dvec3 direction = toPoint / glm::dot(toPoint, face.forward);
        const glm::dvec2 local((glm::dot(direction, face.right) * 0.5) + 0.5,
                               0.5 - (glm::dot(direction, face.up) * 0.5));
        drawCross(pDrawList, toScreen(view, glm::dvec2(face.cell) + local), UiMarkerColor);
    }

    const ShadowUiHoveredTexel &hovered = pUi->hoveredLampTexel;
    char text[128];
    if (hovered.isValid && pUi->hasHoveredDepth && (pUi->hoveredDepth > 0.0f))
    {
        const f64 distance = (static_cast<f64>(mapView.nearPlaneDistance) / static_cast<f64>(pUi->hoveredDepth)) *
                             glm::length(hovered.direction);
        const glm::uvec2 texel = hovered.texel % shadows.faceSize;
        ImFormatString(text, sizeof(text), "%s, texel %u, %u: %.2f m from the lamp", CubeFaceViews[hovered.face].pName,
                       texel.x, texel.y, distance);
    }
    else
    {
        ImFormatString(text, sizeof(text), "%s", hovered.isValid ? "Nothing in range" : "");
    }
    drawLabel(pDrawList, ImVec2(view.min.x, view.max.y - ImGui::GetTextLineHeightWithSpacing()), UiTextColor, text);
    endCanvas();
}

static void buildSunInspector(ShadowUi *pUi, const ShadowUiInput &input, ShadowUiSettings *pSettings,
                              u32 *pShadingMode)
{
    if (!pUi->isSunInspectorOpen)
    {
        return;
    }
    if (!beginInspector("Sun Shadow Map", glm::vec2(48.0f, 50.0f), glm::vec2(6.0f, 6.0f), &pUi->isSunInspectorOpen))
    {
        ImGui::End();
        return;
    }

    const SunShadow &shadow = input.pMeshPass->sunShadow;
    if (!pSettings->isSunShadowEnabled || (shadow.pAtlas == nullptr) || (shadow.hull.faceCount == 0u))
    {
        ImGui::TextDisabled("There is no sun shadow.");
        ImGui::End();
        return;
    }

    bool isFrozen = pSettings->sun.update == SunShadowUpdate::Never;
    if (ImGui::Checkbox("Freeze", &isFrozen))
    {
        pSettings->sun.update = isFrozen ? SunShadowUpdate::Never : SunShadowUpdate::WhenNeeded;
        pSettings->haveMapSettingsChanged = true;
        pUi->showsSunHull = pUi->showsSunHull || isFrozen;
    }
    ImGui::SetItemTooltip("Keeps the map and shows its hull in the scene, so that you can walk around it.");
    ImGui::SameLine();
    bool isShown = *pShadingMode == GpuShadingModeSunPlane;
    if (ImGui::Checkbox("Planes in Scene", &isShown))
    {
        *pShadingMode = isShown ? GpuShadingModeSunPlane : GpuShadingModeLit;
    }
    ImGui::SetItemTooltip("Colors the scene by the plane that each point is shadowed by.");
    ImGui::SameLine();
    if (ImGui::Button("Render Again"))
    {
        pSettings->isSunRenderRequested = true;
    }
    buildSunStatus(*pUi, input);

    ImGui::Checkbox("Automatic Colors", &pUi->isSunRangeAutomatic);
    ImGui::SetItemTooltip("Spreads the colors over the heights that occur in the map. Bright is closer to the sun.");
    ImGui::SameLine();
    ImGui::BeginDisabled(pUi->isSunRangeAutomatic);
    ImGui::SetNextItemWidth(-FLT_MIN);
    const f32 maxHeight = static_cast<f32>(2.0 * shadow.scene.boundsRadius);
    ImGui::DragFloatRange2("##range", &pUi->sunRangeStart, &pUi->sunRangeEnd, maxHeight * 0.001f, 0.0f, maxHeight,
                           "From %.1f m", "To %.1f m", ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoInput);
    ImGui::EndDisabled();

    const f32 magnifierHeight = 11.0f * ImGui::GetFontSize();
    buildSunMap(pUi, input, ImGui::GetContentRegionAvail().y - magnifierHeight);
    const bool isProbing = (pUi->probeMode != ShadowUiProbeMode::Off) && pUi->probe.isValid &&
                           (pUi->probe.data.hasSurface != 0u);
    const GpuShadowProbeSample &sun = pUi->probe.data.sun;
    buildMagnifier(pUi, isProbing ? &sun : nullptr, PlaneNames[input.pMeshPass->sunShadow.hull.faces[sun.face].plane]);
    ImGui::End();
}

static void buildSunStatus(const ShadowUi &ui, const ShadowUiInput &input)
{
    const SunShadow &shadow = input.pMeshPass->sunShadow;
    SunShadowView view{};
    view.cameraPosition = input.cameraPosition;
    view.relativeToClip = input.relativeToClip;
    view.sunDirection = input.sunDirection;
    const glm::dvec2 usage = sunShadowGetUsage(shadow, view);

    char text[96];
    ImFormatString(text, sizeof(text), "%.2f of %.2f m",
                   usage.x * static_cast<f64>(shadow.settings.maxMoveDistance),
                   static_cast<f64>(shadow.settings.maxMoveDistance));
    uiProgress("Camera Moved", "The map is rendered again once the bar is full.", text, static_cast<f32>(usage.x));
    if (usage.y < 1.0)
    {
        ImFormatString(text, sizeof(text), "%.0f%%", usage.y * 100.0);
    }
    else
    {
        ImFormatString(text, sizeof(text), "Outside of the map");
    }
    uiProgress("Camera Turned", "Of the way until a corner of the view leaves the hull", text,
               static_cast<f32>(usage.y));

    uiBeginRow("Last Rendered");
    ImGui::Text("%.1f s ago (%s), %.2f ms", ImGui::GetTime() - ui.lastSunRenderTime,
                ReasonNames[static_cast<u32>(shadow.reason)], static_cast<f64>(ui.sunRenderNs) / NanosPerMilli);
    ImGui::SetItemTooltip("%u times in total", shadow.renderCount);
}

static void buildSunMap(ShadowUi *pUi, const ShadowUiInput &input, f32 height)
{
    const SunShadow &shadow = input.pMeshPass->sunShadow;
    const f64 atlasSize = static_cast<f64>(shadow.settings.atlasSize);
    const CanvasView view = beginCanvas("map", height, glm::dvec2(1.0), &pUi->sunCanvas);
    ImDrawList *pDrawList = ImGui::GetWindowDrawList();
    const glm::dvec2 pointerTexel = view.pointer * atlasSize;
    for (u32 i = 0u; i < shadow.hull.faceCount; i += 1u)
    {
        const SunShadowFace &face = shadow.hull.faces[i];
        const glm::dvec4 inverseW = getSunInverseW(face);
        GpuDebugUiMapView mapView = makeMapView(GpuMapViewSunHeight, shadow.pAtlas,
                                                glm::uvec2(shadow.settings.atlasSize));
        mapView.rangeStart = pUi->sunRangeStart;
        mapView.rangeEnd = pUi->sunRangeEnd;
        mapView.metersPerDepth = static_cast<f32>(sunShadowGetMetersPerDepth(shadow));
        mapView.tile = GpuFloat4{ static_cast<f32>(face.tile.x), static_cast<f32>(face.tile.y),
                                  static_cast<f32>(face.tile.z), static_cast<f32>(face.tile.w) };
        mapView.inverseW = GpuFloat4{ static_cast<f32>(inverseW.x), static_cast<f32>(inverseW.y),
                                      static_cast<f32>(inverseW.z), static_cast<f32>(inverseW.w) };
        const glm::dvec2 first = glm::dvec2(face.tile.x, face.tile.y) / atlasSize;
        const glm::dvec2 last = first + (glm::dvec2(face.tile.z, face.tile.w) / atlasSize);
        const ImVec2 min = toScreen(view, first);
        const ImVec2 max = toScreen(view, last);
        const u32 color = uiToSrgb(GpuSunPlaneColors[face.plane]);
        pDrawList->AddImage(addMapView(pUi, mapView), min, max,
                            ImVec2(static_cast<f32>(first.x), static_cast<f32>(first.y)),
                            ImVec2(static_cast<f32>(last.x), static_cast<f32>(last.y)));
        pDrawList->AddRect(min, max, color, 0.0f, 2.0f);

        char label[64];
        ImFormatString(label, sizeof(label), "%s, %.0f%%", PlaneNames[face.plane], (face.tile.w / atlasSize) * 100.0);
        drawLabel(pDrawList, ImVec2(min.x, glm::max(min.y, view.min.y)), color, label);

        const glm::dvec2 local = pointerTexel - glm::dvec2(face.tile.x, face.tile.y);
        if (view.isHovered && (glm::min(local.x, local.y) >= 0.0) && (local.x < face.tile.z) && (local.y < face.tile.w))
        {
            pUi->hoveredSunTexel.texel = glm::uvec2(pointerTexel);
            pUi->hoveredSunTexel.face = i;
            pUi->hoveredSunTexel.isValid = true;
        }
    }

    const GpuShadowProbeSample &sun = pUi->probe.data.sun;
    if ((pUi->probeMode != ShadowUiProbeMode::Off) && pUi->probe.isValid && (pUi->probe.data.hasSurface != 0u) &&
        (sun.state == GpuShadowStateFiltered))
    {
        const glm::dvec2 texel(static_cast<f64>(sun.lookup.tileX) + static_cast<f64>(sun.lookup.texelX),
                               static_cast<f64>(sun.lookup.tileY) + static_cast<f64>(sun.lookup.texelY));
        drawCross(pDrawList, toScreen(view, texel / atlasSize), UiMarkerColor);
    }

    const ShadowUiHoveredTexel &hovered = pUi->hoveredSunTexel;
    char text[128];
    if (hovered.isValid && pUi->hasHoveredDepth && (pUi->hoveredDepth > 0.0f))
    {
        const SunShadowFace &face = shadow.hull.faces[hovered.face];
        const glm::dvec2 texel = glm::dvec2(hovered.texel) + 0.5 - glm::dvec2(face.tile.x, face.tile.y);
        const glm::dvec3 position = getSunTexelPosition(shadow, hovered.face, texel,
                                                        static_cast<f64>(pUi->hoveredDepth));
        ImFormatString(text, sizeof(text), "%s, texel %u, %u: surface at %.1f, %.1f, %.1f", PlaneNames[face.plane],
                       static_cast<u32>(texel.x), static_cast<u32>(texel.y), position.x, position.y, position.z);
    }
    else
    {
        ImFormatString(text, sizeof(text), "%s", hovered.isValid ? "Nothing in the way of the sun" : "");
    }
    drawLabel(pDrawList, ImVec2(view.min.x, view.max.y - ImGui::GetTextLineHeightWithSpacing()), UiTextColor, text);
    endCanvas();
}

// The texels around the probed point, as the filter sees them.
static void buildMagnifier(ShadowUi *pUi, const GpuShadowProbeSample *pSample, const char *pFaceName)
{
    if ((pSample == nullptr) || (pSample->state != GpuShadowStateFiltered))
    {
        ImGui::PushTextWrapPos(0.0f);
        if (pSample != nullptr)
        {
            char text[64];
            describeSample(*pSample, text, sizeof(text));
            ImGui::TextDisabled("The probed point is %s, so the map does not matter.", text);
        }
        else if (pUi->probeMode == ShadowUiProbeMode::Off)
        {
            ImGui::TextDisabled("Press P and point at the scene to see which texels shadow a surface.\n"
                                "Scroll to zoom, drag to move, double-click to fit.");
        }
        else
        {
            ImGui::TextDisabled("There is no probed point within range.");
        }
        ImGui::PopTextWrapPos();
        return;
    }

    const GpuShadowLookup &lookup = pSample->lookup;
    GpuDebugUiMapView mapView{};
    mapView.mode = GpuMapViewCompare;
    mapView.lookup = lookup;
    const ImTextureID texture = addMapView(pUi, mapView);
    const glm::vec2 atlasSize(lookup.atlasWidth, lookup.atlasHeight);
    const glm::vec2 texel(lookup.tileX + lookup.texelX, lookup.tileY + lookup.texelY);
    const glm::vec2 first = glm::floor(texel) - static_cast<f32>(MagnifierTexels / 2u);
    const glm::vec2 last = first + static_cast<f32>(MagnifierTexels);

    const f32 size = ImGui::GetContentRegionAvail().y;
    const f32 pixelsPerTexel = size / static_cast<f32>(MagnifierTexels);
    const ImVec2 min = ImGui::GetCursorScreenPos();
    ImDrawList *pDrawList = ImGui::GetWindowDrawList();
    pDrawList->AddImage(texture, min, ImVec2(min.x + size, min.y + size),
                        ImVec2(first.x / atlasSize.x, first.y / atlasSize.y),
                        ImVec2(last.x / atlasSize.x, last.y / atlasSize.y));
    const ImVec2 point(min.x + ((texel.x - first.x) * pixelsPerTexel), min.y + ((texel.y - first.y) * pixelsPerTexel));
    const f32 halfKernel = static_cast<f32>(lookup.kernelSize) * 0.5f * pixelsPerTexel;
    pDrawList->AddRect(ImVec2(point.x - halfKernel, point.y - halfKernel),
                       ImVec2(point.x + halfKernel, point.y + halfKernel), UiMarkerColor, 0.0f, 2.0f);
    drawCross(pDrawList, point, UiMarkerColor);
    ImGui::Dummy(ImVec2(size, size));
    ImGui::SetItemTooltip("Texels around the probed point, compared with its depth exactly as in the image.\n"
                          "The square is what the filter averages.");

    ImGui::SameLine();
    ImGui::BeginGroup();
    char text[64];
    describeSample(*pSample, text, sizeof(text));
    ImGui::Text("Probed point: %s", text);
    ImGui::TextDisabled("%s, texel %.1f, %.1f", pFaceName, static_cast<f64>(lookup.texelX),
                        static_cast<f64>(lookup.texelY));
    ImGui::TextDisabled("%.1f cm per texel on the surface", static_cast<f64>(pSample->texelSize) * 100.0);
    uiSwatch(uiToSrgb(0xFF808C8Cu));
    ImGui::SameLine();
    ImGui::TextDisabled("Lets light through");
    uiSwatch(uiToSrgb(0xFF050829u));
    ImGui::SameLine();
    ImGui::TextDisabled("Shadows the point");
    ImGui::EndGroup();
}

// Scrolling zooms towards the pointer, and dragging moves the content.
static CanvasView beginCanvas(const char *pId, f32 height, glm::dvec2 contentSize, ShadowUiCanvas *pCanvas)
{
    const ImVec2 size(glm::max(ImGui::GetContentRegionAvail().x, 1.0f), glm::max(height, 1.0f));
    CanvasView view{};
    view.min = ImGui::GetCursorScreenPos();
    view.max = ImVec2(view.min.x + size.x, view.min.y + size.y);
    ImGui::InvisibleButton(pId, size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                                          ImGuiButtonFlags_MouseButtonMiddle);
    view.isHovered = ImGui::IsItemHovered();

    const ImGuiIO &io = ImGui::GetIO();
    const glm::dvec2 middle(static_cast<f64>(view.min.x + view.max.x) * 0.5,
                            static_cast<f64>(view.min.y + view.max.y) * 0.5);
    const glm::dvec2 pointer(static_cast<f64>(io.MousePos.x), static_cast<f64>(io.MousePos.y));
    const f64 fitScale = glm::min(static_cast<f64>(size.x) / contentSize.x, static_cast<f64>(size.y) / contentSize.y);
    if (ImGui::IsItemActive())
    {
        const glm::dvec2 delta(static_cast<f64>(io.MouseDelta.x), static_cast<f64>(io.MouseDelta.y));
        pCanvas->center -= delta / (contentSize * fitScale * pCanvas->zoom);
    }
    if (view.isHovered && (io.MouseWheel != 0.0f))
    {
        const glm::dvec2 offset = (pointer - middle) / (contentSize * fitScale);
        const f64 zoom = glm::clamp(pCanvas->zoom * glm::pow(ZoomPerNotch, static_cast<f64>(io.MouseWheel)), 1.0,
                                    MaxCanvasZoom);
        pCanvas->center += offset * ((1.0 / pCanvas->zoom) - (1.0 / zoom));
        pCanvas->zoom = zoom;
    }
    if (view.isHovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
    {
        *pCanvas = ShadowUiCanvas{};
    }
    pCanvas->center = glm::clamp(pCanvas->center, glm::dvec2(0.0), glm::dvec2(1.0));

    view.scale = fitScale * pCanvas->zoom;
    view.origin = middle - (pCanvas->center * contentSize * view.scale);
    view.pointer = (pointer - view.origin) / view.scale;
    ImGui::GetWindowDrawList()->PushClipRect(view.min, view.max, true);
    ImGui::GetWindowDrawList()->AddRectFilled(view.min, view.max, UiTrackColor);
    return view;
}

static void endCanvas()
{
    ImGui::GetWindowDrawList()->PopClipRect();
}

static ImVec2 toScreen(const CanvasView &view, glm::dvec2 content)
{
    const glm::dvec2 position = view.origin + (content * view.scale);
    return ImVec2(static_cast<f32>(position.x), static_cast<f32>(position.y));
}

static void drawCross(ImDrawList *pDrawList, ImVec2 position, u32 color)
{
    const f32 length = ImGui::GetFontSize() * 0.6f;
    const f32 gap = length * 0.3f;
    for (u32 i = 0u; i < 2u; i += 1u)
    {
        const u32 lineColor = (i == 0u) ? IM_COL32(0x00, 0x00, 0x00, 0xFF) : color;
        const f32 thickness = ImGui::GetFontSize() * ((i == 0u) ? 0.25f : 0.1f);
        pDrawList->AddLine(ImVec2(position.x - length, position.y), ImVec2(position.x - gap, position.y), lineColor,
                           thickness);
        pDrawList->AddLine(ImVec2(position.x + gap, position.y), ImVec2(position.x + length, position.y), lineColor,
                           thickness);
        pDrawList->AddLine(ImVec2(position.x, position.y - length), ImVec2(position.x, position.y - gap), lineColor,
                           thickness);
        pDrawList->AddLine(ImVec2(position.x, position.y + gap), ImVec2(position.x, position.y + length), lineColor,
                           thickness);
    }
}

// Text on a dark background, which stays readable on any image.
static void drawLabel(ImDrawList *pDrawList, ImVec2 position, u32 color, const char *pText)
{
    if (pText[0] == '\0')
    {
        return;
    }

    const ImVec2 padding = ImGui::GetStyle().FramePadding;
    const ImVec2 textSize = ImGui::CalcTextSize(pText);
    pDrawList->AddRectFilled(position, ImVec2(position.x + textSize.x + (padding.x * 2.0f), position.y + textSize.y),
                             IM_COL32(0x00, 0x00, 0x00, 0xB0));
    pDrawList->AddText(ImVec2(position.x + padding.x, position.y), color, pText);
}

static ImTextureID addMapView(ShadowUi *pUi, const GpuDebugUiMapView &view)
{
    ASSERT(pUi->mapViewCount < ShadowUiMaxMapViews);
    const u32 index = pUi->mapViewCount;
    pUi->mapViews[index] = view;
    pUi->mapViewCount += 1u;
    return ShadowUiFirstMapViewId + index;
}

static GpuDebugUiMapView makeMapView(u32 mode, const GfxRenderView *pAtlas, glm::uvec2 atlasExtent)
{
    GpuDebugUiMapView view{};
    view.mode = mode;
    view.lookup.textureIndex = gfxGetSampledIndex(pAtlas);
    view.lookup.atlasWidth = static_cast<f32>(atlasExtent.x);
    view.lookup.atlasHeight = static_cast<f32>(atlasExtent.y);
    return view;
}

// Must match shadowCommon.slang.
static glm::dvec2 getLampTexel(const ShadowPass &pass, u32 lightIndex, u32 face, const glm::dvec3 &direction)
{
    const u32 axis = face / 2u;
    const glm::dvec3 rotated = (axis == 0u) ? glm::dvec3(direction.y, direction.z, direction.x)
                                            : ((axis == 1u) ? glm::dvec3(direction.z, direction.x, direction.y)
                                                            : direction);
    const f64 faceSize = static_cast<f64>(pass.faceSize);
    const f64 scale = 1.0 - (static_cast<f64>(2u * GpuShadowBorderTexels) / faceSize);
    const u32 facesPerRow = pass.atlasExtent.x / pass.faceSize;
    const u32 index = (lightIndex * GpuShadowFaceCount) + face;
    const glm::dvec2 origin = glm::dvec2(glm::uvec2(index % facesPerRow, index / facesPerRow) * pass.faceSize);
    return origin + ((((glm::dvec2(rotated.x, rotated.y) / glm::abs(rotated.z)) * (scale * 0.5)) + 0.5) * faceSize);
}

static u32 findCubeFace(const glm::dvec3 &direction)
{
    u32 nearest = 0u;
    for (u32 i = 1u; i < GpuShadowFaceCount; i += 1u)
    {
        const bool isNearer = glm::dot(direction, CubeFaceViews[i].forward) >
                              glm::dot(direction, CubeFaceViews[nearest].forward);
        nearest = isNearer ? i : nearest;
    }
    return nearest;
}

static glm::dvec3 getLampPosition(const ShadowUiInput &input, u32 lightIndex)
{
    const AssetPakLight &light = input.pMeshPass->pLights[lightIndex];
    return glm::dvec3(light.position[0], light.position[1], light.position[2]);
}

// The texel is relative to the first one of the face.
static glm::dvec3 getSunTexelPosition(const SunShadow &shadow, u32 face, glm::dvec2 texel, f64 depth)
{
    const SunShadowFace &sunFace = shadow.hull.faces[face];
    const glm::dvec2 ndc = ((texel / glm::dvec2(sunFace.tile.z, sunFace.tile.w)) * 2.0) - 1.0;
    const glm::dvec4 position = glm::inverse(glm::transpose(sunFace.clipRows)) * glm::dvec4(ndc, depth, 1.0);
    return shadow.hull.cameraPosition + (glm::dvec3(position) / position.w);
}

// See GpuDebugUiMapView. This does not depend on the camera, as it is the same for all positions along the sunlight.
static glm::dvec4 getSunInverseW(const SunShadowFace &face)
{
    const glm::dmat4 clipToRelative = glm::inverse(glm::transpose(face.clipRows));
    return glm::dvec4(clipToRelative[0].w, clipToRelative[1].w, clipToRelative[2].w, clipToRelative[3].w);
}

// Where the surface is that the hovered texel has recorded.
static bool findHoveredPosition(const ShadowUi &ui, const ShadowUiInput &input, const ShadowUiSettings &settings,
                                glm::dvec3 *pOutPosition)
{
    if (!ui.hasHoveredDepth || (ui.hoveredDepth <= 0.0f))
    {
        return false;
    }

    const f64 depth = static_cast<f64>(ui.hoveredDepth);
    if (ui.hoveredLampTexel.isValid)
    {
        const AssetPakLight &light = input.pMeshPass->pLights[settings.inspectedLight];
        const f64 nearPlaneDistance = static_cast<f64>(light.range) *
                                      static_cast<f64>(input.pMeshPass->shadows.settings.nearPlaneShare);
        *pOutPosition = getLampPosition(input, settings.inspectedLight) +
                        (ui.hoveredLampTexel.direction * (nearPlaneDistance / depth));
        return true;
    }
    if (ui.hoveredSunTexel.isValid)
    {
        const SunShadow &shadow = input.pMeshPass->sunShadow;
        const SunShadowFace &face = shadow.hull.faces[ui.hoveredSunTexel.face];
        const glm::dvec2 texel = glm::dvec2(ui.hoveredSunTexel.texel) + 0.5 - glm::dvec2(face.tile.x, face.tile.y);
        *pOutPosition = getSunTexelPosition(shadow, ui.hoveredSunTexel.face, texel, depth);
        return true;
    }
    return false;
}

// Handles the pointer while it is over the scene. Clicks are told apart from drags, which move the camera.
static void updateScenePointer(ShadowUi *pUi, const ShadowUiInput &input, ShadowUiSettings *pSettings)
{
    const ImGuiIO &io = ImGui::GetIO();
    const bool isOverScene = !io.WantCaptureMouse && ImGui::IsMousePosValid() && (io.MousePos.x >= 0.0f) &&
                             (io.MousePos.y >= 0.0f) && (io.MousePos.x < io.DisplaySize.x) &&
                             (io.MousePos.y < io.DisplaySize.y);
    if (!isOverScene)
    {
        return;
    }

    const f32 clickDistance = ClickDistance * (ImGui::GetFontSize() / 15.0f);
    const bool isClicked = ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
                           (io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] < (clickDistance * clickDistance));
    if (pUi->showsLampMarkers || pUi->isLampInspectorOpen)
    {
        const f32 radius = ImGui::GetFontSize() * 0.7f;
        for (u32 i = 0u; i < pUi->lampOrderCount; i += 1u)
        {
            const u32 lightIndex = pUi->lampOrder[i];
            ImVec2 position;
            if (!projectToScreen(input, getLampPosition(input, lightIndex), &position) ||
                (ImLengthSqr(ImVec2(position.x - io.MousePos.x, position.y - io.MousePos.y)) > (radius * radius)))
            {
                continue;
            }

            ImGui::SetTooltip("Lamp %u, %.1f m away. Click to inspect.", lightIndex,
                              getLampDistance(input, lightIndex));
            if (isClicked)
            {
                pSettings->inspectedLight = lightIndex;
                pUi->isLampInspectorOpen = true;
                pUi->isSelectionStale = true;
            }
            return;
        }
    }

    if (pUi->probeMode == ShadowUiProbeMode::Off)
    {
        return;
    }
    // A click keeps its pixel until the answer has arrived.
    if (isClicked || ((pUi->probeMode == ShadowUiProbeMode::Follow) && !pUi->isPinPending))
    {
        pUi->probePixel = glm::uvec2(static_cast<u32>(io.MousePos.x), static_cast<u32>(io.MousePos.y));
        pUi->isPinPending = isClicked;
    }
}

static void drawScene(const ShadowUi &ui, const ShadowUiInput &input, const ShadowUiSettings &settings)
{
    if (ui.showsSunHull && settings.isSunShadowEnabled && (input.pMeshPass->sunShadow.hull.faceCount > 0u))
    {
        drawSunHull(input);
    }
    if ((ui.showsLampMarkers || ui.isLampInspectorOpen) && (input.pMeshPass->lightCount > 0u))
    {
        drawLampMarkers(ui, input, settings);
    }
    if ((ui.probeMode != ShadowUiProbeMode::Off) && ui.probe.isValid && (ui.probe.data.hasSurface != 0u))
    {
        drawProbe(ui, input, settings);
    }

    glm::dvec3 hoveredPosition(0.0);
    ImVec2 screenPosition;
    if (findHoveredPosition(ui, input, settings, &hoveredPosition) &&
        projectToScreen(input, hoveredPosition, &screenPosition))
    {
        ImDrawList *pDrawList = ImGui::GetBackgroundDrawList();
        drawCross(pDrawList, screenPosition, UiGraphLineColor);
        drawLabel(pDrawList, ImVec2(screenPosition.x + ImGui::GetFontSize(), screenPosition.y), UiGraphLineColor,
                  "Hovered texel");
    }
}

static void drawLampMarkers(const ShadowUi &ui, const ShadowUiInput &input, const ShadowUiSettings &settings)
{
    const f32 radius = ImGui::GetFontSize() * 0.3f;
    ImDrawList *pDrawList = ImGui::GetBackgroundDrawList();
    for (u32 i = ui.lampOrderCount; i > 0u; i -= 1u)
    {
        const u32 lightIndex = ui.lampOrder[i - 1u];
        const bool isSelected = lightIndex == settings.inspectedLight;
        ImVec2 position;
        if ((!ui.showsLampMarkers && !isSelected) ||
            !projectToScreen(input, getLampPosition(input, lightIndex), &position))
        {
            continue;
        }

        pDrawList->AddCircleFilled(position, radius * (isSelected ? 1.8f : 1.3f), IM_COL32(0x00, 0x00, 0x00, 0xC0));
        pDrawList->AddCircleFilled(position, radius, isSelected ? UiMarkerColor : UiDimTextColor);
        if (isSelected)
        {
            char name[16];
            ImFormatString(name, sizeof(name), "Lamp %u", lightIndex);
            drawLabel(pDrawList, ImVec2(position.x + ImGui::GetFontSize(), position.y), UiMarkerColor, name);
        }
    }
    drawSphere(input, getLampPosition(input, settings.inspectedLight),
               static_cast<f64>(input.pMeshPass->pLights[settings.inspectedLight].range),
               IM_COL32(0xFF, 0xD0, 0x50, 0x70));
}

static void drawSphere(const ShadowUiInput &input, const glm::dvec3 &center, f64 radius, u32 color)
{
    for (u32 axis = 0u; axis < 3u; axis += 1u)
    {
        glm::dvec3 previous(0.0);
        for (u32 i = 0u; i <= CircleSegments; i += 1u)
        {
            const f64 angle = (static_cast<f64>(i) * glm::two_pi<f64>()) / CircleSegments;
            glm::dvec3 offset(0.0);
            offset[static_cast<glm::length_t>((axis + 1u) % 3u)] = glm::cos(angle) * radius;
            offset[static_cast<glm::length_t>((axis + 2u) % 3u)] = glm::sin(angle) * radius;
            if (i > 0u)
            {
                drawWorldLine(input, previous, center + offset, color, 1.0f);
            }
            previous = center + offset;
        }
    }
}

// Planes that have a part of the map are drawn in their color, the others in gray.
static void drawSunHull(const ShadowUiInput &input)
{
    const SunShadow &shadow = input.pMeshPass->sunShadow;
    const SunShadowHull &hull = shadow.hull;
    u32 colors[GpuSunShadowMaxFaces] = { UiDimTextColor, UiDimTextColor, UiDimTextColor, UiDimTextColor,
                                         UiDimTextColor };
    for (u32 i = 0u; i < hull.faceCount; i += 1u)
    {
        colors[hull.faces[i].plane] = uiToSrgb(GpuSunPlaneColors[hull.faces[i].plane]);
    }

    // Corners in the order bottom right, bottom left, top left, top right. The down axis points to the bottom.
    const f64 warpDistance = static_cast<f64>(shadow.settings.warpDistance);
    const f64 maxMoveDistance = static_cast<f64>(shadow.settings.maxMoveDistance);
    const f64 lengths[2] = { 0.0, glm::min(hull.length, MaxDrawnHullLength) };
    glm::dvec3 corners[2][4];
    for (u32 i = 0u; i < 2u; i += 1u)
    {
        const glm::dvec3 center = hull.cameraPosition + (hull.forward * (lengths[i] - maxMoveDistance));
        for (u32 j = 0u; j < 4u; j += 1u)
        {
            const f64 x = ((j == 0u) || (j == 3u)) ? 1.0 : -1.0;
            const f64 y = (j < 2u) ? 1.0 : -1.0;
            const f64 distance = lengths[i] + warpDistance;
            corners[i][j] = center + (hull.right * (x * hull.tanHalfWidth * distance)) +
                            (hull.down * (y * hull.tanHalfHeight * distance));
        }
    }

    static constexpr u32 EdgePlanes[4] = { 2u, 1u, 3u, 0u }; // Bottom, left, top, right.
    for (u32 i = 0u; i < 4u; i += 1u)
    {
        const u32 next = (i + 1u) % 4u;
        drawWorldLine(input, corners[0][i], corners[0][next], colors[EdgePlanes[i]], 3.0f);
        drawWorldLine(input, corners[1][i], corners[1][next], colors[EdgePlanes[i]], 3.0f);
        drawWorldLine(input, corners[0][i], corners[1][i], UiDimTextColor, 1.5f);
    }
    drawWorldLine(input, corners[0][0], corners[0][2], colors[4], 1.5f);
    drawWorldLine(input, corners[0][1], corners[0][3], colors[4], 1.5f);

    ImVec2 position;
    if ((glm::distance(hull.cameraPosition, input.cameraPosition) > maxMoveDistance) &&
        projectToScreen(input, hull.cameraPosition, &position))
    {
        ImDrawList *pDrawList = ImGui::GetBackgroundDrawList();
        drawCross(pDrawList, position, UiTextColor);
        drawLabel(pDrawList, ImVec2(position.x + ImGui::GetFontSize(), position.y), UiTextColor, "Camera of the hull");
    }
}

static void drawProbe(const ShadowUi &ui, const ShadowUiInput &input, const ShadowUiSettings &settings)
{
    const GpuFloat4 &relative = ui.probe.data.position;
    const GpuFloat4 &normal = ui.probe.data.normal;
    const glm::dvec3 surface = ui.probe.cameraPosition + glm::dvec3(relative.x, relative.y, relative.z);
    const f64 normalLength = 0.05 * glm::distance(surface, input.cameraPosition);
    drawWorldLine(input, surface, surface + (glm::dvec3(normal.x, normal.y, normal.z) * normalLength), UiMarkerColor,
                  2.0f);
    drawLightPath(ui, input, ui.probe.data.sun, true, surface);
    const GpuShadowProbeSample *pLamp = findLampSample(ui, settings.inspectedLight);
    if (ui.isLampInspectorOpen && (pLamp != nullptr))
    {
        drawLightPath(ui, input, *pLamp, false, surface);
    }

    ImVec2 position;
    if (projectToScreen(input, surface, &position))
    {
        drawCross(ImGui::GetBackgroundDrawList(), position, UiMarkerColor);
    }
}

// A line from the surface towards the light, which ends at what blocks it.
static void drawLightPath(const ShadowUi &ui, const ShadowUiInput &input, const GpuShadowProbeSample &sample,
                          bool isSun, const glm::dvec3 &surface)
{
    if (sample.state != GpuShadowStateFiltered)
    {
        return;
    }

    const glm::dvec3 toSun = glm::dvec3(input.sunDirection) * input.pMeshPass->sunShadow.scene.boundsRadius;
    const glm::dvec3 light = isSun ? (surface + toSun) : getLampPosition(input, sample.lightIndex);
    glm::dvec3 blocker(0.0);
    if (!findBlocker(ui, input, sample, isSun, &blocker))
    {
        drawWorldLine(input, surface, light, UiGoodColor, 2.0f);
        return;
    }

    drawWorldLine(input, surface, blocker, UiBadColor, 2.0f);
    ImVec2 position;
    if (projectToScreen(input, blocker, &position))
    {
        ImDrawList *pDrawList = ImGui::GetBackgroundDrawList();
        drawCross(pDrawList, position, UiBadColor);
        drawLabel(pDrawList, ImVec2(position.x + ImGui::GetFontSize(), position.y), UiBadColor,
                  isSun ? "Blocks the sun" : "Blocks the lamp");
    }
}

static void drawWorldLine(const ShadowUiInput &input, const glm::dvec3 &start, const glm::dvec3 &end, u32 color,
                          f32 thickness)
{
    const f64 minDepth = static_cast<f64>(MinMarkerDepth);
    glm::dvec4 first = toClip(input, start);
    glm::dvec4 last = toClip(input, end);
    if ((first.w < minDepth) && (last.w < minDepth))
    {
        return;
    }

    // Cuts off what is behind the camera.
    if (first.w < minDepth)
    {
        first = glm::mix(first, last, (minDepth - first.w) / (last.w - first.w));
    }
    if (last.w < minDepth)
    {
        last = glm::mix(last, first, (minDepth - last.w) / (first.w - last.w));
    }
    ImGui::GetBackgroundDrawList()->AddLine(clipToScreen(input, first), clipToScreen(input, last), color,
                                            thickness * (ImGui::GetFontSize() / 15.0f));
}

// Returns false for positions behind the camera.
static bool projectToScreen(const ShadowUiInput &input, const glm::dvec3 &position, ImVec2 *pOutPosition)
{
    const glm::dvec4 clip = toClip(input, position);
    if (clip.w < static_cast<f64>(MinMarkerDepth))
    {
        return false;
    }
    *pOutPosition = clipToScreen(input, clip);
    return true;
}

static glm::dvec4 toClip(const ShadowUiInput &input, const glm::dvec3 &position)
{
    return glm::dmat4(input.relativeToClip) * glm::dvec4(position - input.cameraPosition, 1.0);
}

static ImVec2 clipToScreen(const ShadowUiInput &input, const glm::dvec4 &clip)
{
    const glm::dvec2 ndc = glm::dvec2(clip) / clip.w;
    const glm::dvec2 position = ((ndc * 0.5) + 0.5) * glm::dvec2(input.screenExtent);
    return ImVec2(static_cast<f32>(position.x), static_cast<f32>(position.y));
}

static void writeProbeRequest(const ShadowUi &ui, ShadowUiSettings *pSettings)
{
    ShadowProbeRequest request{};
    request.hasPixel = (ui.probeMode == ShadowUiProbeMode::Follow) || ui.isPinPending;
    request.pixel = ui.probePixel;
    request.hasReceiver = (ui.probeMode == ShadowUiProbeMode::Pinned) && !request.hasPixel;
    request.receiverPosition = ui.pinnedPosition;
    request.receiverNormal = ui.pinnedNormal;
    request.hasMapTexel = ui.hoveredLampTexel.isValid || ui.hoveredSunTexel.isValid;
    request.map = ui.hoveredSunTexel.isValid ? ShadowMapKind::Sun : ShadowMapKind::Lamps;
    request.mapTexel = ui.hoveredSunTexel.isValid ? ui.hoveredSunTexel.texel : ui.hoveredLampTexel.texel;
    request.needsSunRange = ui.isSunInspectorOpen && ui.isSunRangeAutomatic;
    pSettings->probeRequest = request;
    pSettings->hasProbeRequest = request.hasPixel || request.hasReceiver || request.hasMapTexel ||
                                 request.needsSunRange;
}
