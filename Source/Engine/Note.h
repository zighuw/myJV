#pragma once

#include "Engine/TonePairProcessor.h"

#include <cstdint>

struct PatchRuntime;

// One MIDI note (architecture 5.2). The voice indices are resolved once at
// Note-On from the Tone Switch states and never change afterwards; each slot
// is indexed by Tone (slot 0 = Tone 1 ... slot 3 = Tone 4) so the Tone pairs
// (slots 0/1 and 2/3) map directly onto TonePairProcessor pairs[0]/pairs[1].
// The captured runtime is the Patch Remain anchor: a note keeps rendering the
// runtime it started with even after a newer one is published. Plain value
// semantics: VoiceManager owns a fixed array of these, so the audio path never
// allocates.
//
// `held` makes repeated note-offs idempotent (R4-M1 / D6): the first note-off
// releases the voices, later ones for the same note+channel are ignored.
struct Note
{
    static constexpr int kMaxVoicesPerNote = 4;   // = kNumTones (checked in VoiceManager.cpp)
    static constexpr int kMaxPairs = kMaxVoicesPerNote / 2;

    bool active = false;
    bool held = false;
    int midiNote = -1;                                          // 0..127
    int channel = 0;                                            // 0..15
    std::uint64_t runtimeId = 0;                                // captured PatchRuntime::id
    const PatchRuntime* runtime = nullptr;                      // captured runtime (Patch Remain)
    int voiceIndex[kMaxVoicesPerNote] = { -1, -1, -1, -1 };     // per Tone; -1 = no live voice
    int voiceCount = 0;                                         // number of live slots
    std::uint64_t order = 0;                                    // trigger order (Last policy)
    float level = 0.0f;                                         // per-block level (Loudest policy)
    TonePairProcessor pairs[kMaxPairs];                         // Tone 1/2 and Tone 3/4 (M3-02)

    // Resets the note state without discarding the prepared Booster/RingMod
    // sample-rate state (plain value assignment would overwrite it).
    void clear() noexcept
    {
        active = false;
        held = false;
        midiNote = -1;
        channel = 0;
        runtimeId = 0;
        runtime = nullptr;

        for (auto& slot : voiceIndex)
            slot = -1;

        voiceCount = 0;
        order = 0;
        level = 0.0f;

        for (auto& pair : pairs)
            pair.reset();
    }
};
