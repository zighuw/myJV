#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <juce_audio_processors/juce_audio_processors.h>

#include "DSP/Booster.h"
#include "DSP/RingMod.h"
#include "Engine/AssetReclaimer.h"
#include "Engine/SynthEngine.h"
#include "Engine/TonePairProcessor.h"
#include "Engine/VoiceManager.h"
#include "Model/Sample.h"
#include "Model/ZoneSet.h"
#include "Params/Calibration.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

namespace
{
using namespace juce;

constexpr double kSampleRate = 48000.0;
constexpr double kPi = 3.14159265358979323846;

ToneSnapshot makeTone (bool toneSwitch = true, float level = 127.0f, float pan = 64.0f,
                       int tvfType = 0, float cutoff = 127.0f)
{
    ToneSnapshot tone;
    tone.wg.toneSwitch = toneSwitch;
    tone.wg.waveGain = 1;
    tone.wg.keyLow = 0;
    tone.wg.keyHigh = 127;
    tone.wg.velLow = 1;
    tone.wg.velHigh = 127;
    tone.wg.pitchKeyfollow = 100.0f;
    tone.tvf.type = tvfType;   // 0 = OFF (pass-through) unless a test asks otherwise
    tone.tvf.cutoff = cutoff;
    tone.tva.level = level;

    for (int i = 0; i < 4; ++i)
    {
        tone.tva.aEnv.time[i] = 0.0f;
        tone.pEnv.time[i] = 0.0f;
        tone.pEnv.level[i] = 127.0f;
        tone.tvf.fEnv.time[i] = 0.0f;
        tone.tvf.fEnv.level[i] = 127.0f;
    }

    for (int i = 0; i < 3; ++i)
        tone.tva.aEnv.level[i] = 127.0f;

    tone.pan.position = pan;
    tone.output.level = 127.0f;
    tone.lfo[0].rate = 64.0f;
    tone.lfo[1].rate = 64.0f;
    return tone;
}

std::shared_ptr<Sample> makeDcSample (float value = 0.5f, int frames = 48000)
{
    auto sample = std::make_shared<Sample>();
    sample->sourceSampleRate = kSampleRate;
    sample->rootKey = 60;
    sample->data.setSize (1, frames);
    auto* data = sample->data.getWritePointer (0);

    for (int i = 0; i < frames; ++i)
        data[i] = value;

    return sample;
}

std::shared_ptr<Sample> makeSineSample (double frequency, float amplitude = 0.5f, int frames = 48000)
{
    auto sample = std::make_shared<Sample>();
    sample->sourceSampleRate = kSampleRate;
    sample->rootKey = 60;
    sample->data.setSize (1, frames);
    auto* data = sample->data.getWritePointer (0);

    for (int i = 0; i < frames; ++i)
        data[i] = (float) ((double) amplitude * std::sin (2.0 * kPi * frequency * (double) i / kSampleRate));

    return sample;
}

std::shared_ptr<const ZoneSet> makeZoneSet (std::shared_ptr<const Sample> sample,
                                            LoopMode loopMode = LoopMode::Sustain)
{
    auto zoneSet = std::make_shared<ZoneSet>();
    Zone zone;
    zone.sample = std::move (sample);
    zone.loopMode = loopMode;
    zone.loop.start = 0;
    zone.loop.end = zone.sample->data.getNumSamples();
    zoneSet->zones.push_back (zone);
    return zoneSet;
}

// Amplitude of a single frequency in a window holding an integer number of
// cycles (2/n * |sum x[n] e^{-j w n}|).
double toneAmplitude (const std::vector<float>& samples, double frequency, int start = 0)
{
    const auto count = (int) samples.size() - start;

    if (count <= 0)
        return 0.0;

    double re = 0.0;
    double im = 0.0;

    for (int i = 0; i < count; ++i)
    {
        const auto phase = 2.0 * kPi * frequency * (double) i / kSampleRate;
        const auto value = (double) samples[(size_t) (start + i)];
        re += value * std::cos (phase);
        im += value * std::sin (phase);
    }

    return 2.0 * std::hypot (re, im) / (double) count;
}

struct PairFixture
{
    PairFixture (const std::vector<ToneSnapshot>& tones,
                 const std::vector<std::shared_ptr<const ZoneSet>>& zones,
                 int structure12 = 0, float booster12 = 0.0f)
    {
        runtime = std::make_shared<PatchRuntime>();

        for (size_t i = 0; i < tones.size() && i < (size_t) kNumTones; ++i)
        {
            runtime->snapshot.tones[i] = tones[i];

            if (i < zones.size() && zones[i] != nullptr)
            {
                runtime->zoneSets[i] = zones[i];
                runtime->rawZoneSets[i] = zones[i].get();
            }
        }

        runtime->snapshot.common.structure12 = structure12;
        runtime->snapshot.common.booster12 = booster12;
        reclaimer.publish (runtime);
    }

    AssetReclaimer reclaimer;
    std::shared_ptr<PatchRuntime> runtime;
};

struct Rendered
{
    std::vector<float> left;
    std::vector<float> right;
};

Rendered renderManager (VoiceManager& manager, int totalSamples, int blockSize = 64)
{
    Rendered rendered;
    rendered.left.reserve ((size_t) totalSamples);
    rendered.right.reserve ((size_t) totalSamples);

    AudioBuffer<float> buffer (2, blockSize);

    for (int done = 0; done < totalSamples; done += blockSize)
    {
        const auto count = std::min (blockSize, totalSamples - done);
        buffer.clear();

        BusBuffers buses;
        buses.l[0] = buffer.getWritePointer (0);
        buses.r[0] = buffer.getWritePointer (1);

        manager.beginBlock();
        manager.render (buses, 0, count);

        for (int i = 0; i < count; ++i)
        {
            rendered.left.push_back (buffer.getSample (0, i));
            rendered.right.push_back (buffer.getSample (1, i));
        }
    }

    return rendered;
}

// Renders one two-tone note through the VoiceManager and returns the settled
// Main-bus level of the last sample.
float steadyLeft (VoiceManager& manager, int totalSamples = 4800)
{
    const auto rendered = renderManager (manager, totalSamples);
    return rendered.left.back();
}
}

// ---------------------------------------------------------------------------
// Booster
// ---------------------------------------------------------------------------

TEST_CASE ("booster saturates at full scale and keeps the DC map")
{
    Booster booster;
    booster.prepare (kSampleRate);
    booster.setDrive (1.0f);   // level 127 -> drive = 1 + kBoosterDriveMax

    const auto drive = 1.0 + (double) Calibration::kBoosterDriveMax;

    // Full-scale DC settles to unity (the curve is normalised by tanh(drive)).
    auto fullScale = 0.0f;

    for (int i = 0; i < 128; ++i)
        fullScale = booster.process (1.0f);

    CHECK (fullScale == Catch::Approx (1.0f).margin (0.01f));

    // Mid-level DC follows tanh(drive * x) / tanh(drive).
    booster.reset();
    booster.setDrive (1.0f);
    auto mid = 0.0f;

    for (int i = 0; i < 128; ++i)
        mid = booster.process (0.5f);

    CHECK (mid == Catch::Approx ((float) (std::tanh (drive * 0.5) / std::tanh (drive))).margin (0.01f));
}

TEST_CASE ("booster drive increases harmonic distortion and compresses the fundamental")
{
    const auto measureHarmonics = [] (float level01)
    {
        Booster booster;
        booster.prepare (kSampleRate);
        booster.setDrive (level01);

        constexpr int kWarmup = 512;
        constexpr int kFrames = 4800;   // 100 ms = 100 cycles of 1 kHz
        std::vector<float> out;
        out.reserve (kFrames);

        for (int i = 0; i < kWarmup + kFrames; ++i)
        {
            const auto in = (float) (0.5 * std::sin (2.0 * kPi * 1000.0 * (double) i / kSampleRate));

            if (i >= kWarmup)
                out.push_back (booster.process (in));
            else
                (void) booster.process (in);
        }

        const auto fundamental = toneAmplitude (out, 1000.0);
        const auto third = toneAmplitude (out, 3000.0);
        return std::make_pair (fundamental, third / std::max (fundamental, 1.0e-12));
    };

    const auto [fundamentalLow, ratioLow] = measureHarmonics (0.0f);
    const auto [fundamentalHigh, ratioHigh] = measureHarmonics (1.0f);

    // Small-signal gain at level 0 is drive/tanh(drive) = 1/tanh(1) ~ 1.31.
    CHECK (fundamentalLow == Catch::Approx (0.5 * 1.3130353).margin (0.05));

    // High drive adds odd-harmonic distortion; the fundamental stays well below
    // the linear small-signal gain (0.5 * drive), i.e. the curve compresses.
    CHECK (ratioHigh > ratioLow);
    CHECK (ratioHigh > 0.05);
    CHECK (fundamentalHigh < 0.5 * 1.0 * (double) (1.0 + Calibration::kBoosterDriveMax));
}

// ---------------------------------------------------------------------------
// RingMod
// ---------------------------------------------------------------------------

TEST_CASE ("ring mod blocks DC and soft clips the product")
{
    RingMod ring;
    ring.prepare (kSampleRate);

    // A constant product is a DC term: the blocker removes it over ~8 ms.
    auto last = 0.0f;

    for (int i = 0; i < (int) kSampleRate; ++i)
        last = ring.process (0.5f, 0.5f);

    CHECK (std::abs (last) < 1.0e-3f);

    // A large product is bounded by the tanh soft clip.
    ring.reset();
    CHECK (std::abs (ring.process (4.0f, 4.0f)) <= 1.0f + 1.0e-6f);
}

TEST_CASE ("ring mod produces the sum and difference sidebands")
{
    RingMod ring;
    ring.prepare (kSampleRate);

    constexpr int kWarmup = 4800;   // let the DC blocker settle (8 ms time constant)
    constexpr int kFrames = 4800;   // 0.1 s: 40 cycles of 400 Hz, 100 cycles of 1000 Hz
    std::vector<float> out;
    out.reserve (kFrames);

    for (int i = 0; i < kWarmup + kFrames; ++i)
    {
        const auto a = (float) (0.5 * std::sin (2.0 * kPi * 400.0 * (double) i / kSampleRate));
        const auto b = (float) (0.5 * std::sin (2.0 * kPi * 1000.0 * (double) i / kSampleRate));
        const auto value = ring.process (a, b);

        if (i >= kWarmup)
            out.push_back (value);
    }

    // a*b = 0.125*(cos(600) - cos(1400)): the carrier frequencies cancel.
    CHECK (toneAmplitude (out, 600.0) == Catch::Approx (0.125).margin (0.01));
    CHECK (toneAmplitude (out, 1400.0) == Catch::Approx (0.125).margin (0.01));
    CHECK (toneAmplitude (out, 400.0) < 0.01);
    CHECK (toneAmplitude (out, 1000.0) < 0.01);
}

// ---------------------------------------------------------------------------
// TonePairProcessor through the VoiceManager
// ---------------------------------------------------------------------------

TEST_CASE ("structure 1 sums both tones and structures 2 and 3 boost one side")
{
    // DC 0.5 -> WG 0.5, centre pan 0.7071, TVA level 1.0 (tone 1) and 64/127 (tone 2).
    const auto dcZone = makeZoneSet (makeDcSample (0.5f));
    const auto tone1 = makeTone (true, 127.0f);
    const auto tone2 = makeTone (true, 64.0f);
    const auto drive = 1.0 + (double) Calibration::kBoosterDriveMax;
    const auto boosted = (float) (std::tanh (drive * 0.5) / std::tanh (drive));
    const auto panGain = (float) (std::cos (kPi * 0.25));
    const auto level2 = 64.0f / 127.0f;

    const auto expectedType1 = 0.5f * panGain + 0.5f * level2 * panGain;
    const auto expectedType2 = boosted * panGain + 0.5f * level2 * panGain;
    const auto expectedType3 = 0.5f * panGain + boosted * level2 * panGain;

    const auto render = [&] (int structure12, float booster12)
    {
        PairFixture fixture ({ tone1, tone2 }, { dcZone, dcZone }, structure12, booster12);
        VoiceManager manager;
        manager.prepare (kSampleRate);
        REQUIRE (manager.startNote (*fixture.runtime, 60, 100, 0, 1) == 2);
        return steadyLeft (manager);
    };

    // structure12 is the 0-based choice index: 0..3 = Type 1..4.
    CHECK (render (0, 127.0f) == Catch::Approx (expectedType1).margin (0.01));
    CHECK (render (1, 127.0f) == Catch::Approx (expectedType2).margin (0.01));
    CHECK (render (2, 127.0f) == Catch::Approx (expectedType3).margin (0.01));
}

TEST_CASE ("the second tone pair uses structure34 and booster34")
{
    const auto dcZone = makeZoneSet (makeDcSample (0.5f));
    const auto tone1 = makeTone (true, 127.0f);
    const auto tone2 = makeTone (true, 127.0f);
    const auto tone3 = makeTone (true, 127.0f);
    const auto tone4 = makeTone (true, 64.0f);

    const auto render = [&] (int structure34)
    {
        PairFixture fixture ({ tone1, tone2, tone3, tone4 },
                             { dcZone, dcZone, dcZone, dcZone }, 0, 0.0f);
        fixture.runtime->snapshot.common.structure34 = structure34;
        fixture.runtime->snapshot.common.booster34 = 127.0f;

        VoiceManager manager;
        manager.prepare (kSampleRate);
        REQUIRE (manager.startNote (*fixture.runtime, 60, 100, 0, 1) == 4);
        return steadyLeft (manager);
    };

    const auto plain = render (0);
    const auto boosted = render (1);

    CHECK (boosted > plain * 1.2f);
}

TEST_CASE ("structure 4 rings the tones, boosts the chain and outputs through tone 2 only")
{
    const auto zone300 = makeZoneSet (makeSineSample (300.0));
    const auto zone500 = makeZoneSet (makeSineSample (500.0));

    // Tone 1 hard left, tone 2 centred: if v1.addToBus ran, the left channel
    // would carry tone 1's 300 Hz at a much higher level and L != R.
    auto tone1 = makeTone (true, 127.0f, 0.0f);
    auto tone2 = makeTone (true, 127.0f, 64.0f);

    PairFixture fixture ({ tone1, tone2 }, { zone300, zone500 }, 3, 0.0f);
    VoiceManager manager;
    manager.prepare (kSampleRate);
    REQUIRE (manager.startNote (*fixture.runtime, 60, 100, 0, 1) == 2);

    const auto rendered = renderManager (manager, 9600);

    // Ring modulation of 300 Hz and 500 Hz: sidebands at 800 and 200 Hz.
    const auto sumBand = toneAmplitude (rendered.left, 800.0, 4800);
    const auto diffBand = toneAmplitude (rendered.left, 200.0, 4800);
    CHECK (sumBand > 0.05);
    CHECK (diffBand > 0.05);
    CHECK (toneAmplitude (rendered.left, 300.0, 4800) < 0.01);
    CHECK (toneAmplitude (rendered.left, 500.0, 4800) < 0.01);

    // Only tone 2's bus write happens: both channels carry the same signal.
    auto maxDifference = 0.0f;

    for (size_t i = 4800; i < rendered.left.size(); ++i)
        maxDifference = std::max (maxDifference, std::abs (rendered.left[i] - rendered.right[i]));

    CHECK (maxDifference < 1.0e-6f);
}

TEST_CASE ("structure 4 applies tone 1's TVF after the ring modulator and the booster afterwards")
{
    const auto zone300 = makeZoneSet (makeSineSample (300.0));
    const auto zone500 = makeZoneSet (makeSineSample (500.0));
    const auto tone1 = makeTone (true, 127.0f);
    const auto tone2 = makeTone (true, 127.0f);

    const auto sideband = [&] (int tvfType, float cutoff, float booster12)
    {
        auto filtered = tone1;
        filtered.tvf.type = tvfType;
        filtered.tvf.cutoff = cutoff;

        PairFixture fixture ({ filtered, tone2 }, { zone300, zone500 }, 3, booster12);
        VoiceManager manager;
        manager.prepare (kSampleRate);
        REQUIRE (manager.startNote (*fixture.runtime, 60, 100, 0, 1) == 2);

        const auto rendered = renderManager (manager, 9600);
        return toneAmplitude (rendered.right, 800.0, 4800);
    };

    const auto open = sideband (0, 127.0f, 0.0f);
    const auto lowpassed = sideband (1, 20.0f, 0.0f);   // ~59 Hz cutoff kills 800 Hz
    const auto boosted = sideband (0, 127.0f, 127.0f);

    CHECK (open > 0.05);
    CHECK (lowpassed < 0.05 * open);
    CHECK (boosted > 1.5 * open);
}

TEST_CASE ("a pair calls updateModulators exactly once per voice per sample")
{
    const auto dcZone = makeZoneSet (makeDcSample (0.5f));
    const auto tone = makeTone();

    PairFixture fixture ({ tone, tone }, { dcZone, dcZone }, 3, 64.0f);   // Type 4
    VoiceManager manager;
    manager.prepare (kSampleRate);
    REQUIRE (manager.startNote (*fixture.runtime, 60, 100, 0, 1) == 2);

    (void) renderManager (manager, 256, 256);
    CHECK (manager.modulationUpdateCount() == 512);
}

TEST_CASE ("a single-voice note stays on the type 1 pass-through path")
{
    const auto dcZone = makeZoneSet (makeDcSample (0.5f));
    const auto tone = makeTone();

    // Only tone 1 enabled: structure 2 must not apply the booster to it.
    PairFixture fixture ({ tone, makeTone (false) }, { dcZone, dcZone }, 1, 127.0f);
    VoiceManager manager;
    manager.prepare (kSampleRate);
    REQUIRE (manager.startNote (*fixture.runtime, 60, 100, 0, 1) == 1);

    const auto rendered = renderManager (manager, 4800, 64);
    CHECK (rendered.left.back() == Catch::Approx (0.5f * (float) std::cos (kPi * 0.25)).margin (0.01));
    CHECK (manager.modulationUpdateCount() == 4800);
}

TEST_CASE ("only tone 2 enabled still renders through the single-voice path")
{
    const auto dcZone = makeZoneSet (makeDcSample (0.5f));

    PairFixture fixture ({ makeTone (false), makeTone (true, 127.0f) }, { dcZone, dcZone }, 3, 127.0f);
    VoiceManager manager;
    manager.prepare (kSampleRate);
    REQUIRE (manager.startNote (*fixture.runtime, 60, 100, 0, 1) == 1);
    REQUIRE (manager.note (0).voiceIndex[0] == -1);
    REQUIRE (manager.note (0).voiceIndex[1] >= 0);

    const auto rendered = renderManager (manager, 4800, 64);
    CHECK (rendered.left.back() == Catch::Approx (0.5f * (float) std::cos (kPi * 0.25)).margin (0.01));
}

TEST_CASE ("structure and booster follow the runtime snapshot on the next block")
{
    const auto dcZone = makeZoneSet (makeDcSample (0.5f));
    const auto tone = makeTone();

    PairFixture fixture ({ tone, tone }, { dcZone, dcZone }, 0, 127.0f);
    VoiceManager manager;
    manager.prepare (kSampleRate);
    REQUIRE (manager.startNote (*fixture.runtime, 60, 100, 0, 1) == 2);

    const auto plain = steadyLeft (manager, 1024);

    // Hot update of the active runtime's snapshot: Type 2 boosts tone 1.
    fixture.runtime->snapshot.common.structure12 = 1;
    const auto boosted = steadyLeft (manager, 1024);

    CHECK (boosted > plain * 1.4f);
}

TEST_CASE ("a pair falls back to the live voice when the other voice finishes")
{
    const auto shortOneShot = makeZoneSet (makeDcSample (0.5f, 64), LoopMode::Off);
    const auto sustained = makeZoneSet (makeDcSample (0.5f));

    PairFixture fixture ({ makeTone(), makeTone() }, { shortOneShot, sustained }, 1, 127.0f);
    VoiceManager manager;
    manager.prepare (kSampleRate);
    REQUIRE (manager.startNote (*fixture.runtime, 60, 100, 0, 1) == 2);

    // Long enough for tone 1's one-shot and its end fade to finish.
    const auto rendered = renderManager (manager, 4800, 64);
    CHECK (rendered.left.back() == Catch::Approx (0.5f * (float) std::cos (kPi * 0.25)).margin (0.01));

    // The finished slot is pruned on the next note-off; the live slot stays.
    manager.releaseNote (60, 0);
    CHECK (manager.note (0).voiceIndex[0] == -1);
    CHECK (manager.note (0).voiceIndex[1] >= 0);
}

TEST_CASE ("killed voices that outlive their note still fade out through the pool")
{
    // Four-tone notes fill the pool; a two-tone note then steals the oldest
    // note, reusing two of its four voices and leaving two KillFading orphans.
    const auto dcZone = makeZoneSet (makeDcSample (0.5f));
    const std::vector<ToneSnapshot> fourTones { makeTone(), makeTone(), makeTone(), makeTone() };
    const std::vector<std::shared_ptr<const ZoneSet>> fourZones { dcZone, dcZone, dcZone, dcZone };
    const std::vector<ToneSnapshot> twoTones { makeTone(), makeTone() };
    const std::vector<std::shared_ptr<const ZoneSet>> twoZones { dcZone, dcZone };

    PairFixture big (fourTones, fourZones, 0, 0.0f);
    PairFixture small (twoTones, twoZones, 0, 0.0f);

    VoiceManager manager;
    manager.prepare (kSampleRate);

    for (int i = 0; i < kMaxVoices / 4; ++i)
        REQUIRE (manager.startNote (*big.runtime, 40 + i, 100, 0, (std::uint64_t) i + 1) == 4);

    REQUIRE (manager.activeVoiceCount() == kMaxVoices);

    REQUIRE (manager.startNote (*small.runtime, 90, 100, 0, 9999) == 2);
    CHECK (manager.hardTakeoverCount() > 0);
    REQUIRE (manager.activeVoiceCount() == kMaxVoices);

    // The two orphaned voices still fade for 5 ms; rendering must include
    // them without crashing and release them once the fade completes.
    const auto rendered = renderManager (manager, 512, 64);
    CHECK (rendered.left.back() > 0.01f);
    CHECK (manager.activeVoiceCount() == kMaxVoices - 2);
}
