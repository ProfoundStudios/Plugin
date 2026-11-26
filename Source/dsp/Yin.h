// HumTune - YIN pitch detector (FFT-accelerated difference function).
// Pure C++17, no JUCE dependency, so it can be unit-tested on its own.
#pragma once

#include <complex>
#include <vector>

namespace hum
{

// Minimal in-place radix-2 FFT. Size must be a power of two.
class Fft
{
public:
    explicit Fft (int size = 0) { setSize (size); }
    void setSize (int size);
    int getSize() const noexcept { return n; }
    void forward (std::complex<float>* data) const { transform (data, false); }
    void inverse (std::complex<float>* data) const { transform (data, true); } // scaled by 1/N

private:
    void transform (std::complex<float>* data, bool inverse) const;
    int n = 0;
    std::vector<int> bitrev;
    std::vector<std::complex<float>> twiddles;
};

struct PitchCandidate
{
    float frequency = 0.0f;   // Hz
    float aperiodicity = 1.0f; // CMNDF value at the dip (0 = perfectly periodic)
};

struct PitchFrame
{
    float frequency = 0.0f;    // best estimate in Hz, 0 if none
    float aperiodicity = 1.0f; // lower is more confident
    float rms = 0.0f;
    bool voiced = false;
    std::vector<PitchCandidate> candidates; // filled only if requested
};

// YIN (de Cheveigné & Kawahara, 2002) with parabolic interpolation.
// Works on a frame of `windowSize` samples; the integration window is windowSize / 2.
class Yin
{
public:
    void prepare (double sampleRate, float minF0, float maxF0);

    int getWindowSize() const noexcept { return windowSize; }
    double getSampleRate() const noexcept { return sr; }

    float threshold = 0.15f;        // YIN absolute threshold
    float voicedThreshold = 0.30f;  // aperiodicity above this => unvoiced
    float silenceRms = 0.003f;      // ~ -50 dBFS gate

    // frame must point at getWindowSize() samples.
    PitchFrame analyse (const float* frame, bool collectCandidates = false, int maxCandidates = 5);

private:
    double sr = 44100.0;
    int windowSize = 2048, half = 1024, tauMin = 2, tauMax = 1024;
    Fft fft;
    std::vector<std::complex<float>> bufA, bufB;
    std::vector<float> diff, cmnd, prefix;
};

inline float frequencyToMidi (float hz) noexcept;
inline float midiToFrequency (float midi) noexcept;

} // namespace hum

#include <cmath>

inline float hum::frequencyToMidi (float hz) noexcept { return 69.0f + 12.0f * std::log2 (hz / 440.0f); }
inline float hum::midiToFrequency (float midi) noexcept { return 440.0f * std::exp2 ((midi - 69.0f) / 12.0f); }
