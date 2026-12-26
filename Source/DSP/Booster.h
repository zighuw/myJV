#pragma once

// Tone-pair booster (architecture 5.10 / appendix C): tanh saturation running
// at 2x oversampling. The anti-imaging / anti-aliasing filter is a fixed
// half-band FIR evaluated in polyphase form, so all state lives in fixed-size
// members and the audio path never allocates, locks or calls into the heap.
// RT-safe after prepare().
class Booster
{
public:
    Booster() = default;

    // Non-RT: resets the oversampling state. The filter coefficients are
    // sample-rate independent, so the rate is only recorded for diagnostics.
    void prepare (double engineSampleRate) noexcept;
    void reset() noexcept;

    // RT-safe. level01 = Booster Level / 127 (clamped to 0..1). The drive is
    // drive = 1 + level01 * kBoosterDriveMax; the curve is normalised so a full
    // scale DC input still maps to full scale (D4).
    void setDrive (float level01) noexcept;

    // RT-safe. One input sample -> one oversampled, saturated output sample.
    float process (float in) noexcept;

private:
    float sampleRate = 48000.0f;
    float drive = 1.0f;
    float invDriveTanh = 1.0f;
    float xHist[14] {};    // input history, xHist[0] = newest
    float s0Hist[8] {};    // 2x-rate even nonlinear samples, s0Hist[0] = newest
    float s1Hist[15] {};   // 2x-rate odd nonlinear samples, s1Hist[0] = newest
};
