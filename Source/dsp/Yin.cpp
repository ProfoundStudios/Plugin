#include "Yin.h"

#include <algorithm>
#include <cmath>

namespace hum
{

static constexpr float kPi = 3.14159265358979323846f;

void Fft::setSize (int size)
{
    n = size;
    bitrev.assign ((size_t) std::max (size, 0), 0);
    twiddles.resize ((size_t) std::max (size / 2, 0));
    if (size <= 1)
        return;

    int bits = 0;
    while ((1 << bits) < size)
        ++bits;

    for (int i = 0; i < size; ++i)
    {
        int r = 0;
        for (int b = 0; b < bits; ++b)
            if (i & (1 << b))
                r |= 1 << (bits - 1 - b);
        bitrev[(size_t) i] = r;
    }

    for (int i = 0; i < size / 2; ++i)
        twiddles[(size_t) i] = std::polar (1.0f, -2.0f * kPi * (float) i / (float) size);
}

void Fft::transform (std::complex<float>* data, bool inverse) const
{
    for (int i = 0; i < n; ++i)
        if (i < bitrev[(size_t) i])
            std::swap (data[i], data[bitrev[(size_t) i]]);

    for (int len = 2; len <= n; len <<= 1)
    {
        const int halfLen = len >> 1;
        const int step = n / len;
        for (int start = 0; start < n; start += len)
        {
            for (int k = 0; k < halfLen; ++k)
            {
                auto w = twiddles[(size_t) (k * step)];
                if (inverse)
                    w = std::conj (w);
                const auto u = data[start + k];
                const auto v = data[start + k + halfLen] * w;
                data[start + k] = u + v;
                data[start + k + halfLen] = u - v;
            }
        }
    }

    if (inverse)
    {
        const float scale = 1.0f / (float) n;
        for (int i = 0; i < n; ++i)
            data[i] *= scale;
    }
}

void Yin::prepare (double sampleRate, float minF0, float maxF0)
{
    sr = sampleRate;
    const int needed = (int) std::ceil (2.0 * sampleRate / minF0);
    windowSize = 1;
    while (windowSize < needed)
        windowSize <<= 1;

    half = windowSize / 2;
    tauMax = std::min (half - 1, (int) std::ceil (sampleRate / minF0));
    tauMin = std::max (2, (int) std::floor (sampleRate / maxF0));

    fft.setSize (windowSize * 2);
    bufA.assign ((size_t) windowSize * 2, {});
    bufB.assign ((size_t) windowSize * 2, {});
    diff.assign ((size_t) half + 1, 0.0f);
    cmnd.assign ((size_t) half + 1, 1.0f);
    prefix.assign ((size_t) windowSize + 1, 0.0f);
}

PitchFrame Yin::analyse (const float* x, bool collectCandidates, int maxCandidates)
{
    PitchFrame result;
    const int m = windowSize * 2;

    // Energy prefix sums and RMS.
    prefix[0] = 0.0f;
    double energy = 0.0;
    for (int i = 0; i < windowSize; ++i)
    {
        energy += (double) x[i] * x[i];
        prefix[(size_t) i + 1] = (float) energy;
    }
    result.rms = (float) std::sqrt (energy / windowSize);
    if (result.rms < silenceRms)
        return result;

    // Cross-correlation r(tau) = sum_{j<half} x[j] x[j+tau] via FFT.
    for (int i = 0; i < m; ++i)
    {
        bufA[(size_t) i] = i < windowSize ? std::complex<float> (x[i], 0.0f) : std::complex<float> {};
        bufB[(size_t) i] = i < half ? std::complex<float> (x[i], 0.0f) : std::complex<float> {};
    }
    fft.forward (bufA.data());
    fft.forward (bufB.data());
    for (int i = 0; i < m; ++i)
        bufA[(size_t) i] *= std::conj (bufB[(size_t) i]);
    fft.inverse (bufA.data());

    // Difference function d(tau) = E0 + E_tau - 2 r(tau).
    const float e0 = prefix[(size_t) half];
    diff[0] = 0.0f;
    for (int tau = 1; tau <= tauMax; ++tau)
    {
        const float etau = prefix[(size_t) (tau + half)] - prefix[(size_t) tau];
        diff[(size_t) tau] = std::max (0.0f, e0 + etau - 2.0f * bufA[(size_t) tau].real());
    }

    // Cumulative mean normalised difference.
    cmnd[0] = 1.0f;
    double running = 0.0;
    for (int tau = 1; tau <= tauMax; ++tau)
    {
        running += diff[(size_t) tau];
        cmnd[(size_t) tau] = running > 0.0 ? (float) (diff[(size_t) tau] * tau / running) : 1.0f;
    }

    auto refine = [this] (int tau) -> float
    {
        if (tau <= tauMin || tau >= tauMax)
            return (float) tau;
        const float a = cmnd[(size_t) tau - 1], b = cmnd[(size_t) tau], c = cmnd[(size_t) tau + 1];
        const float denom = a - 2.0f * b + c;
        if (std::abs (denom) < 1e-9f)
            return (float) tau;
        return (float) tau + std::clamp (0.5f * (a - c) / denom, -0.5f, 0.5f);
    };

    // Absolute threshold: first dip below threshold, then walk to its local minimum.
    int best = -1;
    for (int tau = tauMin; tau <= tauMax; ++tau)
    {
        if (cmnd[(size_t) tau] < threshold)
        {
            while (tau + 1 <= tauMax && cmnd[(size_t) tau + 1] < cmnd[(size_t) tau])
                ++tau;
            best = tau;
            break;
        }
    }

    if (best < 0) // no dip below threshold: fall back to the global minimum
    {
        best = tauMin;
        for (int tau = tauMin + 1; tau <= tauMax; ++tau)
            if (cmnd[(size_t) tau] < cmnd[(size_t) best])
                best = tau;
    }

    result.aperiodicity = cmnd[(size_t) best];
    result.frequency = (float) (sr / refine (best));
    result.voiced = result.aperiodicity < voicedThreshold;

    if (collectCandidates)
    {
        // All CMNDF dips, plus YIN's own pick (which a purely periodic signal could
        // otherwise push out of the list: multiples of the period dip just as low).
        result.candidates.push_back ({ result.frequency, result.aperiodicity });
        for (int tau = tauMin + 1; tau < tauMax; ++tau)
        {
            const float v = cmnd[(size_t) tau];
            if (tau != best && v < 0.6f && v <= cmnd[(size_t) tau - 1] && v < cmnd[(size_t) tau + 1])
                result.candidates.push_back ({ (float) (sr / refine (tau)), v });
        }
        std::sort (result.candidates.begin() + 1, result.candidates.end(),
                   [] (const PitchCandidate& a, const PitchCandidate& b) { return a.aperiodicity < b.aperiodicity; });
        if ((int) result.candidates.size() > maxCandidates)
            result.candidates.resize ((size_t) maxCandidates);
    }

    return result;
}

} // namespace hum
