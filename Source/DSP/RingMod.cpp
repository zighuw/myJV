#include "DSP/RingMod.h"

#include "Params/Calibration.h"

#include <cmath>

void RingMod::prepare (double engineSampleRate) noexcept
{
    const auto rate = engineSampleRate > 0.0 ? engineSampleRate : 48000.0;
    const auto coefficient = 1.0 - std::exp (-2.0 * 3.14159265358979323846
                                             * Calibration::kRingModDcBlockHz / rate);
    dcAlpha = (float) coefficient;
    reset();
}

// RT-safe
void RingMod::reset() noexcept
{
    dcState = 0.0f;
}

// RT-safe
float RingMod::process (float a, float b) noexcept
{
    const auto product = a * b;

    // One-pole lowpass tracking the DC term; subtracting it is the highpass.
    dcState += dcAlpha * (product - dcState);
    const auto blocked = product - dcState;

    return std::tanh (blocked * Calibration::kRingModSoftClip);
}
