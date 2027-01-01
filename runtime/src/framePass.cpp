#include "runtime/src/framePass.h"
#include "runtime/src/platform.h"


// One timestamp at the start of the frame and one at the end of every pass.
static constexpr u32 TimestampCount = FramePassCount + 1u;

static constexpr const char *PassNames[] =
{
    "Cull 1", "Draw 1", "Pyramid", "Cull 2", "Draw 2", "Lamp Shadows", "Sun Shadow", "AO", "Light Cull",
    "Shading", "Edges", "Transparent", "Shadow Probe", "Readback", "Blit", "Debug UI"
};

static_assert(ARRAY_COUNT(PassNames) == FramePassCount, "Missing pass name.");
static_assert(TimestampCount <= GfxTimestampsPerSlot, "Too many timestamps per frame.");

static void skipPassesBefore(FramePassRecorder *pRecorder, u32 pass);
static void finishNextPass(FramePassRecorder *pRecorder);

const char *framePassGetName(FramePass pass)
{
    ASSERT(pass < FramePass::Count);
    return PassNames[static_cast<u32>(pass)];
}

FramePassRecorder framePassBeginFrame(GfxCommandBuffer *pCommands, u32 frameSlot)
{
    FramePassRecorder recorder{};
    recorder.pCommands = pCommands;
    recorder.frameSlot = frameSlot;
    gfxWriteTimestamp(pCommands, frameSlot, 0u);
    return recorder;
}

void framePassEndFrame(FramePassRecorder *pRecorder)
{
    ASSERT(!pRecorder->isInPass);
    skipPassesBefore(pRecorder, FramePassCount);
}

void framePassBegin(FramePassRecorder *pRecorder, FramePass pass)
{
    ASSERT(!pRecorder->isInPass);
    ASSERT(static_cast<u32>(pass) >= pRecorder->nextPass);
    skipPassesBefore(pRecorder, static_cast<u32>(pass));
    gfxBeginLabel(pRecorder->pCommands, framePassGetName(pass));
    pRecorder->isInPass = true;
}

void framePassEnd(FramePassRecorder *pRecorder)
{
    ASSERT(pRecorder->isInPass);
    gfxEndLabel(pRecorder->pCommands);
    finishNextPass(pRecorder);
    pRecorder->isInPass = false;
}

bool framePassReadTimes(const GfxDevice *pDevice, u32 frameSlot, FramePassTimes *pOutTimes)
{
    u64 timesNs[TimestampCount];
    if (!gfxReadTimestampsNs(pDevice, frameSlot, TimestampCount, timesNs))
    {
        return false;
    }

    for (u32 i = 0u; i < FramePassCount; i += 1u)
    {
        pOutTimes->passNs[i] = (timesNs[i + 1u] > timesNs[i]) ? (timesNs[i + 1u] - timesNs[i]) : 0u;
    }
    pOutTimes->frameNs = timesNs[FramePassCount];
    return true;
}

// Reading the timestamps fails unless all of them were written.
static void skipPassesBefore(FramePassRecorder *pRecorder, u32 pass)
{
    while (pRecorder->nextPass < pass)
    {
        finishNextPass(pRecorder);
    }
}

static void finishNextPass(FramePassRecorder *pRecorder)
{
    pRecorder->nextPass += 1u;
    gfxWriteTimestamp(pRecorder->pCommands, pRecorder->frameSlot, pRecorder->nextPass);
}
