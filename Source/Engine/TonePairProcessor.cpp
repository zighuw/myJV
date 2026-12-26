#include "Engine/TonePairProcessor.h"

#include "Engine/SynthEngine.h"   // BusBuffers
#include "Engine/ToneVoice.h"

#include <algorithm>

void TonePairProcessor::prepare (double engineSampleRate) noexcept
{
    booster.prepare (engineSampleRate);
    ring.prepare (engineSampleRate);
    reset();
}

// RT-safe
void TonePairProcessor::reset() noexcept
{
    booster.reset();
    ring.reset();
}

// RT-safe
void TonePairProcessor::beginBlock (int newStructureType, float boosterLevel01) noexcept
{
    structure = std::clamp (newStructureType, 1, 4);
    booster.setDrive (boosterLevel01);
}

// RT-safe
void TonePairProcessor::renderSample (ToneVoice& v1, ToneVoice& v2, BusBuffers& cursor) noexcept
{
    // Architecture 5.10: advance both voices' modulators once per sample,
    // then run the staged WG -> TVF -> TVA chain in structure order.
    v1.updateModulators();
    v2.updateModulators();

    switch (structure)
    {
        case 2:
        {
            const auto a = v1.processTVA (booster.process (v1.processTVF (v1.processWG())));
            const auto b = v2.processTVA (v2.processTVF (v2.processWG()));
            v1.addToBus (a, cursor);
            v2.addToBus (b, cursor);
            break;
        }

        case 3:
        {
            const auto a = v1.processTVA (v1.processTVF (v1.processWG()));
            const auto b = v2.processTVA (booster.process (v2.processTVF (v2.processWG())));
            v1.addToBus (a, cursor);
            v2.addToBus (b, cursor);
            break;
        }

        case 4:
        {
            // Tone 1 bypasses its TVF and does not reach a bus on its own;
            // Tone 2's TVA / pan / output assignment form the final stage.
            const auto a = v1.processTVA (v1.processWG());
            auto m = ring.process (a, v2.processWG());
            m = v1.processTVF (m);
            m = booster.process (m);
            m = v2.processTVF (m);
            v2.addToBus (v2.processTVA (m), cursor);
            break;
        }

        case 1:
        default:
        {
            const auto a = v1.processTVA (v1.processTVF (v1.processWG()));
            const auto b = v2.processTVA (v2.processTVF (v2.processWG()));
            v1.addToBus (a, cursor);
            v2.addToBus (b, cursor);
            break;
        }
    }
}
