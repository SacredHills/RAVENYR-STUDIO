#pragma once
#include <juce_core/juce_core.h>
#include <string>
#include <vector>

/** Measurements a mixing / editing assistant (or anyone) can use instead of ears: levels, loudness, tonal balance and drum hits.
    Plain functions on sample arrays, no UI and no project. */
namespace ff::analysis
{
constexpr int numBands = 6;
/** Band names and edges (Hz) used by Levels::bandDb. */
const char* bandName (int band);
double bandLowHz (int band);
double bandHighHz (int band);

struct Levels
{
    bool silent = true;
    double peakDb = -120.0;       // sample peak, dBFS
    double rmsDb = -120.0;        // over the whole signal
    double lufs = -120.0;         // integrated loudness (ITU-R BS.1770-4: K-weighting, gated); -120 if too short / too quiet
    double crestDb = 0.0;         // peak - rms
    double correlation = 1.0;     // stereo: +1 = mono, 0 = wide, -1 = out of phase (cancels in mono)
    double bandDb[numBands] = {}; // energy of each band relative to the whole signal (0 dB = everything is in that band)
};

/** `right` may be null (mono). */
Levels measure (const float* left, const float* right, size_t numSamples, double sampleRate);

/** Where drum-like hits start (seconds from the first sample), sample-accurate to about a millisecond.
    `sensitivity` 0..1: higher finds softer hits. `minGap` is the shortest time between two hits. */
std::vector<double> detectHits (const float* mono, size_t numSamples, double sampleRate, double sensitivity = 0.5, double minGap = 0.04);

double toDb (double linear);
}
