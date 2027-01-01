#pragma once

#include "runtime/src/meshPass.h"
#include "runtime/src/shadowPass.h"
#include "runtime/src/shadowProbe.h"
#include "runtime/src/sunShadow.h"
#include "shared/baseTypes.h"
#include "shared/gpuAbi.h"

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>


// ImGui textures with this id and above are map views of ShadowUi.
constexpr u64 ShadowUiFirstMapViewId = 1000ull;
constexpr u32 ShadowUiMaxMapViews = 16u;

// Everything the UI can change. Set to the current values by the caller.
struct ShadowUiSettings
{
    ShadowPassSettings lamps{};
    SunShadowSettings sun{};
    f32 sunAzimuth = 0.0f; // Degrees, only used if the direction is custom.
    f32 sunElevation = 45.0f;
    u32 inspectedLight = 0u;
    bool areLampShadowsEnabled = true;
    bool isSunShadowEnabled = true;
    bool isSunDirectionCustom = false;

    // Requests to the caller, which resets them.
    bool haveMapSettingsChanged = false; // Of lamps or sun.
    bool isLampRenderRequested = false;
    bool isSunRenderRequested = false;
    bool isLampFocusRequested = false; // Moves the camera to the inspected light.
    bool hasProbeRequest = false;
    ShadowProbeRequest probeRequest{};
};

struct ShadowUiInput
{
    const MeshPass *pMeshPass;
    const ShadowProbeResult *pProbeResult; // Of the latest finished frame.
    glm::dvec3 cameraPosition; // Of the frame that the UI will be drawn over.
    glm::mat4 relativeToClip;
    glm::uvec2 screenExtent;
    glm::vec3 sunDirection; // Towards the sun.
    u64 lampRenderNs; // GPU times of the latest finished frame.
    u64 sunRenderNs;
};

enum class ShadowUiProbeMode : u32
{
    Off = 0u,
    Follow = 1u, // The surface under the pointer.
    Pinned = 2u, // A fixed point.
    Count = 3u
};

// Part of a map that an inspector shows.
struct ShadowUiCanvas
{
    glm::dvec2 center{ 0.5 }; // Relative to the size of the content.
    f64 zoom = 1.0; // 1 shows everything.
};

struct ShadowUiHoveredTexel
{
    glm::uvec2 texel; // On the atlas.
    glm::dvec3 direction; // Lamps: from the light, with a length of 1 along the axis of the face.
    u32 face; // Lamps: of the cube. Sun: of the hull.
    bool isValid;
};

// Debugging tools for shadows: a tab of the sidebar, an inspector window for the maps of the lamps and one for that of
// the sun, a probe that explains the shadows on a single point, and markers in the scene that connect all of them.
struct ShadowUi
{
    DISALLOW_COPY_AND_MOVE(ShadowUi);

    ShadowUi() = default;

    // Windows.
    bool isTabRequested = false;
    bool isLampInspectorOpen = false;
    bool isSunInspectorOpen = false;
    bool isSelectionStale = false; // The list has to scroll to the inspected light.
    bool listsOnlyProbedLamps = false;
    bool showsLampMarkers = false;
    bool showsSunHull = false;
    bool isSunRangeAutomatic = true;
    f32 lampViewShare = 1.0f; // Of the range of the light that the colors cover.
    f32 sunRangeStart = 0.0f; // In meters.
    f32 sunRangeEnd = 100.0f;
    ShadowUiCanvas lampCanvas{};
    ShadowUiCanvas sunCanvas{};
    u16 lampOrder[MeshPassMaxLights]{}; // Kept sorted from frame to frame.
    u32 lampOrderCount = 0u;

    // Probe.
    ShadowUiProbeMode probeMode = ShadowUiProbeMode::Off;
    ShadowProbeResult probe{}; // Latest answer about a surface.
    glm::dvec3 pinnedPosition{ 0.0 };
    glm::vec3 pinnedNormal{ 0.0f };
    glm::uvec2 probePixel{ 0u };
    bool isPinPending = false; // Pins the next answer for probePixel.
    ShadowUiHoveredTexel hoveredLampTexel{};
    ShadowUiHoveredTexel hoveredSunTexel{};
    f32 hoveredDepth = 0.0f; // Of the texel asked for last.
    bool hasHoveredDepth = false;

    // Last rendering of the maps, for the status.
    u64 lampRenderNs = 0u;
    u64 sunRenderNs = 0u;
    u32 sunRenderCount = 0u;
    f64 lastSunRenderTime = 0.0;

    GpuDebugUiMapView mapViews[ShadowUiMaxMapViews]{}; // Of the current frame, for the shader.
    u32 mapViewCount = 0u;
};

// Switches the probe on or off, like its shortcut does.
void shadowUiToggleProbe(ShadowUi *pUi);

// Call once per frame in this order, between the start and the end of an ImGui frame. The tab is optional.
void shadowUiBeginFrame(ShadowUi *pUi, const ShadowUiInput &input, ShadowUiSettings *pSettings);
void shadowUiBuildTab(ShadowUi *pUi, const ShadowUiInput &input, ShadowUiSettings *pSettings, u32 *pShadingMode);
void shadowUiEndFrame(ShadowUi *pUi, const ShadowUiInput &input, ShadowUiSettings *pSettings, u32 *pShadingMode);
