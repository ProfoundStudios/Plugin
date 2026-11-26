#include "HumAnalyzer.h"
#include "Yin.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace hum
{

namespace
{
struct State
{
    float midi = 0.0f; // 0 = unvoiced state
    float cost = 0.0f;
};

float median (std::vector<float> v)
{
    if (v.empty())
        return 0.0f;
    const auto mid = v.begin() + (std::ptrdiff_t) (v.size() / 2);
    std::nth_element (v.begin(), mid, v.end());
    return *mid;
}
} // namespace

void assignNotes (std::vector<Note>& notes, const Scale& scale, bool snapToScale)
{
    for (auto& n : notes)
        n.note = std::clamp (snapToScale ? scale.nearest (n.pitch) : (int) std::lround (n.pitch), 0, 127);
}

Analysis analyseHum (const float* x, int64_t numSamples, double sr, const AnalyzerSettings& s,
                     const std::atomic<bool>* cancel)
{
    Analysis out;
    out.sampleRate = sr;
    out.duration = (double) numSamples / sr;

    Yin yin;
    yin.prepare (sr, s.minF0, s.maxF0);
    yin.threshold = 0.2f;
    yin.voicedThreshold = 0.35f;
    yin.silenceRms = 0.0f; // gate below, relative to the take's level

    const int window = yin.getWindowSize();
    const int hop = std::max (1, (int) std::lround (sr * 0.005));
    out.hopSeconds = (double) hop / sr;
    const int64_t numFrames = numSamples / hop + 1;

    // ---- 1. Frame-wise YIN with candidates --------------------------------------
    std::vector<PitchFrame> frames ((size_t) numFrames);
    std::vector<float> buf ((size_t) window);
    float peakRms = 0.0f;
    for (int64_t f = 0; f < numFrames; ++f)
    {
        if (cancel != nullptr && cancel->load())
            return out;
        const int64_t start = f * hop - window / 4; // YIN's estimate sits ~1/4 into the frame
        for (int i = 0; i < window; ++i)
        {
            const int64_t idx = start + i;
            buf[(size_t) i] = (idx >= 0 && idx < numSamples) ? x[idx] : 0.0f;
        }
        frames[(size_t) f] = yin.analyse (buf.data(), true, 5);
        peakRms = std::max (peakRms, frames[(size_t) f].rms);
    }

    // Gate: 40 dB below the loudest frame, and never above -55 dBFS absolute.
    const float gate = std::max (peakRms * 0.01f, 0.0018f);

    // ---- 2. Viterbi decoding ----------------------------------------------------
    const float unvoicedCost = 0.30f;
    const float switchCost = 0.15f;
    const float jumpCostPerSemitone = 0.05f;

    std::vector<std::vector<State>> states ((size_t) numFrames);
    std::vector<std::vector<int>> back ((size_t) numFrames);

    for (int64_t f = 0; f < numFrames; ++f)
    {
        auto& st = states[(size_t) f];
        const auto& pf = frames[(size_t) f];
        const bool loud = pf.rms >= gate;
        st.push_back ({ 0.0f, loud ? unvoicedCost : 0.0f });
        if (loud)
        {
            for (const auto& c : pf.candidates)
            {
                if (c.frequency < s.minF0 || c.frequency > s.maxF0)
                    continue;
                float cost = c.aperiodicity;
                // Favour YIN's own pick, which already prefers the shortest valid period,
                // and penalise sub-harmonics of it (the classic octave-down error).
                const float rel = frequencyToMidi (c.frequency) - frequencyToMidi (pf.frequency);
                if (std::abs (rel) < 0.3f)
                    cost -= 0.08f;
                else if (rel < -11.0f)
                    cost += 0.12f + 0.01f * (-rel - 12.0f);
                st.push_back ({ frequencyToMidi (c.frequency), cost });
            }
        }
    }

    std::vector<float> acc, prevAcc;
    for (int64_t f = 0; f < numFrames; ++f)
    {
        const auto& st = states[(size_t) f];
        auto& bk = back[(size_t) f];
        acc.assign (st.size(), 0.0f);
        bk.assign (st.size(), 0);
        if (f == 0)
        {
            for (size_t j = 0; j < st.size(); ++j)
                acc[j] = st[j].cost;
        }
        else
        {
            const auto& prev = states[(size_t) f - 1];
            for (size_t j = 0; j < st.size(); ++j)
            {
                float best = std::numeric_limits<float>::max();
                int bestI = 0;
                for (size_t i = 0; i < prev.size(); ++i)
                {
                    float t;
                    const bool pv = prev[i].midi > 0.0f, cv = st[j].midi > 0.0f;
                    if (pv && cv)
                        t = jumpCostPerSemitone * std::abs (prev[i].midi - st[j].midi);
                    else if (pv != cv)
                        t = switchCost;
                    else
                        t = 0.0f;
                    const float v = prevAcc[i] + t;
                    if (v < best)
                    {
                        best = v;
                        bestI = (int) i;
                    }
                }
                acc[j] = best + st[j].cost;
                bk[j] = bestI;
            }
        }
        prevAcc = acc;
    }

    std::vector<float> path ((size_t) numFrames, 0.0f);
    if (numFrames > 0)
    {
        int cur = (int) (std::min_element (prevAcc.begin(), prevAcc.end()) - prevAcc.begin());
        for (int64_t f = numFrames - 1; f >= 0; --f)
        {
            path[(size_t) f] = states[(size_t) f][(size_t) cur].midi;
            cur = back[(size_t) f][(size_t) cur];
        }
    }

    // Median-smooth voiced runs (5 frames) to remove single-frame glitches.
    {
        std::vector<float> sm = path;
        for (int64_t f = 0; f < numFrames; ++f)
        {
            if (path[(size_t) f] <= 0.0f)
                continue;
            std::vector<float> w;
            for (int64_t k = f - 2; k <= f + 2; ++k)
                if (k >= 0 && k < numFrames && path[(size_t) k] > 0.0f)
                    w.push_back (path[(size_t) k]);
            sm[(size_t) f] = median (w);
        }
        path.swap (sm);
    }

    out.track.resize ((size_t) numFrames);
    for (int64_t f = 0; f < numFrames; ++f)
        out.track[(size_t) f] = { (double) f * out.hopSeconds, path[(size_t) f], frames[(size_t) f].rms };

    // ---- 3. Note segmentation ---------------------------------------------------
    const double hopMs = out.hopSeconds * 1000.0;
    const int holdFrames = std::max (1, (int) std::lround (s.splitHoldMs / hopMs));
    const int gapFrames = std::max (1, (int) std::lround (25.0 / hopMs));
    const int minFrames = std::max (1, (int) std::lround (s.minNoteMs / hopMs));

    struct Seg
    {
        int64_t a, b; // [a, b)
    };
    std::vector<Seg> segs;

    int64_t f = 0;
    while (f < numFrames)
    {
        while (f < numFrames && path[(size_t) f] <= 0.0f)
            ++f;
        if (f >= numFrames)
            break;

        const int64_t segStart = f;
        std::vector<float> recent; // pitches of the current note so far
        float peak = 0.0f;
        bool dipped = false;
        int64_t dipFrame = -1;
        int64_t devStart = -1;
        int unvoicedRun = 0;
        int64_t g = f;
        int64_t cut = -1;

        for (; g < numFrames; ++g)
        {
            const float p = path[(size_t) g];
            const float r = frames[(size_t) g].rms;

            if (p <= 0.0f)
            {
                if (++unvoicedRun >= gapFrames)
                {
                    cut = g - unvoicedRun + 1;
                    break;
                }
                continue;
            }
            unvoicedRun = 0;

            if (recent.size() >= 3)
            {
                const float ref = median (std::vector<float> (recent.end() - (std::ptrdiff_t) std::min<size_t> (recent.size(), 12), recent.end()));
                if (std::abs (p - ref) > s.splitSemitones)
                {
                    if (devStart < 0)
                        devStart = g;
                    if (g - devStart + 1 >= holdFrames)
                    {
                        cut = devStart;
                        break;
                    }
                }
                else
                    devStart = -1;
            }

            // Re-articulation on the same pitch: loudness falls below 35% of the
            // note's peak, then comes back above 70%.
            peak = std::max (peak, r);
            if (! dipped && r < 0.35f * peak && g - segStart > minFrames)
            {
                dipped = true;
                dipFrame = g;
            }
            else if (dipped && r > 0.7f * peak)
            {
                cut = dipFrame;
                break;
            }
            if (dipped && r < frames[(size_t) dipFrame].rms)
                dipFrame = g;

            if (devStart < 0)
                recent.push_back (p);
        }

        const int64_t end = cut >= 0 ? cut : g;
        if (end > segStart)
            segs.push_back ({ segStart, end });
        f = std::max (end, segStart + 1);
    }

    float maxNoteRms = 1.0e-9f;
    std::vector<float> noteRms;
    for (const auto& sg : segs)
    {
        // Trim trailing unvoiced frames from the segment.
        int64_t b = sg.b;
        while (b > sg.a && path[(size_t) b - 1] <= 0.0f)
            --b;
        if (b - sg.a < minFrames)
            continue;

        std::vector<float> pitches;
        const int64_t len = b - sg.a;
        const int64_t trim = len / 6; // ignore onset/offset glides
        float rmsPeak = 0.0f;
        for (int64_t k = sg.a; k < b; ++k)
        {
            if (path[(size_t) k] > 0.0f && k >= sg.a + trim && k < b - trim)
                pitches.push_back (path[(size_t) k]);
            rmsPeak = std::max (rmsPeak, frames[(size_t) k].rms);
        }
        if (pitches.empty())
            continue;

        Note n;
        n.start = (double) sg.a * out.hopSeconds;
        n.end = (double) b * out.hopSeconds;
        n.pitch = median (pitches);
        out.notes.push_back (n);
        noteRms.push_back (rmsPeak);
        maxNoteRms = std::max (maxNoteRms, rmsPeak);
    }

    for (size_t i = 0; i < out.notes.size(); ++i)
        out.notes[i].velocity = std::clamp ((int) std::lround (40.0 + 87.0 * std::sqrt (noteRms[i] / maxNoteRms)), 1, 127);

    assignNotes (out.notes, Scale (s.key, s.scale), s.snapToScale);
    return out;
}

} // namespace hum
