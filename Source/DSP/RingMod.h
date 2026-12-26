#pragma once

// Ring modulator (architecture 5.10): multiplies the two Tone signals, removes
// the DC component with a first-order highpass and soft clips the result with
// tanh. All state is a pair of floats, so the audio path is allocation-free.
// RT-safe after prepare().
class RingMod
{
public:
    RingMod() = default;

    // Non-RT: derives the DC-blocker coefficient from the sample rate.
    void prepare (double engineSampleRate) noexcept;
    void reset() noexcept;

    // RT-safe. One sample of a * b -> DC block -> tanh soft clip.
    float process (float a, float b) noexcept;

private:
    float dcAlpha = 0.0f;   // 1 - exp(-2*pi*fc/sr), kept across reset()
    float dcState = 0.0f;
};
