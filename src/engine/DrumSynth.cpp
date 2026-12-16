#include "DrumSynth.h"
#include "core/DrumModel.h"
#include <cmath>

namespace ff
{
using namespace drums;

namespace
{
constexpr double twoPi = juce::MathConstants<double>::twoPi;
// inharmonic oscillator set (classic analogue hi-hat / cymbal ratios)
constexpr double metalFreqs[6] = { 205.3, 304.4, 369.6, 522.7, 540.0, 800.0 };

/** Decay time (seconds to -60 dB / 7) and overall length of each piece. */
double decayOf (int piece)
{
    switch (piece)
    {
        case kick: return 0.30;
        case kick2: return 0.22;
        case snare: return 0.16;
        case sideStick: return 0.035;
        case clap: return 0.13;
        case hhClosed: return 0.045;
        case hhPedal: return 0.03;
        case hhOpen: return 0.42;
        case tomHigh: return 0.32;
        case tomMid: return 0.38;
        case tomLow: return 0.45;
        case tomFloor: return 0.55;
        case crash: return 1.25;
        case crash2: return 1.05;
        case china: return 0.9;
        case splash: return 0.38;
        case ride: return 2.2;
        case rideBell: return 1.2;
        case cowbell: return 0.12;
        default: return 0.2;
    }
}

/** The Metal set's decays (same meaning as decayOf): tighter low end, shorter hats, longer trashier cymbals. */
double decayOfMetal (int piece)
{
    switch (piece)
    {
        case kick: return 0.105;
        case kick2: return 0.085;
        case snare: return 0.085;
        case hhClosed: return 0.014;
        case hhPedal: return 0.012;
        case hhOpen: return 0.17;
        case tomHigh: return 0.15;
        case tomMid: return 0.18;
        case tomLow: return 0.22;
        case tomFloor: return 0.28;
        case crash: return 0.85;
        case crash2: return 0.75;
        case china: return 0.42;
        case splash: return 0.17;
        case ride: return 0.5;
        case rideBell: return 0.38;
        default: return decayOf (piece);
    }
}
} // namespace

void DrumSynth::Svf::set (double sampleRate, double fc, double q) noexcept
{
    fc = juce::jlimit (20.0, sampleRate * 0.45, fc);
    g = (float) std::tan (juce::MathConstants<double>::pi * fc / sampleRate);
    k = (float) (1.0 / q);
    a1 = 1.0f / (1.0f + g * (g + k));
    a2 = g * a1;
    a3 = g * a2;
}

DrumSynth::Svf::Out DrumSynth::Svf::process (float x) noexcept
{
    const float v3 = x - ic2;
    const float v1 = a1 * ic1 + a2 * v3;
    const float v2 = ic2 + a2 * ic1 + a3 * v3;
    ic1 = 2.0f * v1 - ic1;
    ic2 = 2.0f * v2 - ic2;
    return { v2, v1, x - k * v1 - v2 };
}

DrumSynth::DrumSynth()
{
    for (int i = 0; i < maxPieces; ++i)
    {
        pieceGain[(size_t) i] = 1.0f;
        piecePan[(size_t) i] = i < (int) drums::numPieces ? pieceInfo (i).pan : 0.0f;
        piecePeak[(size_t) i] = 0.0f;
    }
}

DrumSynth::Mix DrumSynth::currentMix() const noexcept
{
    Mix m;
    for (int i = 0; i < maxPieces; ++i) { m.gain[(size_t) i] = pieceGain[(size_t) i].load(); m.pan[(size_t) i] = piecePan[(size_t) i].load(); }
    return m;
}

void DrumSynth::prepare (double sampleRate)
{
    sr = sampleRate > 0.0 ? sampleRate : 48000.0;
    for (auto& v : voices) v.active = false;
}

float DrumSynth::noise() noexcept
{
    rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
    return (float) (rng & 0xffffff) / 8388608.0f - 1.0f;
}

void DrumSynth::setSample (int piece, const juce::AudioBuffer<float>* sample) noexcept
{
    if (! juce::isPositiveAndBelow (piece, maxPieces)) return;
    for (auto& v : voices)
        if (v.active && v.piece == piece) v.active = false;
    samples[(size_t) piece] = sample;
}

void DrumSynth::allNotesOff() noexcept
{
    for (auto& v : voices)
        if (v.active) v.chokeRate = (float) (1.0 / (0.01 * sr));
}

int DrumSynth::activeVoices() const noexcept
{
    int n = 0;
    for (auto& v : voices) n += v.active ? 1 : 0;
    return n;
}

void DrumSynth::trigger (int piece, float velocity) noexcept
{
    piece = juce::jlimit (0, (int) numPieces - 1, piece);
    const int group = pieceInfo (piece).chokeGroup;
    // hi-hat: any hat hit chokes the ringing ones; any repeated piece cuts its previous voice softly
    for (auto& v : voices)
        if (v.active && ((group != 0 && pieceInfo (v.piece).chokeGroup == group) || v.piece == piece))
            v.chokeRate = (float) (1.0 / ((v.piece == piece && piece >= crash) ? 0.08 * sr : 0.012 * sr));

    Voice* slot = nullptr;
    for (auto& v : voices)
        if (! v.active) { slot = &v; break; }
    if (slot == nullptr)
    {
        slot = &voices[0];
        for (auto& v : voices)
            if (v.order < slot->order) slot = &v;
    }
    auto& v = *slot;
    v = Voice();
    v.active = true;
    v.piece = piece;
    v.vel = juce::jlimit (0.02f, 1.0f, velocity);
    v.order = ++counter;
    v.metal = style.load (std::memory_order_relaxed) == 1;
    v.length = (v.metal ? decayOfMetal (piece) : decayOf (piece)) * 7.0 + 0.02;
    v.sample = samples[(size_t) piece];
    if (v.sample != nullptr) v.length = (double) v.sample->getNumSamples() / sr + 0.001;
    const float pan = juce::jlimit (-1.0f, 1.0f, piecePan[(size_t) piece].load (std::memory_order_relaxed));
    const float pg = juce::jmax (0.0f, pieceGain[(size_t) piece].load (std::memory_order_relaxed));
    const float a = (pan + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
    v.gainL = std::cos (a) * 1.41421356f * pg;
    v.gainR = std::sin (a) * 1.41421356f * pg;
    for (size_t i = 0; i < v.phase.size(); ++i) v.phase[i] = (double) ((rng >> (i * 4)) & 0xff) / 256.0;

    if (v.metal)
    {
        switch (piece)
        {
            case kick: case kick2: v.f1.set (sr, 3600.0, 1.1); break;          // the beater's click
            case snare: v.f1.set (sr, 2300.0, 0.8); v.f2.set (sr, 5200.0, 1.3); break;
            case tomHigh: case tomMid: case tomLow: case tomFloor: v.f1.set (sr, 2200.0, 1.0); break;
            case hhClosed: case hhPedal: case hhOpen: v.f1.set (sr, 8200.0, 0.7); v.f2.set (sr, 11500.0, 1.3); break;
            case crash: v.f1.set (sr, 3300.0, 0.7); v.f2.set (sr, 9500.0, 0.8); break;
            case crash2: v.f1.set (sr, 3700.0, 0.7); v.f2.set (sr, 10500.0, 0.8); break;
            case splash: v.f1.set (sr, 5200.0, 0.7); v.f2.set (sr, 12000.0, 0.8); break;
            case china: v.f1.set (sr, 2200.0, 0.8); v.f2.set (sr, 6500.0, 1.0); break;
            case ride: v.f1.set (sr, 5600.0, 0.7); v.f2.set (sr, 9000.0, 0.9); break;
            default: break;
        }
        const double md = decayOfMetal (piece);
        switch (piece)
        {
            // a cymbal is a dense, irregular wash, not a set of tones: the partials are short and quiet, and mostly ring-modulate the noise
            case crash:  setupModes (v, 420.0, 46, 0.55, 0.03, md * 0.35, 0.22, false); v.modeGain = 0.14f; break;
            case crash2: setupModes (v, 470.0, 46, 0.55, 0.03, md * 0.35, 0.22, false); v.modeGain = 0.14f; break;
            case splash: setupModes (v, 800.0, 44, 0.55, 0.03, md * 0.4, 0.22, false); v.modeGain = 0.14f; break;
            case china:  setupModes (v, 350.0, 46, 0.6, 0.03, md * 0.35, 0.2, false); v.modeGain = 0.16f; break;
            case ride:   setupModes (v, 600.0, 40, 0.55, 0.08, md * 0.3, 0.2, false); v.modeGain = 0.14f; break;
            case hhClosed: case hhPedal: setupModes (v, 1900.0, 40, 0.5, 0.03, md * 0.5, 0.2, false); v.modeGain = 0.12f; break;   // a click, not tones
            case hhOpen: setupModes (v, 1900.0, 44, 0.5, 0.03, md * 0.4, 0.2, false); v.modeGain = 0.14f; break;   // a wash, not tones
            case tomHigh: setupModes (v, 185.0, 8, 0, 0, md, 0, true); v.modeGain = 1.0f; break;
            case tomMid:  setupModes (v, 145.0, 8, 0, 0, md, 0, true); v.modeGain = 1.0f; break;
            case tomLow:  setupModes (v, 112.0, 8, 0, 0, md, 0, true); v.modeGain = 1.0f; break;
            case tomFloor: setupModes (v, 84.0, 8, 0, 0, md, 0, true); v.modeGain = 1.0f; break;
            default: break;
        }
        if (piece == kick || piece == kick2 || piece == snare || (piece >= tomHigh && piece <= tomFloor) || (piece >= hhClosed && piece <= hhOpen && piece != sideStick)
            || piece == crash || piece == crash2 || piece == splash || piece == china || piece == ride)
            return;
    }
    switch (piece)
    {
        case snare: v.f1.set (sr, 1800.0, 0.7); break;
        case sideStick: v.f1.set (sr, 1900.0, 3.0); break;
        case clap: v.f1.set (sr, 1150.0, 1.4); break;
        case hhClosed: case hhPedal: case hhOpen: v.f1.set (sr, 7200.0, 0.7); v.f2.set (sr, 10500.0, 1.2); break;
        case crash: case crash2: case splash: v.f1.set (sr, 3800.0, 0.7); v.f2.set (sr, 9000.0, 0.6); break;
        case china: v.f1.set (sr, 2400.0, 1.6); break;
        case ride: v.f1.set (sr, 5200.0, 0.7); break;
        case rideBell: v.f1.set (sr, 2500.0, 0.8); break;
        case cowbell: v.f1.set (sr, 2600.0, 2.0); break;
        default: v.f1.set (sr, 4000.0, 0.7); break;
    }
}

/** Fills the voice's modal bank. Cymbals / hats: `count` inharmonic partials from f0 upwards (a golden-ratio jitter keeps them
    irregular), the higher ones quieter (tilt) and shorter (highDecay: how much faster the top partial dies). Membrane: the
    overtone ratios of a drum head. All partials are real sines (no aliasing), which is what makes this sound like metal
    instead of the square-wave "chiptune" shimmer. */
void DrumSynth::setupModes (Voice& v, double f0, int count, double spread, double tilt, double decay, double highDecay, bool membrane) noexcept
{
    static constexpr double headRatio[] = { 1.0, 1.593, 2.136, 2.296, 2.653, 2.918, 3.156, 3.501 };
    static constexpr double headAmp[] = { 0.0, 0.5, 0.3, 0.26, 0.16, 0.12, 0.08, 0.06 };   // the fundamental is played by the glide sine
    int n = 0;
    for (int k = 0; k < count && n < Voice::maxModes; ++k)
    {
        double f, a, d;
        if (membrane)
        {
            if (k >= 8) break;
            f = f0 * headRatio[k];
            a = headAmp[k];
            d = decay / (1.0 + 0.55 * k);
        }
        else
        {
            const double u = std::fmod ((k + 1) * 0.6180339887, 1.0);
            f = f0 * (1.0 + (k + 1) * spread * (0.55 + 0.9 * u));
            a = 1.0 / (1.0 + tilt * k);
            d = decay / (1.0 + highDecay * k);
        }
        if (f > sr * 0.45 || a <= 0.0) continue;
        const double w = twoPi * f / sr;
        const double g = std::exp (-1.0 / (juce::jmax (0.002, d) * sr));
        const double ph = twoPi * (double) ((rng = rng * 1664525u + 1013904223u) >> 8) / 16777216.0;
        v.cr[(size_t) n] = g * std::cos (w);
        v.ci[(size_t) n] = g * std::sin (w);
        v.zr[(size_t) n] = a * std::cos (ph);
        v.zi[(size_t) n] = a * std::sin (ph);
        ++n;
    }
    v.nModes = n;
}

float DrumSynth::modalSum (Voice& v) noexcept
{
    double s = 0.0;
    for (int k = 0; k < v.nModes; ++k)
    {
        const size_t i = (size_t) k;
        const double r = v.zr[i] * v.cr[i] - v.zi[i] * v.ci[i];
        v.zi[i] = v.zr[i] * v.ci[i] + v.zi[i] * v.cr[i];
        v.zr[i] = r;
        s += r;
    }
    return (float) s * v.modeGain;
}

bool DrumSynth::sampleMetal (Voice& v, float& out) noexcept
{
    // The Metal set aims at a modern, produced sound: very short, punchy, hard transients, saturated and tight (as if it had been
    // sample-replaced and compressed), with the high end opening up as the hit gets harder.
    const double t = v.t / sr;
    const double d = decayOfMetal (v.piece);
    const float env = (float) std::exp (-t / d);
    const float hard = v.vel * v.vel;
    auto sine = [&] (double& ph, double f) { ph += f / sr; if (ph >= 1.0) ph -= 1.0; return (float) std::sin (twoPi * ph); };
    auto metal = [&] (double scale) {
        float s = 0.0f;
        for (size_t i = 0; i < 6; ++i)
        {
            v.phase[i] += metalFreqs[i] * scale / sr;
            if (v.phase[i] >= 1.0) v.phase[i] -= 1.0;
            s += v.phase[i] < 0.5 ? 1.0f : -1.0f;
        }
        return s / 6.0f;
    };
    switch (v.piece)
    {
        case kick:
        case kick2:
        {
            const double base = v.piece == kick ? 52.0 : 60.0;
            const double f = base + 170.0 * std::exp (-t / 0.012) + 45.0 * std::exp (-t / 0.003);
            const float body = sine (v.sinePhase, f) * (float) std::exp (-t / (d * 0.9));
            const float thump = sine (v.sinePhase2, base * 2.0 + 90.0 * std::exp (-t / 0.008)) * (float) std::exp (-t / 0.025) * 0.35f;
            const float click = (v.f1.process (noise()).bp * (float) std::exp (-t / 0.0022) * 1.9f
                                 + std::sin ((float) (twoPi * 3200.0 * t)) * (float) std::exp (-t / 0.0014) * 0.6f) * (0.55f + 0.45f * hard);
            out = std::tanh (3.2f * (body + thump + click)) * 0.85f;
            return true;
        }
        case snare:
        {
            const float tone = (sine (v.sinePhase, 215.0 + 70.0 * std::exp (-t / 0.008)) * 0.7f + sine (v.sinePhase2, 372.0) * 0.3f) * (float) std::exp (-t / 0.045);
            const float crack = v.f1.process (noise()).hp * (float) std::exp (-t / 0.0022) * 2.0f * (0.6f + 0.4f * hard);
            const float wires = (v.f2.process (noise()).bp * 1.2f + noise() * 0.3f) * env * env;   // gated, tight
            out = std::tanh (2.6f * (0.7f * tone + crack + 0.9f * wires)) * 0.8f;
            return true;
        }
        case tomHigh:
        case tomMid:
        case tomLow:
        case tomFloor:
        {
            // a drum head: the fundamental glides down, the head's overtones ring and die quickly, a stick hit on top
            const double f0 = v.piece == tomHigh ? 185.0 : v.piece == tomMid ? 145.0 : v.piece == tomLow ? 112.0 : 84.0;
            const double f = f0 * (1.0 + 0.55 * std::exp (-t / 0.018));
            const float fundamental = sine (v.sinePhase, f) * env;
            const float overtones = modalSum (v);
            const float stick = v.f1.process (noise()).bp * (float) std::exp (-t / 0.0028) * 1.1f * (0.6f + 0.4f * hard);
            const float shell = sine (v.sinePhase2, f0 * 0.5) * (float) std::exp (-t / 0.035) * 0.3f;   // the shell's thud
            const float x = fundamental + overtones * 0.9f + stick + shell;
            out = x / (1.0f + 0.5f * std::abs (x)) * 1.15f;   // soft saturation: warm, not clipped
            return true;
        }
        case hhOpen:
        case hhClosed:
        case hhPedal:
        {
            // like the cymbals: shaped noise (body + sizzle) ring-modulated by short partials, so it hisses and sizzles instead of ringing;
            // the closed and pedal hats are the same sound cut down to a tick: mostly the stick's click
            const bool open = v.piece == hhOpen;
            const float n1 = noise();
            const float lo = v.f1.process (n1).hp, hi = v.f2.process (noise()).bp;
            const float diff = n1 - (float) v.sinePhase2; v.sinePhase2 = n1;
            const float modes = modalSum (v);
            const float envHi = (float) std::exp (-t / (d * 0.5));
            const float click = diff * (float) std::exp (-t / (open ? 0.003 : 0.0016)) * (open ? 0.9f : 1.9f);
            const float x = lo * env * (open ? 0.7f : 0.45f) + hi * envHi * (open ? 0.9f : 0.6f) + lo * modes * (open ? 2.2f : 1.6f) + click;
            out = std::tanh ((open ? 1.4f : 1.8f) * x) * (v.piece == hhPedal ? 0.65f : 0.9f);
            return true;
        }
        case crash:
        case crash2:
        case splash:
        case china:
        case ride:
        {
            const bool isRide = v.piece == drums::ride, isChina = v.piece == drums::china;
            const float n1 = noise();
            const float lo = v.f1.process (n1).hp;                    // the body of the wash
            const float hi = v.f2.process (noise()).bp;               // the sizzle on top, which dies sooner
            const float diff = n1 - (float) v.sinePhase2; v.sinePhase2 = n1;   // the stick's crack
            const float modes = modalSum (v);
            const float envHi = (float) std::exp (-t / (d * 0.45));
            const float envBody = isRide ? env : (float) std::exp (-t / (d * 0.75));
            const float hit = 1.0f + 2.2f * (float) std::exp (-t / 0.015);
            float x = lo * envBody * (isRide ? 0.22f : 0.55f)
                      + hi * envHi * (isRide ? 0.25f : 0.8f)
                      + lo * modes * 2.6f                             // noise ring-modulated by the partials: dense, inharmonic clang
                      + diff * (float) std::exp (-t / 0.004) * (isRide ? 0.45f : 0.9f)
                      + modes * 0.25f;
            if (isRide)
                x += sine (v.sinePhase, 4180.0) * (float) std::exp (-t / 0.07) * 0.1f;   // the stick's ping
            out = std::tanh ((isChina ? 3.2f : 1.3f) * x * (isRide ? 1.0f : hit * 0.55f)) * (isChina ? 0.6f : 0.85f);
            return true;
        }
        default: return false;
    }
}

float DrumSynth::sample (Voice& v) noexcept
{
    const double t = v.t / sr;
    const double d = v.metal ? decayOfMetal (v.piece) : decayOf (v.piece);
    const float env = (float) std::exp (-t / d);
    auto sine = [&] (double& ph, double f) { ph += f / sr; if (ph >= 1.0) ph -= 1.0; return (float) std::sin (twoPi * ph); };
    auto metal = [&] (double scale) {
        float s = 0.0f;
        for (size_t i = 0; i < 6; ++i)
        {
            v.phase[i] += metalFreqs[i] * scale / sr;
            if (v.phase[i] >= 1.0) v.phase[i] -= 1.0;
            s += v.phase[i] < 0.5 ? 1.0f : -1.0f;
        }
        return s / 6.0f;
    };

    float out = 0.0f;
    if (v.metal && sampleMetal (v, out))
        return out * v.vel * v.vel * 0.6f;
    switch (v.piece)
    {
        case kick:
        case kick2:
        {
            const double f = (v.piece == kick ? 46.0 : 54.0) + 115.0 * std::exp (-t / 0.032);
            const float body = sine (v.sinePhase, f) * env;
            const float click = noise() * (float) std::exp (-t / 0.0018) * 0.35f;
            out = std::tanh (1.7f * (body + click)) * 0.95f;
            break;
        }
        case snare:
        {
            const float tone = (sine (v.sinePhase, 186.0) * 0.6f + sine (v.sinePhase2, 334.0) * 0.4f) * (float) std::exp (-t / 0.065);
            const float wires = v.f1.process (noise()).hp * env;
            out = 0.55f * tone + 0.75f * wires;
            break;
        }
        case sideStick:
            out = (v.f1.process (noise()).bp * 1.8f + sine (v.sinePhase, 520.0) * (float) std::exp (-t / 0.012) * 0.5f) * env;
            break;
        case clap:
        {
            float e = 0.0f;
            for (double start : { 0.0, 0.011, 0.023 })
                if (t >= start) e += (float) std::exp (-(t - start) / 0.0055);
            if (t > 0.03) e += (float) std::exp (-(t - 0.03) / d) * 0.55f;
            out = v.f1.process (noise()).bp * e * 1.6f;
            break;
        }
        case hhClosed:
        case hhPedal:
        case hhOpen:
        {
            const float m = metal (1.7) * 0.7f + noise() * 0.3f;
            out = v.f2.process (v.f1.process (m).hp).bp * env * (v.piece == hhPedal ? 1.2f : 2.0f);
            break;
        }
        case tomHigh:
        case tomMid:
        case tomLow:
        case tomFloor:
        {
            const double f0 = v.piece == tomHigh ? 196.0 : v.piece == tomMid ? 156.0 : v.piece == tomLow ? 122.0 : 94.0;
            const double f = f0 * (1.0 + 0.45 * std::exp (-t / 0.05));
            out = std::tanh (1.3f * (sine (v.sinePhase, f) * env + noise() * (float) std::exp (-t / 0.008) * 0.2f));
            break;
        }
        case crash:
        case crash2:
        case splash:
        {
            const double scale = v.piece == splash ? 2.4 : v.piece == crash2 ? 1.55 : 1.35;
            const float m = metal (scale) * 0.55f + noise() * 0.45f;
            out = v.f2.process (v.f1.process (m).hp).lp * env * 1.5f;
            break;
        }
        case china:
        {
            const float m = metal (1.15) * 0.6f + noise() * 0.4f;
            out = std::tanh (3.0f * v.f1.process (m).bp) * env * 0.8f;
            break;
        }
        case ride:
        {
            const float m = metal (2.1) * 0.75f + noise() * 0.12f;
            out = v.f1.process (m).hp * env * 0.9f + sine (v.sinePhase, 3150.0) * (float) std::exp (-t / 0.22) * 0.12f;
            break;
        }
        case rideBell:
        {
            out = (sine (v.sinePhase, 780.0) * 0.5f + sine (v.sinePhase2, 2153.0) * 0.3f) * env
                  + v.f1.process (metal (2.1)).bp * env * 0.3f;
            break;
        }
        case cowbell:
        {
            v.phase[0] += 562.0 / sr; if (v.phase[0] >= 1.0) v.phase[0] -= 1.0;
            v.phase[1] += 845.0 / sr; if (v.phase[1] >= 1.0) v.phase[1] -= 1.0;
            const float sq = (v.phase[0] < 0.5 ? 0.5f : -0.5f) + (v.phase[1] < 0.5 ? 0.5f : -0.5f);
            out = v.f1.process (sq).bp * env * 0.75f;
            break;
        }
        default: break;
    }
    return out * v.vel * v.vel * 0.6f;
}

void DrumSynth::render (float* left, float* right, int n) noexcept
{
    const float vol = juce::jlimit (0.0f, 1.5f, volume);
    constexpr int chunk = 128;
    float bl[chunk], br[chunk];
    for (int start = 0; start < n; start += chunk)
    {
        const int len = juce::jmin (chunk, n - start);
        std::fill (bl, bl + len, 0.0f);
        std::fill (br, br + len, 0.0f);
        for (auto& v : voices)
        {
            if (! v.active) continue;
            float vp = 0.0f;
            if (v.sample != nullptr)
            {
                const auto* buf = v.sample;
                const int total = buf->getNumSamples();
                const float* l = buf->getReadPointer (0);
                const float* r = buf->getReadPointer (buf->getNumChannels() > 1 ? 1 : 0);
                const bool stereo = buf->getNumChannels() > 1;
                const float g = vol * std::pow (v.vel, 1.5f) * 0.9f;
                for (int i = 0; i < len; ++i)
                {
                    if (v.samplePos >= total) { v.active = false; break; }
                    float c = g;
                    if (v.chokeRate > 0.0f)
                    {
                        v.choke -= v.chokeRate;
                        if (v.choke <= 0.0f) { v.active = false; break; }
                        c *= v.choke;
                    }
                    const float ol = (stereo ? l[v.samplePos] : l[v.samplePos]) * c * v.gainL;
                    const float orr = (stereo ? r[v.samplePos] : l[v.samplePos]) * c * v.gainR;
                    bl[i] += ol; br[i] += orr;
                    vp = juce::jmax (vp, std::abs (ol), std::abs (orr));
                    ++v.samplePos;
                }
                notePeak (v.piece, vp);
                continue;
            }
            for (int i = 0; i < len; ++i)
            {
                float s = sample (v) * vol;
                if (v.chokeRate > 0.0f)
                {
                    v.choke -= v.chokeRate;
                    if (v.choke <= 0.0f) { v.active = false; break; }
                    s *= v.choke;
                }
                bl[i] += s * v.gainL;
                br[i] += s * v.gainR;
                vp = juce::jmax (vp, std::abs (s * v.gainL), std::abs (s * v.gainR));
                v.t += 1.0;
                if (v.t / sr > v.length) { v.active = false; break; }
            }
            notePeak (v.piece, vp);
        }
        // soft knee above -2 dB so stacked hits (blasts, crash + kick) never clip hard
        auto knee = [] (float x) {
            const float a = std::abs (x);
            if (a <= 0.8f) return x;
            return std::copysign (0.8f + 0.2f * std::tanh ((a - 0.8f) / 0.2f), x);
        };
        for (int i = 0; i < len; ++i)
        {
            left[start + i] += knee (bl[i]);
            right[start + i] += knee (br[i]);
        }
    }
}

void DrumSynth::renderOffline (const std::vector<DrumHit>& hits, double sampleRate, double lengthSec, float volume,
                               juce::AudioBuffer<float>& out, const SampleSet* sampleSet, const Mix* mix, int soundStyle)
{
    const int total = (int) std::ceil (juce::jmax (0.0, lengthSec) * sampleRate);
    out.setSize (2, total);
    out.clear();
    DrumSynth s;
    s.prepare (sampleRate);
    s.volume = volume;
    s.style.store (soundStyle);
    if (mix != nullptr)
        for (int i = 0; i < maxPieces; ++i) { s.pieceGain[(size_t) i] = mix->gain[(size_t) i]; s.piecePan[(size_t) i] = mix->pan[(size_t) i]; }
    if (sampleSet != nullptr)
        for (int i = 0; i < maxPieces; ++i) s.setSample (i, (*sampleSet)[(size_t) i]);
    size_t next = 0;
    int pos = 0;
    while (pos < total)
    {
        int end = juce::jmin (total, pos + 256);
        if (next < hits.size())
            end = juce::jmin (end, juce::jmax (pos, (int) std::llround (hits[next].sec * sampleRate)));
        if (end > pos)
            s.render (out.getWritePointer (0, pos), out.getWritePointer (1, pos), end - pos);
        pos = end;
        while (next < hits.size() && (int) std::llround (hits[next].sec * sampleRate) <= pos)
        {
            s.trigger (hits[next].piece, hits[next].velocity);
            ++next;
        }
    }
}
} // namespace ff
