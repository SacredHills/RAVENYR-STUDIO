#include "AudioAnalysis.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <cmath>

namespace ff::analysis
{
namespace
{
const double edges[numBands + 1] = { 20.0, 120.0, 400.0, 1500.0, 5000.0, 10000.0, 24000.0 };
const char* names[numBands] = { "low (20-120 Hz)", "low-mid (120-400 Hz)", "mid (400-1.5k)", "upper-mid (1.5k-5k)", "presence (5k-10k)", "air (10k+)" };

struct Biquad
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    double process (double x) { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
};

// the two K-weighting stages of BS.1770 (a high shelf and a high pass), designed for any sample rate
Biquad kShelf (double fs)
{
    const double G = 3.999843853973347, Q = 0.7071752369554196, f0 = 1681.974450955533;
    const double K = std::tan (juce::MathConstants<double>::pi * f0 / fs), Vh = std::pow (10.0, G / 20.0), Vb = std::pow (Vh, 0.4996667741545416);
    const double a0 = 1.0 + K / Q + K * K;
    Biquad b;
    b.b0 = (Vh + Vb * K / Q + K * K) / a0;
    b.b1 = 2.0 * (K * K - Vh) / a0;
    b.b2 = (Vh - Vb * K / Q + K * K) / a0;
    b.a1 = 2.0 * (K * K - 1.0) / a0;
    b.a2 = (1.0 - K / Q + K * K) / a0;
    return b;
}
Biquad kHighpass (double fs)
{
    const double Q = 0.5003270373253953, f0 = 38.13547087613982;
    const double K = std::tan (juce::MathConstants<double>::pi * f0 / fs);
    const double a0 = 1.0 + K / Q + K * K;
    Biquad b;
    b.b0 = 1.0; b.b1 = -2.0; b.b2 = 1.0;
    b.a1 = 2.0 * (K * K - 1.0) / a0;
    b.a2 = (1.0 - K / Q + K * K) / a0;
    return b;
}

double integratedLufs (const float* l, const float* r, size_t n, double fs)
{
    const size_t block = (size_t) std::llround (0.4 * fs), hop = block / 4;
    if (n < block || hop == 0) return -120.0;
    // mean square of each K-weighted channel, per 100 ms step
    std::vector<double> stepsL, stepsR;
    Biquad sl1 = kShelf (fs), sl2 = kHighpass (fs), sr1 = sl1, sr2 = sl2;
    const size_t step = hop;
    double accL = 0, accR = 0;
    size_t inStep = 0;
    for (size_t i = 0; i < n; ++i)
    {
        const double a = sl2.process (sl1.process (l[i]));
        accL += a * a;
        if (r != nullptr) { const double b = sr2.process (sr1.process (r[i])); accR += b * b; }
        if (++inStep == step) { stepsL.push_back (accL / (double) step); stepsR.push_back (accR / (double) step); accL = accR = 0; inStep = 0; }
    }
    const size_t perBlock = 4;
    if (stepsL.size() < perBlock) return -120.0;
    std::vector<double> power;   // loudness power of each 400 ms block
    for (size_t i = 0; i + perBlock <= stepsL.size(); ++i)
    {
        double sl = 0, sr = 0;
        for (size_t k = 0; k < perBlock; ++k) { sl += stepsL[i + k]; sr += stepsR[i + k]; }
        power.push_back ((sl + (r != nullptr ? sr : 0.0)) / (double) perBlock);
    }
    auto loud = [] (double p) { return -0.691 + 10.0 * std::log10 (juce::jmax (p, 1.0e-12)); };
    double sum = 0; int cnt = 0;
    for (auto p : power) if (loud (p) > -70.0) { sum += p; ++cnt; }
    if (cnt == 0) return -120.0;
    const double gateRel = loud (sum / cnt) - 10.0;
    sum = 0; cnt = 0;
    for (auto p : power) if (loud (p) > gateRel) { sum += p; ++cnt; }
    return cnt == 0 ? -120.0 : loud (sum / cnt);
}
} // namespace

const char* bandName (int b) { return names[juce::jlimit (0, numBands - 1, b)]; }
double bandLowHz (int b) { return edges[juce::jlimit (0, numBands - 1, b)]; }
double bandHighHz (int b) { return edges[juce::jlimit (0, numBands - 1, b) + 1]; }
double toDb (double x) { return x <= 1.0e-6 ? -120.0 : 20.0 * std::log10 (x); }

Levels measure (const float* l, const float* r, size_t n, double fs)
{
    Levels out;
    if (l == nullptr || n == 0 || fs <= 0) return out;
    double peak = 0, sumSq = 0, sumL = 0, sumR = 0, sumLR = 0;
    for (size_t i = 0; i < n; ++i)
    {
        const double a = l[i], b = r != nullptr ? r[i] : a;
        peak = juce::jmax (peak, std::abs (a), std::abs (b));
        sumSq += 0.5 * (a * a + b * b);
        sumL += a * a; sumR += b * b; sumLR += a * b;
    }
    out.peakDb = toDb (peak);
    out.rmsDb = toDb (std::sqrt (sumSq / (double) n));
    out.silent = peak < 1.0e-5;
    out.crestDb = out.silent ? 0.0 : out.peakDb - out.rmsDb;
    out.correlation = (r == nullptr || sumL < 1.0e-12 || sumR < 1.0e-12) ? 1.0 : sumLR / std::sqrt (sumL * sumR);
    if (out.silent) return out;
    out.lufs = integratedLufs (l, r, n, fs);

    // tonal balance: averaged power spectrum (4096-point frames, 50 % overlap) summed into the bands
    constexpr int order = 12, size = 1 << order;
    juce::dsp::FFT fft (order);
    std::vector<float> frame ((size_t) size * 2);
    std::vector<double> power (size / 2 + 1, 0.0);
    std::vector<float> window ((size_t) size);
    for (int i = 0; i < size; ++i) window[(size_t) i] = 0.5f - 0.5f * std::cos (2.0f * juce::MathConstants<float>::pi * (float) i / (float) size);
    int frames = 0;
    const size_t hop = size / 2, maxFrames = 400;   // long files: 400 frames spread over the whole thing
    const size_t total = n >= (size_t) size ? (n - (size_t) size) / hop + 1 : 1;
    const size_t stride = std::max<size_t> (1, total / maxFrames);
    for (size_t f = 0; f < total; f += stride)
    {
        const size_t pos = f * hop;
        std::fill (frame.begin(), frame.end(), 0.0f);
        for (int i = 0; i < size && pos + (size_t) i < n; ++i)
        {
            const float v = r != nullptr ? 0.5f * (l[pos + (size_t) i] + r[pos + (size_t) i]) : l[pos + (size_t) i];
            frame[(size_t) i] = v * window[(size_t) i];
        }
        fft.performRealOnlyForwardTransform (frame.data());
        for (int k = 0; k <= size / 2; ++k)
        {
            const double re = frame[(size_t) k * 2], im = frame[(size_t) k * 2 + 1];
            power[(size_t) k] += re * re + im * im;
        }
        ++frames;
    }
    double bandPower[numBands] = {}, all = 0;
    for (int k = 1; k <= size / 2; ++k)
    {
        const double hz = (double) k * fs / size;
        for (int b = 0; b < numBands; ++b)
            if (hz >= edges[b] && hz < edges[b + 1]) { bandPower[b] += power[(size_t) k]; break; }
    }
    for (int b = 0; b < numBands; ++b) all += bandPower[b];
    for (int b = 0; b < numBands; ++b) out.bandDb[b] = all > 0 ? 10.0 * std::log10 (juce::jmax (bandPower[b] / all, 1.0e-12)) : -120.0;
    return out;
}

std::vector<double> detectHits (const float* x, size_t n, double fs, double sensitivity, double minGap)
{
    std::vector<double> hits;
    if (x == nullptr || n == 0 || fs <= 0) return hits;
    sensitivity = juce::jlimit (0.0, 1.0, sensitivity);
    const size_t hop = std::max<size_t> (1, (size_t) std::llround (fs * 0.001));   // 1 ms
    const size_t frames = n / hop;
    if (frames < 20) return hits;

    std::vector<double> env (frames);
    double globalPeak = 0;
    for (size_t k = 0; k < frames; ++k)
    {
        double m = 0;
        for (size_t i = 0; i < hop; ++i) m = juce::jmax (m, (double) std::abs (x[k * hop + i]));
        env[k] = m;
        globalPeak = juce::jmax (globalPeak, m);
    }
    if (globalPeak < 1.0e-4) return hits;

    const double thresholdDb = 18.0 - 10.0 * sensitivity;                         // a hit rises this far above what came just before
    const double floorLin = globalPeak * std::pow (10.0, (-30.0 - 22.0 * sensitivity) / 20.0);   // and is not just the noise floor
    const size_t refractory = std::max<size_t> (1, (size_t) std::llround (minGap * 1000.0));
    size_t lastHit = 0;
    bool haveHit = false;
    for (size_t k = 14; k + 1 < frames; ++k)
    {
        if (haveHit && k - lastHit < refractory) continue;
        if (env[k] < floorLin) continue;
        // reference: the loudest of the 12 ms that ended 2 ms ago (a ringing previous hit counts, so decays are not hits)
        double ref = 0;
        for (size_t j = k - 14; j + 2 <= k; ++j) ref = juce::jmax (ref, env[j]);
        const double rise = 20.0 * std::log10 ((env[k] + 1.0e-9) / (ref + 1.0e-9));
        if (rise < thresholdDb) continue;
        // the hit's peak within the next 6 ms, then the first sample that reaches a quarter of it
        double peak = 0;
        const size_t from = (k - 1) * hop, to = juce::jmin (n, (k + 6) * hop);
        for (size_t i = from; i < to; ++i) peak = juce::jmax (peak, (double) std::abs (x[i]));
        size_t at = from;
        for (size_t i = from; i < to; ++i) if (std::abs (x[i]) >= 0.25 * peak) { at = i; break; }
        hits.push_back ((double) at / fs);
        lastHit = k;
        haveHit = true;
    }
    return hits;
}
} // namespace ff::analysis
