// HumTune - offline pitch correction of a whole analysed take.
//
// Uses the decoded pitch track and the transcribed notes from HumAnalyzer:
// every note is pulled to its (scale-snapped) MIDI note, so the target never
// flickers mid-note. Resynthesis is time-domain PSOLA, which keeps the timbre
// of the voice and needs no lookahead tricks because the whole take is known.
#pragma once

#include "HumAnalyzer.h"

#include <atomic>
#include <vector>

namespace hum
{

struct TunerSettings
{
    float retuneMs = 15.0f; // 0 = hard (robotic) tune; larger keeps more of the natural pitch movement
    float amount = 1.0f;    // 0..1 correction strength
};

// Per-frame pitch shift in semitones that the tuner will apply (0 where unvoiced).
std::vector<float> computeCorrection (const Analysis& analysis, const TunerSettings& settings);

// Returns the tuned take, same length and sample rate as the input.
std::vector<float> renderTuned (const float* samples, int64_t numSamples, const Analysis& analysis,
                                const TunerSettings& settings, const std::atomic<bool>* cancel = nullptr);

} // namespace hum
