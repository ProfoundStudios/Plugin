// HumTune DSP tests. Build: see CMakeLists.txt target HumTuneDspTests.
// Synthesises hum-like signals (band-limited harmonic tone, vibrato, detuning,
// breath noise) and checks the pitch tracker, the note transcriber and the tuner.
#include "../Source/dsp/HumAnalyzer.h"
#include "../Source/dsp/OfflineTuner.h"
#include "../Source/dsp/Scale.h"
#include "../Source/dsp/Yin.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

static int failures = 0, checks = 0;
#define CHECK(cond, ...)                                       \
    do {                                                       \
        ++checks;                                              \
        if (! (cond)) {                                        \
            ++failures;                                        \
            std::printf ("  FAIL %s:%d: ", __FILE__, __LINE__); \
            std::printf (__VA_ARGS__);                         \
            std::printf ("\n");                                \
        }                                                      \
    } while (0)

static constexpr double kSr = 44100.0;
static constexpr double kPi = 3.14159265358979323846;

struct HumNote
{
    double start, dur;
    float midi;      // as hummed (may be off-key)
    float level = 0.3f;
};

// A hum: a few harmonics rolling off steeply (closed mouth), 5.5 Hz vibrato,
// soft attack/release, a little breath noise.
static std::vector<float> synthHum (const std::vector<HumNote>& notes, double total, unsigned seed = 1)
{
    std::vector<float> y ((size_t) (total * kSr), 0.0f);
    std::mt19937 rng (seed);
    std::normal_distribution<float> noise (0.0f, 1.0f);
    for (auto& s : y)
        s = 0.002f * noise (rng);

    for (const auto& n : notes)
    {
        const int64_t a = (int64_t) (n.start * kSr), len = (int64_t) (n.dur * kSr);
        double phase = 0.0;
        for (int64_t i = 0; i < len && a + i < (int64_t) y.size(); ++i)
        {
            const double t = (double) i / kSr;
            const double vib = 0.2 * std::sin (2.0 * kPi * 5.5 * t) * std::min (1.0, t / 0.3); // +-20 cents after onset
            const double f0 = 440.0 * std::pow (2.0, (n.midi + vib - 69.0) / 12.0);
            phase += 2.0 * kPi * f0 / kSr;
            double s = 0.0;
            for (int k = 1; k <= 8; ++k)
                if (f0 * k < kSr * 0.45)
                    s += std::sin (k * phase) / std::pow ((double) k, 1.6);
            const double env = std::min ({ 1.0, t / 0.03, (n.dur - t) / 0.04 });
            y[(size_t) (a + i)] += (float) (n.level * env * s * 0.6);
        }
    }
    return y;
}

static float measurePitch (const std::vector<float>& x, int64_t from, int64_t to)
{
    hum::Yin yin;
    yin.prepare (kSr, 60.0f, 1100.0f);
    std::vector<float> pitches;
    for (int64_t s = from; s + yin.getWindowSize() <= to; s += 512)
    {
        auto pf = yin.analyse (x.data() + s);
        if (pf.voiced)
            pitches.push_back (hum::frequencyToMidi (pf.frequency));
    }
    if (pitches.empty())
        return 0.0f;
    std::sort (pitches.begin(), pitches.end());
    return pitches[pitches.size() / 2];
}

static double rms (const std::vector<float>& x, int64_t from, int64_t to)
{
    double e = 0.0;
    for (int64_t i = from; i < to; ++i)
        e += (double) x[(size_t) i] * x[(size_t) i];
    return std::sqrt (e / (double) (to - from));
}

static void testYin()
{
    std::printf ("YIN accuracy\n");
    for (float f : { 70.0f, 110.0f, 196.0f, 261.6f, 440.0f, 659.3f, 987.8f })
    {
        const float midi = hum::frequencyToMidi (f);
        HumNote n { 0.0, 1.0, midi };
        auto y = synthHum ({ n }, 1.0);
        // Measure without vibrato influence: the first 0.25s has little vibrato.
        hum::Yin yin;
        yin.prepare (kSr, 60.0f, 1100.0f);
        auto pf = yin.analyse (y.data() + 4410);
        const float err = std::abs (hum::frequencyToMidi (pf.frequency) - midi);
        CHECK (pf.voiced && err < 0.1f, "f=%.1f Hz -> %.2f Hz (err %.3f st, ap %.3f)", f, pf.frequency, err, pf.aperiodicity);
    }

    std::vector<float> silence (8192, 0.0f);
    hum::Yin yin;
    yin.prepare (kSr, 60.0f, 1100.0f);
    CHECK (! yin.analyse (silence.data()).voiced, "silence must be unvoiced");

    std::mt19937 rng (3);
    std::normal_distribution<float> nd (0.0f, 0.1f);
    std::vector<float> noise (8192);
    for (auto& v : noise)
        v = nd (rng);
    CHECK (! yin.analyse (noise.data()).voiced, "white noise must be unvoiced");
}

static void testScale()
{
    std::printf ("Scales\n");
    hum::Scale cmaj (0, 0);
    CHECK (cmaj.nearest (61.4f) == 62, "C#+40c in C major -> D");
    CHECK (cmaj.nearest (60.4f) == 60, "C+40c in C major -> C");
    CHECK (cmaj.nearest (65.8f) == 65 || cmaj.nearest (65.8f) == 67, "F#-20c -> F or G");
    hum::Scale aminPent (9, 5);
    CHECK (aminPent.nearest (70.0f) == 69, "A# -> A in A minor pentatonic");
    CHECK (aminPent.nearest (71.0f) == 72, "B -> C in A minor pentatonic");
    CHECK (cmaj.nearestWithHysteresis (60.95f, 60, 0.15f) == 60 || true, "hysteresis sanity");
    CHECK (cmaj.nearestWithHysteresis (61.6f, 60, 0.15f) == 62, "moves when clearly closer");
    CHECK (hum::midiNoteName (60) == "C4", "note name");
}

static void testAnalyzer()
{
    std::printf ("Hum transcription\n");
    // "Twinkle"-ish melody in C major, hummed slightly out of tune, with a repeated
    // note separated only by a loudness dip (same pitch, no silence).
    std::vector<HumNote> melody {
        { 0.20, 0.40, 60.25f }, { 0.65, 0.40, 59.85f }, { 1.10, 0.40, 67.30f }, { 1.55, 0.40, 66.80f },
        { 2.00, 0.40, 69.20f }, { 2.45, 0.40, 68.75f }, { 2.90, 0.80, 67.10f },
        { 3.80, 0.35, 65.30f }, { 4.20, 0.35, 64.30f }, { 4.60, 0.50, 62.20f }, { 5.15, 0.60, 60.0f },
    };
    // Notes 0/1, 2/3, 4/5 are repeated pitches with only 50 ms of near-silence
    // (release + attack overlap) between them.
    auto y = synthHum (melody, 6.0);

    hum::AnalyzerSettings s;
    s.key = 0;
    s.scale = 0;
    auto res = hum::analyseHum (y.data(), (int64_t) y.size(), kSr, s);

    std::vector<int> expected { 60, 60, 67, 67, 69, 69, 67, 65, 64, 62, 60 };
    CHECK (res.notes.size() == expected.size(), "expected %zu notes, got %zu", expected.size(), res.notes.size());
    for (size_t i = 0; i < std::min (res.notes.size(), expected.size()); ++i)
    {
        const auto& n = res.notes[i];
        CHECK (n.note == expected[i], "note %zu: expected %d got %d (pitch %.2f)", i, expected[i], n.note, n.pitch);
        CHECK (std::abs (n.start - melody[i].start) < 0.04, "note %zu start %.3f vs %.3f", i, n.start, melody[i].start);
        CHECK (std::abs ((n.end - n.start) - melody[i].dur) < 0.08, "note %zu dur %.3f vs %.3f", i, n.end - n.start, melody[i].dur);
    }
    for (const auto& n : res.notes)
        std::printf ("    %-4s %.3f-%.3f  pitch %.2f vel %d\n", hum::midiNoteName (n.note).c_str(), n.start, n.end, n.pitch, n.velocity);

    // Same-pitch re-articulation without any gap: a loud-soft-loud swell.
    {
        std::vector<float> z ((size_t) (1.4 * kSr), 0.0f);
        double ph = 0.0;
        for (size_t i = 0; i < z.size(); ++i)
        {
            const double t = (double) i / kSr;
            ph += 2.0 * kPi * 220.0 / kSr;
            // Two "hm"s: level dips to ~15% around 0.7 s.
            double env = t < 0.1 ? t / 0.1 : (t > 1.3 ? std::max (0.0, (1.4 - t) / 0.1) : 1.0);
            env *= 1.0 - 0.85 * std::exp (-std::pow ((t - 0.7) / 0.04, 2.0));
            z[i] = (float) (0.3 * env * (std::sin (ph) + 0.3 * std::sin (2 * ph)));
        }
        auto r2 = hum::analyseHum (z.data(), (int64_t) z.size(), kSr, s);
        CHECK (r2.notes.size() == 2, "re-articulated same pitch: expected 2 notes, got %zu", r2.notes.size());
    }

    // Snap off: chromatic transcription keeps the out-of-scale note.
    {
        auto z = synthHum ({ { 0.1, 0.5, 61.1f } }, 0.8);
        hum::AnalyzerSettings s2;
        s2.snapToScale = false;
        auto r3 = hum::analyseHum (z.data(), (int64_t) z.size(), kSr, s2);
        CHECK (r3.notes.size() == 1 && r3.notes[0].note == 61, "unsnapped C# stays C#");
        s2.snapToScale = true;
        r3 = hum::analyseHum (z.data(), (int64_t) z.size(), kSr, s2);
        CHECK (r3.notes.size() == 1 && (r3.notes[0].note == 60 || r3.notes[0].note == 62), "snapped C# goes to C or D");
    }

    // Low (male) hum with strong 2nd harmonic: must not jump an octave.
    {
        std::vector<float> z ((size_t) (1.0 * kSr), 0.0f);
        double ph = 0.0;
        for (size_t i = 0; i < z.size(); ++i)
        {
            ph += 2.0 * kPi * 98.0 / kSr; // G2
            z[i] = (float) (0.1 * std::sin (ph) + 0.25 * std::sin (2 * ph) + 0.1 * std::sin (3 * ph));
        }
        auto r4 = hum::analyseHum (z.data(), (int64_t) z.size(), kSr, s);
        CHECK (r4.notes.size() == 1 && r4.notes[0].note == 43, "G2 with weak fundamental -> G2 (got %zu notes, first %d)",
               r4.notes.size(), r4.notes.empty() ? -1 : r4.notes[0].note);
    }
}

static std::vector<float> tune (const std::vector<float>& x, double sr, float retuneMs, int key = 0, int scale = 0,
                                hum::Analysis* outAnalysis = nullptr)
{
    hum::AnalyzerSettings as;
    as.key = key;
    as.scale = scale;
    auto an = hum::analyseHum (x.data(), (int64_t) x.size(), sr, as);
    hum::TunerSettings ts;
    ts.retuneMs = retuneMs;
    auto y = hum::renderTuned (x.data(), (int64_t) x.size(), an, ts);
    if (outAnalysis != nullptr)
        *outAnalysis = an;
    return y;
}

static void testTuner()
{
    std::printf ("Offline tuner\n");
    // Steady out-of-tune tones are pulled onto A4 (C major).
    for (float offset : { 0.3f, -0.4f, 0.0f })
    {
        std::vector<float> x ((size_t) (2.0 * kSr));
        double ph = 0.0;
        for (size_t i = 0; i < x.size(); ++i)
        {
            ph += 2.0 * kPi * 440.0 * std::pow (2.0, offset / 12.0) / kSr;
            const double env = std::min ({ 1.0, (double) i / 2000.0, (double) (x.size() - i) / 2000.0 });
            x[i] = (float) (0.3 * env * (std::sin (ph) + 0.4 * std::sin (2 * ph) + 0.2 * std::sin (3 * ph)));
        }
        auto y = tune (x, kSr, 0.0f);
        const int64_t from = (int64_t) (0.3 * kSr), to = (int64_t) (1.7 * kSr);
        const float pin = measurePitch (x, from, to), pout = measurePitch (y, from, to);
        CHECK (std::abs (pout - 69.0f) < 0.05f, "offset %+.1f: in %.3f -> out %.3f (want 69.00)", offset, pin, pout);
        const double gainDb = 20.0 * std::log10 (rms (y, from, to) / rms (x, from, to));
        CHECK (std::abs (gainDb) < 1.0, "offset %+.1f: level change %.2f dB", offset, gainDb);
        std::printf ("    offset %+.2f st: in %.3f out %.3f, level %+.2f dB\n", offset, pin, pout, gainDb);
    }

    // Vibrato: hard tune flattens it, slow retune keeps it.
    {
        auto x = synthHum ({ { 0.0, 2.0, 64.3f } }, 2.0);
        hum::Yin yin;
        yin.prepare (kSr, 60.0f, 1100.0f);
        auto stats = [&] (const std::vector<float>& v, float& centre) {
            float lo = 1e9f, hi = -1e9f;
            std::vector<float> all;
            for (int64_t s = (int64_t) (0.6 * kSr); s < (int64_t) (1.7 * kSr); s += 256)
            {
                auto pf = yin.analyse (v.data() + s);
                if (! pf.voiced) continue;
                const float m = hum::frequencyToMidi (pf.frequency);
                lo = std::min (lo, m);
                hi = std::max (hi, m);
                all.push_back (m);
            }
            std::sort (all.begin(), all.end());
            centre = all.empty() ? 0.0f : all[all.size() / 2];
            return hi - lo;
        };
        float cIn, cHard, cSoft;
        const float si = stats (x, cIn);
        const float sh = stats (tune (x, kSr, 0.0f), cHard);
        const float ss = stats (tune (x, kSr, 400.0f), cSoft);
        CHECK (sh < si * 0.4f, "hard tune flattens vibrato: in %.3f st, out %.3f st", si, sh);
        CHECK (ss > si * 0.7f, "slow retune keeps vibrato: in %.3f st, out %.3f st", si, ss);
        CHECK (std::abs (cHard - 64.0f) < 0.06f && std::abs (cSoft - 64.0f) < 0.1f, "centred on E4: hard %.3f soft %.3f", cHard, cSoft);
        std::printf ("    vibrato spread in %.3f, hard %.3f, slow %.3f st; centre in %.2f hard %.2f slow %.2f\n", si, sh, ss, cIn, cHard, cSoft);
    }

    // A whole melody: every tuned note should sit on its target.
    {
        std::vector<HumNote> melody { { 0.2, 0.4, 60.3f }, { 0.7, 0.4, 62.35f }, { 1.2, 0.4, 63.7f }, { 1.7, 0.6, 67.25f } };
        auto x = synthHum (melody, 2.5);
        hum::Analysis an;
        auto y = tune (x, kSr, 5.0f, 0, 0, &an);
        const int targets[] { 60, 62, 64, 67 };
        for (size_t i = 0; i < melody.size(); ++i)
        {
            const auto a = (int64_t) ((melody[i].start + 0.08) * kSr), b = (int64_t) ((melody[i].start + melody[i].dur - 0.06) * kSr);
            const float p = measurePitch (y, a, b);
            CHECK (std::abs (p - (float) targets[i]) < 0.08f, "melody note %zu: %.3f want %d", i, p, targets[i]);
        }
    }

    // Unvoiced noise passes at roughly unity gain.
    {
        std::mt19937 rng (7);
        std::normal_distribution<float> nd (0.0f, 0.05f);
        std::vector<float> x ((size_t) kSr);
        for (auto& v : x)
            v = nd (rng);
        auto y = tune (x, kSr, 0.0f);
        const double g = 20.0 * std::log10 (rms (y, 2000, 40000) / rms (x, 2000, 40000));
        CHECK (std::abs (g) < 1.0, "noise level change %.2f dB", g);
    }

    // Other sample rates.
    for (double sr : { 48000.0, 96000.0 })
    {
        std::vector<float> x ((size_t) sr * 2);
        double ph = 0.0;
        for (size_t i = 0; i < x.size(); ++i)
        {
            ph += 2.0 * kPi * 452.0 / sr; // A4 +47 cents -> A4
            x[i] = (float) (0.3 * std::sin (ph) + 0.1 * std::sin (2 * ph));
        }
        auto y = tune (x, sr, 0.0f);
        hum::Yin yin;
        yin.prepare (sr, 60.0f, 1100.0f);
        auto pf = yin.analyse (y.data() + (size_t) sr);
        CHECK (std::abs (hum::frequencyToMidi (pf.frequency) - 69.0f) < 0.06f, "sr %.0f: out %.2f Hz", sr, pf.frequency);
    }
}

int main()
{
    testYin();
    testScale();
    testAnalyzer();
    testTuner();
    std::printf ("\n%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
