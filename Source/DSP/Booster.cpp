#include "DSP/Booster.h"

#include "Params/Calibration.h"

#include <algorithm>
#include <cmath>

static_assert (Calibration::kBoosterOversampleFactor == 2,
               "the polyphase half-band path implements a fixed 2x oversampling factor");

namespace
{
// 29-tap half-band lowpass at fc = 0.25 of the 2x rate (Hamming window,
// DC-normalised). Half-band symmetry keeps the even-offset taps at zero, so
// the filter reduces to the centre tap plus seven symmetric odd-offset taps.
// Passband is flat (< 0.2 dB) to 0.2 of the 2x rate and the stopband sits
// around -56 dB from 0.35 of the 2x rate (96 kHz rate: -0.2 dB at 19.2 kHz,
// -56 dB from 33.6 kHz).
constexpr float kCenterTap = 0.4992274193f;
constexpr float kOddTaps[7]
{
    0.3141525995f, -0.0953075386f, 0.0470107885f, -0.0245173921f,
    0.0120210608f, -0.0052109885f, 0.0022377608f
};
}

void Booster::prepare (double engineSampleRate) noexcept
{
    sampleRate = engineSampleRate > 0.0 ? (float) engineSampleRate : 48000.0f;
    reset();
}

// RT-safe
void Booster::reset() noexcept
{
    for (auto& value : xHist)
        value = 0.0f;

    for (auto& value : s0Hist)
        value = 0.0f;

    for (auto& value : s1Hist)
        value = 0.0f;

    drive = 1.0f;
    invDriveTanh = 1.0f / std::tanh (drive);
}

// RT-safe
void Booster::setDrive (float level01) noexcept
{
    const auto level = std::clamp (level01, 0.0f, 1.0f);
    drive = 1.0f + level * Calibration::kBoosterDriveMax;
    invDriveTanh = 1.0f / std::tanh (drive);
}

// RT-safe
float Booster::process (float in) noexcept
{
    // xHist[j] = x[k - j] after the shift.
    for (int i = 13; i > 0; --i)
        xHist[i] = xHist[i - 1];

    xHist[0] = in;

    // 2x upsampling, zero-stuffing polyphase form: the even phase only hits
    // the centre tap (a pure delay), the odd phase is the symmetric FIR. The
    // factor 2 compensates for the zero-stuffed samples.
    const auto evenUp = 2.0f * kCenterTap * xHist[7];
    auto oddUp = 0.0f;

    for (int m = 0; m < 7; ++m)
        oddUp += kOddTaps[m] * (xHist[7 + m] + xHist[6 - m]);

    oddUp *= 2.0f;

    // Saturate both 2x-rate samples: out = tanh(drive * x) / tanh(drive).
    const auto s0 = std::tanh (drive * evenUp) * invDriveTanh;
    const auto s1 = std::tanh (drive * oddUp) * invDriveTanh;

    for (int i = 7; i > 0; --i)
        s0Hist[i] = s0Hist[i - 1];

    s0Hist[0] = s0;

    for (int i = 14; i > 0; --i)
        s1Hist[i] = s1Hist[i - 1];

    s1Hist[0] = s1;

    // 2x downsampling: decimate with the same half-band FIR.
    auto out = kCenterTap * s0Hist[7];

    for (int m = 0; m < 7; ++m)
        out += kOddTaps[m] * (s1Hist[8 + m] + s1Hist[7 - m]);

    return out;
}
