#pragma once

#include "runtime/src/gfx.h"
#include "shared/baseTypes.h"


// All GPU passes of a frame in execution order. The order here only documents the one in the code, but recording
// asserts that both agree. To add a pass, add it here and to the names, and record it between framePassBegin and
// framePassEnd.
enum class FramePass : u32
{
    CullFirst = 0u,
    DrawFirst = 1u,
    DepthPyramid = 2u,
    CullSecond = 3u,
    DrawSecond = 4u,
    LocalShadows = 5u,
    SunShadow = 6u,
    AmbientOcclusion = 7u,
    LightCull = 8u,
    Shade = 9u,
    Transparent = 10u,
    ShadowProbe = 11u,
    Readback = 12u, // Of the culling counters.
    Blit = 13u,
    DebugUi = 14u,
    Count = 15u
};

constexpr u32 FramePassCount = static_cast<u32>(FramePass::Count);

// Labels and times the passes of one frame.
struct FramePassRecorder
{
    GfxCommandBuffer *pCommands;
    u32 frameSlot;
    u32 nextPass; // All passes before this one have been recorded or skipped.
    bool isInPass;
};

struct FramePassTimes
{
    u64 passNs[FramePassCount]; // Close to 0 for skipped passes.
    u64 frameNs;
};

// Shown by the debug UI, RGP and RenderDoc.
[[nodiscard]] const char *framePassGetName(FramePass pass);

[[nodiscard]] FramePassRecorder framePassBeginFrame(GfxCommandBuffer *pCommands, u32 frameSlot);
void framePassEndFrame(FramePassRecorder *pRecorder);

// Passes cannot be nested. A pass starts with a barrier for everything it accesses, so that it does not depend on which
// of the passes before it were skipped. That wait counts towards its time.
void framePassBegin(FramePassRecorder *pRecorder, FramePass pass);
void framePassEnd(FramePassRecorder *pRecorder);

// The GPU must have finished the last frame of the slot. Returns false if it has not been timed.
[[nodiscard]] bool framePassReadTimes(const GfxDevice *pDevice, u32 frameSlot, FramePassTimes *pOutTimes);
