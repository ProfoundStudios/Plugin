// HumTune - musical keys and scales, and snapping pitches to them.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

namespace hum
{

struct ScaleDef
{
    const char* name;
    std::vector<int> intervals; // semitones above the root
};

inline const std::vector<ScaleDef>& getScales()
{
    static const std::vector<ScaleDef> scales {
        { "Major",            { 0, 2, 4, 5, 7, 9, 11 } },
        { "Natural Minor",    { 0, 2, 3, 5, 7, 8, 10 } },
        { "Harmonic Minor",   { 0, 2, 3, 5, 7, 8, 11 } },
        { "Melodic Minor",    { 0, 2, 3, 5, 7, 9, 11 } },
        { "Major Pentatonic", { 0, 2, 4, 7, 9 } },
        { "Minor Pentatonic", { 0, 3, 5, 7, 10 } },
        { "Blues",            { 0, 3, 5, 6, 7, 10 } },
        { "Dorian",           { 0, 2, 3, 5, 7, 9, 10 } },
        { "Phrygian",         { 0, 1, 3, 5, 7, 8, 10 } },
        { "Lydian",           { 0, 2, 4, 6, 7, 9, 11 } },
        { "Mixolydian",       { 0, 2, 4, 5, 7, 9, 10 } },
        { "Chromatic",        { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 } },
    };
    return scales;
}

inline const std::array<const char*, 12>& getKeyNames()
{
    static const std::array<const char*, 12> names { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    return names;
}

inline std::string midiNoteName (int note)
{
    return std::string (getKeyNames()[(size_t) ((note % 12 + 12) % 12)]) + std::to_string (note / 12 - 1);
}

class Scale
{
public:
    Scale() { set (0, 0); }
    Scale (int rootNote, int scaleIndex) { set (rootNote, scaleIndex); }

    void set (int newRoot, int scaleIndex)
    {
        root = ((newRoot % 12) + 12) % 12;
        const auto& scales = getScales();
        const auto& def = scales[(size_t) std::clamp (scaleIndex, 0, (int) scales.size() - 1)];
        inScale.fill (false);
        for (int i : def.intervals)
            inScale[(size_t) ((root + i) % 12)] = true;
    }

    bool contains (int midiNote) const noexcept { return inScale[(size_t) (((midiNote % 12) + 12) % 12)]; }

    // Nearest in-scale MIDI note to a fractional MIDI pitch.
    int nearest (float midi) const noexcept
    {
        const int base = (int) std::lround (midi);
        int best = base;
        float bestDist = 1e9f;
        for (int d = -6; d <= 6; ++d)
        {
            const int cand = base + d;
            const float dist = std::abs ((float) cand - midi);
            if (contains (cand) && dist < bestDist)
            {
                bestDist = dist;
                best = cand;
            }
        }
        return best;
    }

    // Like nearest(), but sticks with `current` unless the pitch has moved clearly
    // closer to another scale note. Stops the target flickering between two notes.
    int nearestWithHysteresis (float midi, int current, float hysteresis) const noexcept
    {
        const int cand = nearest (midi);
        if (current < 0 || cand == current || ! contains (current))
            return cand;
        const float dCur = std::abs (midi - (float) current);
        const float dNew = std::abs (midi - (float) cand);
        return (dCur - dNew) > hysteresis ? cand : current;
    }

private:
    int root = 0;
    std::array<bool, 12> inScale {};
};

} // namespace hum
