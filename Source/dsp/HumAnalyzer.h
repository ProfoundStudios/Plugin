// HumTune - offline analysis of a whole hummed take into notes.
//
// 1. YIN per 5 ms frame, keeping several period candidates per frame.
// 2. Viterbi decoding over candidates + an unvoiced state (in the spirit of pYIN),
//    which removes octave jumps and spurious voicing flips.
// 3. Note segmentation on the decoded pitch track: splits on silence, on pitch
//    moves that last longer than a short glide, and on re-articulations
//    (a dip in loudness on the same pitch, e.g. "hm-hm").
#pragma once

#include "Scale.h"

#include <atomic>
#include <cstdint>
#include <vector>

namespace hum
{

struct PitchPoint
{
    double time = 0.0; // seconds from start of take
    float midi = 0.0f; // fractional MIDI pitch, 0 = unvoiced
    float rms = 0.0f;
};

struct Note
{
    double start = 0.0, end = 0.0; // seconds
    float pitch = 0.0f;            // median fractional MIDI pitch as hummed
    int note = 60;                 // MIDI note after rounding / scale snapping
    int velocity = 100;
};

struct Analysis
{
    double sampleRate = 44100.0;
    double duration = 0.0;
    double hopSeconds = 0.005;
    std::vector<PitchPoint> track;
    std::vector<Note> notes;
};

struct AnalyzerSettings
{
    int key = 0;
    int scale = 0;
    bool snapToScale = true;
    float minNoteMs = 70.0f;
    float splitSemitones = 0.7f; // pitch move needed to start a new note
    float splitHoldMs = 35.0f;   // ...and how long it has to last
    float minF0 = 60.0f, maxF0 = 1100.0f;
};

// Runs synchronously; call from a background thread. `cancel` may be null.
Analysis analyseHum (const float* samples, int64_t numSamples, double sampleRate,
                     const AnalyzerSettings& settings, const std::atomic<bool>* cancel = nullptr);

// Re-derive the MIDI note numbers (e.g. after the user changes key/scale).
void assignNotes (std::vector<Note>& notes, const Scale& scale, bool snapToScale);

} // namespace hum
