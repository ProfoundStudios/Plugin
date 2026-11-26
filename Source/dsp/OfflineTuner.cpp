#include "OfflineTuner.h"
#include "Yin.h"

#include <algorithm>
#include <cmath>

namespace hum
{

std::vector<float> computeCorrection (const Analysis& a, const TunerSettings& s)
{
    const size_t numFrames = a.track.size();
    std::vector<float> corr (numFrames, 0.0f);
    if (numFrames == 0)
        return corr;

    const float hopMs = (float) (a.hopSeconds * 1000.0);
    const float alpha = s.retuneMs <= 0.5f ? 1.0f : 1.0f - std::exp (-hopMs / s.retuneMs);

    // Which note (if any) each frame belongs to.
    std::vector<int> noteOf (numFrames, -1);
    for (size_t i = 0; i < a.notes.size(); ++i)
    {
        const auto& n = a.notes[i];
        const auto f0 = (size_t) std::max (0.0, std::floor (n.start / a.hopSeconds));
        const auto f1 = std::min (numFrames, (size_t) std::ceil (n.end / a.hopSeconds));
        for (size_t f = f0; f < f1; ++f)
            noteOf[f] = (int) i;
    }

    float c = 0.0f;
    int prevNote = -1;
    for (size_t f = 0; f < numFrames; ++f)
    {
        const float midi = a.track[f].midi;
        const int ni = noteOf[f];
        if (midi <= 0.0f)
        {
            corr[f] = 0.0f;
            continue;
        }
        if (ni >= 0)
        {
            const auto& n = a.notes[(size_t) ni];
            if (ni != prevNote)
                c = (float) n.note - n.pitch; // centre the note straight away at its onset
            prevNote = ni;
            const float desired = (float) n.note - midi;
            c += (desired - c) * alpha;
        }
        // Voiced frames outside any note (short blips, glides) keep the last correction.
        corr[f] = c * s.amount;
    }
    return corr;
}

std::vector<float> renderTuned (const float* x, int64_t n, const Analysis& a, const TunerSettings& s,
                                const std::atomic<bool>* cancel)
{
    std::vector<float> y ((size_t) std::max<int64_t> (n, 0), 0.0f);
    if (n <= 0 || a.track.empty())
    {
        std::copy (x, x + std::max<int64_t> (n, 0), y.begin());
        return y;
    }

    const double sr = a.sampleRate;
    const auto corr = computeCorrection (a, s);
    const double unvoicedPeriod = sr / 200.0;
    const double maxPeriod = sr / 50.0;
    const double hopSamples = a.hopSeconds * sr;
    const size_t numFrames = a.track.size();

    auto frameInfo = [&] (double t, double& period, double& ratio)
    {
        const double pos = t / hopSamples;
        const auto f = (size_t) std::clamp (pos, 0.0, (double) (numFrames - 1));
        const size_t g = std::min (f + 1, numFrames - 1);
        const float m0 = a.track[f].midi, m1 = a.track[g].midi;
        if (m0 <= 0.0f)
        {
            period = unvoicedPeriod;
            ratio = 1.0;
            return;
        }
        const double frac = (m1 > 0.0f) ? std::clamp (pos - (double) f, 0.0, 1.0) : 0.0;
        const double midi = m0 + frac * (m1 - m0);
        const double shift = corr[f] + frac * (corr[g] - corr[f]);
        period = std::clamp (sr / midiToFrequency ((float) midi), 16.0, maxPeriod);
        ratio = std::exp2 (shift / 12.0);
    };

    std::vector<float> wsum ((size_t) n, 0.0f);
    double synth = 0.0, ana = 0.0;
    int64_t counter = 0;
    while (synth < (double) n)
    {
        if ((++counter & 4095) == 0 && cancel != nullptr && cancel->load())
            break;

        double period, ratio;
        frameInfo (synth, period, ratio);

        if (ana < synth - 2.0 * period || ana > synth + period)
            ana = synth;
        while (std::abs (ana + period - synth) <= std::abs (ana - synth))
            ana += period;

        const auto sc = (int64_t) std::llround (synth);
        const auto ac = (int64_t) std::llround (ana);
        const int half = (int) std::lround (period);
        for (int k = -half + 1; k < half; ++k)
        {
            const int64_t si = sc + k, ai = ac + k;
            if (si < 0 || si >= n)
                continue;
            const float w = 0.5f * (1.0f + std::cos (3.14159265f * (float) k / (float) half));
            y[(size_t) si] += w * ((ai >= 0 && ai < n) ? x[ai] : 0.0f);
            wsum[(size_t) si] += w;
        }
        synth += period / std::clamp (ratio, 0.25, 4.0);
    }

    for (int64_t i = 0; i < n; ++i)
    {
        const float w = wsum[(size_t) i];
        y[(size_t) i] = w > 1.0e-4f ? y[(size_t) i] / std::max (w, 0.5f) : 0.0f;
    }
    return y;
}

} // namespace hum
