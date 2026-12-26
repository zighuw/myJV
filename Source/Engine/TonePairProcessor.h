#pragma once

#include "DSP/Booster.h"
#include "DSP/RingMod.h"

struct BusBuffers;
class ToneVoice;

// One Tone pair (Tone 1/2 or Tone 3/4) of a Note (architecture 5.10). It owns
// the per-note Booster/RingMod state (architecture 5.4) and routes one sample
// of the pair according to the Structure type:
//
//   1: a = TVA1(TVF1(WG1)), b = TVA2(TVF2(WG2))
//   2: a = TVA1(booster(TVF1(WG1))), b = TVA2(TVF2(WG2))
//   3: a = TVA1(TVF1(WG1)), b = TVA2(booster(TVF2(WG2)))
//   4: a = TVA1(WG1) -> ringMod(a, WG2) -> TVF1 -> booster -> TVF2 -> TVA2 -> bus2
//
// renderSample() calls updateModulators() exactly once on each voice. RT-safe
// after prepare(): no allocation, locks, IO, refcounts or exceptions.
class TonePairProcessor
{
public:
    TonePairProcessor() = default;

    // Non-RT: prepares and resets the Booster/RingMod state.
    void prepare (double engineSampleRate) noexcept;
    void reset() noexcept;

    // RT-safe. Per-block decisions from the note's runtime snapshot (D1):
    // structureType is 1..4 (clamped), boosterLevel01 = Booster Level / 127.
    void beginBlock (int newStructureType, float boosterLevel01) noexcept;

    // RT-safe. One sample of a Tone pair; cursor already points at the
    // current sample of every output bus.
    void renderSample (ToneVoice& v1, ToneVoice& v2, BusBuffers& cursor) noexcept;

    // RT-safe
    int structureType() const noexcept { return structure; }

private:
    Booster booster;
    RingMod ring;
    int structure = 1;
};
