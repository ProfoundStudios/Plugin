// Shared helpers for the host and workflow tests.
#pragma once
#include "../Source/dsp/Yin.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <cmath>
#include <cstdio>

namespace
{
constexpr double sr = 44100.0;
constexpr int block = 512;
int failures = 0;

void check (bool ok, const juce::String& what)
{
    std::printf ("  [%s] %s\n", ok ? " OK " : "FAIL", what.toRawUTF8());
    if (! ok)
        ++failures;
}

struct FakePlayHead : juce::AudioPlayHead
{
    int64_t pos = 0;
    bool playing = true;
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        info.setIsPlaying (playing);
        info.setTimeInSamples (pos);
        info.setTimeInSeconds ((double) pos / sr);
        info.setBpm (120.0);
        info.setPpqPosition ((double) pos / sr * 2.0);
        info.setTimeSignature (TimeSignature { 4, 4 });
        return info;
    }
};

// Hummed melody, slightly off key: C4+30c, E4-35c, G4+25c (C major).
float humSample (int64_t i)
{
    const double t = (double) i / sr;
    struct N { double a, b, midi; } notes[] { { 0.5, 1.2, 60.3 }, { 1.4, 2.1, 63.65 }, { 2.3, 3.2, 67.25 } };
    for (auto& n : notes)
        if (t >= n.a && t < n.b)
        {
            const double f = 440.0 * std::pow (2.0, (n.midi - 69.0) / 12.0);
            const double env = std::min ({ 1.0, (t - n.a) / 0.03, (n.b - t) / 0.03 });
            const double ph = 2.0 * juce::MathConstants<double>::pi * f * (t - n.a);
            return (float) (0.3 * env * (std::sin (ph) + 0.35 * std::sin (2 * ph) + 0.15 * std::sin (3 * ph)));
        }
    return 0.0f;
}

juce::TextButton* findButton (juce::Component& root, const juce::String& text)
{
    for (auto* c : root.getChildren())
    {
        if (auto* b = dynamic_cast<juce::TextButton*> (c); b != nullptr && b->getButtonText() == text)
            return b;
        if (auto* b = findButton (*c, text))
            return b;
    }
    return nullptr;
}

std::vector<float> run (juce::AudioProcessor& p, FakePlayHead& ph, double seconds, bool feedHum)
{
    std::vector<float> out;
    juce::AudioBuffer<float> buf (2, block);
    juce::MidiBuffer midi;
    ph.pos = 0;
    for (int64_t start = 0; start < (int64_t) (seconds * sr); start += block)
    {
        for (int i = 0; i < block; ++i)
        {
            const float v = feedHum ? humSample (start + i) : 0.0f;
            buf.setSample (0, i, v);
            buf.setSample (1, i, v);
        }
        p.processBlock (buf, midi);
        for (int i = 0; i < block; ++i)
            out.push_back (buf.getSample (0, i));
        ph.pos += block;
    }
    return out;
}

float pitchAt (const std::vector<float>& y, double t0, double t1)
{
    hum::Yin yin;
    yin.prepare (sr, 60.0f, 1100.0f);
    std::vector<float> ps;
    for (auto s = (size_t) (t0 * sr); s + (size_t) yin.getWindowSize() < (size_t) (t1 * sr); s += 1024)
        if (auto pf = yin.analyse (y.data() + s); pf.voiced)
            ps.push_back (hum::frequencyToMidi (pf.frequency));
    if (ps.empty())
        return 0.0f;
    std::sort (ps.begin(), ps.end());
    return ps[ps.size() / 2];
}

void waitForAnalysis()
{
    juce::MessageManager::getInstance()->runDispatchLoopUntil (4000);
}

void checkTuned (const std::vector<float>& y, const char* label)
{
    const float expect[] { 60.0f, 64.0f, 67.0f };
    const double spans[][2] { { 0.6, 1.1 }, { 1.5, 2.0 }, { 2.4, 3.1 } };
    for (int i = 0; i < 3; ++i)
    {
        const float p = pitchAt (y, spans[i][0], spans[i][1]);
        check (std::abs (p - expect[i]) < 0.08f,
               juce::String (label) + ": note " + juce::String (i + 1) + " plays at " + juce::String (p, 3) + " (want " + juce::String (expect[i], 0) + ")");
    }
}
} // namespace

