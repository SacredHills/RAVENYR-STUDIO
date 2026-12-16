#include "DrumModel.h"
#include "Timeline.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace ff::drums
{
namespace
{
const PieceInfo pieces[numPieces] = {
    { "Kick", 36, 0, 0.0f },
    { "Kick 2", 35, 0, 0.0f },
    { "Snare", 38, 0, 0.0f },
    { "Side stick", 37, 0, 0.0f },
    { "Clap", 39, 0, 0.0f },
    { "Hi-hat closed", 42, 1, -0.35f },
    { "Hi-hat pedal", 44, 1, -0.35f },
    { "Hi-hat open", 46, 1, -0.35f },
    { "Tom high", 50, 0, -0.25f },
    { "Tom mid", 48, 0, 0.0f },
    { "Tom low", 45, 0, 0.25f },
    { "Floor tom", 41, 0, 0.45f },
    { "Crash", 49, 0, -0.4f },
    { "Crash 2", 57, 0, 0.4f },
    { "China", 52, 0, 0.5f },
    { "Splash", 55, 0, -0.2f },
    { "Ride", 51, 0, 0.45f },
    { "Ride bell", 53, 0, 0.45f },
    { "Cowbell", 56, 0, 0.1f },
};
} // namespace

const PieceInfo& pieceInfo (int p) { return pieces[juce::jlimit (0, (int) numPieces - 1, p)]; }

int pieceForGmNote (int note)
{
    for (int i = 0; i < numPieces; ++i)
        if (pieces[i].gmNote == note) return i;
    switch (note)
    {
        case 40: return snare;      // electric snare
        case 47: return tomMid;     // low-mid tom
        case 43: return tomFloor;   // high floor tom
        case 59: return ride;       // ride 2
        case 58: return cowbell;
        case 21: return hhPedal;    // extended kits (e.g. Guitar Pro / EZdrummer style hi-hat articulations)
        case 22: return hhClosed;
        case 23: case 24: case 25: case 26: return hhOpen;
        default: return -1;
    }
}

// ------------------------------------------------------------------ structure

juce::ValueTree find (const juce::ValueTree& project) { return project.getChildWithName (ids::DRUMS); }
juce::ValueTree patterns (const juce::ValueTree& d) { return d.getChildWithName (ids::PATTERNS); }
juce::ValueTree song (const juce::ValueTree& d) { return d.getChildWithName (ids::SONG); }

juce::ValueTree getOrCreate (juce::ValueTree project)
{
    auto d = find (project);
    if (! d.isValid())
    {
        d = juce::ValueTree (ids::DRUMS);
        d.setProperty (ids::humanizeMs, 0.0, nullptr);
        d.setProperty (ids::humanizeVel, 0.0, nullptr);
        d.setProperty (ids::volume, 0.8, nullptr);
        project.appendChild (d, nullptr);
    }
    if (! patterns (d).isValid()) d.appendChild (juce::ValueTree (ids::PATTERNS), nullptr);
    if (! song (d).isValid()) d.appendChild (juce::ValueTree (ids::SONG), nullptr);
    return d;
}

juce::ValueTree patternById (const juce::ValueTree& d, const juce::String& id)
{
    for (auto p : patterns (d))
        if (p[ids::id].toString() == id) return p;
    return {};
}

juce::ValueTree makePattern (const juce::String& name, int tsNum, int tsDen, int bars, int grid)
{
    juce::ValueTree p (ids::PATTERN);
    p.setProperty (ids::id, timeline::newId(), nullptr);
    p.setProperty (ids::name, name, nullptr);
    p.setProperty (ids::tsNum, juce::jlimit (1, 32, tsNum), nullptr);
    p.setProperty (ids::tsDen, juce::jlimit (1, 32, tsDen), nullptr);
    p.setProperty (ids::bars, juce::jlimit (1, maxBars, bars), nullptr);
    p.setProperty (ids::grid, juce::jlimit (1, 16, grid), nullptr);
    p.setProperty (ids::swing, 0.0, nullptr);
    return p;
}

juce::ValueTree addPattern (juce::ValueTree d, const juce::String& name, int tsNum, int tsDen, int bars, juce::UndoManager* um)
{
    auto p = makePattern (name, tsNum, tsDen, bars, 4);
    patterns (d).appendChild (p, um);
    return p;
}

juce::ValueTree addSection (juce::ValueTree d, const juce::String& patternId, int repeats, int index, juce::UndoManager* um)
{
    juce::ValueTree s (ids::SECTION);
    s.setProperty (ids::pattern, patternId, nullptr);
    s.setProperty (ids::repeats, juce::jlimit (1, 64, repeats), nullptr);
    song (d).addChild (s, index, um);
    return s;
}

// ------------------------------------------------------------------ sample kit

namespace
{
juce::Identifier sampleId (int piece) { return juce::Identifier ("sample" + juce::String (piece)); }
}

juce::String samplePath (const juce::ValueTree& d, int piece)
{
    return d.getChildWithName (ids::KIT)[sampleId (piece)].toString();
}

void setSamplePath (juce::ValueTree d, int piece, const juce::String& rel, juce::UndoManager* um)
{
    auto kit = d.getChildWithName (ids::KIT);
    if (! kit.isValid())
    {
        kit = juce::ValueTree (ids::KIT);
        d.appendChild (kit, um);
    }
    if (rel.isEmpty()) kit.removeProperty (sampleId (piece), um);
    else kit.setProperty (sampleId (piece), rel, um);
}

PieceMix pieceMix (const juce::ValueTree& d, int piece)
{
    const auto kit = d.getChildWithName (ids::KIT);
    const auto n = juce::String (piece);
    PieceMix m;
    m.gainDb = (float) (double) kit.getProperty ("gain" + n, 0.0);
    m.pan = (float) (double) kit.getProperty ("pan" + n, (double) pieceInfo (piece).pan);
    m.mute = (bool) kit.getProperty ("mute" + n, false);
    m.solo = (bool) kit.getProperty ("solo" + n, false);
    return m;
}

void setPieceMix (juce::ValueTree d, int piece, const juce::String& what, const juce::var& value, juce::UndoManager* um)
{
    auto kit = d.getChildWithName (ids::KIT);
    if (! kit.isValid())
    {
        kit = juce::ValueTree (ids::KIT);
        d.appendChild (kit, um);
    }
    kit.setProperty (juce::Identifier (what + juce::String (piece)), value, um);
}

void effectiveMix (const juce::ValueTree& d, float* gains, float* pans)
{
    bool anySolo = false;
    for (int p = 0; p < numPieces; ++p) anySolo = anySolo || pieceMix (d, p).solo;
    for (int p = 0; p < numPieces; ++p)
    {
        const auto m = pieceMix (d, p);
        const bool on = ! m.mute && (! anySolo || m.solo);
        gains[p] = on ? juce::Decibels::decibelsToGain (m.gainDb, -60.0f) : 0.0f;
        pans[p] = m.pan;
    }
}

int pieceForSampleName (const juce::String& fileName)
{
    const auto n = " " + juce::File::createFileWithoutCheckingPath (fileName).getFileNameWithoutExtension().toLowerCase()
                             .replaceCharacters ("_-.()[]", "       ") + " ";
    auto has = [&] (const char* w) { return n.contains (w); };
    auto word = [&] (const char* w) { return n.contains (juce::String (" ") + w + " "); };
    if (has ("ride") && has ("bell")) return rideBell;
    if (has ("ride")) return ride;
    if (has ("china")) return china;
    if (has ("splash")) return splash;
    if (has ("crash")) return (has ("crash2") || has ("crash 2") || word ("b") || has ("crash right")) ? crash2 : crash;
    if (has ("cowbell") || has ("cow bell")) return cowbell;
    if (has ("clap")) return clap;
    if (has ("side") || has ("xstick") || has ("cross") || word ("stick") || word ("rim")) return sideStick;
    if (has ("snare") || word ("snr") || word ("sd") || has ("rimshot")) return snare;
    if (has ("hat") || word ("hh") || has ("hihat"))
    {
        if (has ("open") || word ("opn") || word ("oh")) return hhOpen;
        if (has ("pedal") || has ("foot") || word ("ped") || word ("chick")) return hhPedal;
        return hhClosed;
    }
    if (has ("kick") || has ("kik") || word ("bd") || has ("bass drum") || has ("bassdrum"))
        return (word ("2") || word ("b")) ? kick2 : kick;
    if (has ("floor") || has ("ftom")) return tomFloor;
    if (has ("tom"))
    {
        if (has ("high") || word ("hi") || word ("1")) return tomHigh;
        if (has ("low") || word ("lo") || word ("3")) return tomLow;
        if (word ("4")) return tomFloor;
        return tomMid;
    }
    return -1;
}

// ------------------------------------------------------------------ pattern helpers

int barTicks (const juce::ValueTree& p)
{
    return (int) p.getProperty (ids::tsNum, 4) * ppq * 4 / juce::jmax (1, (int) p.getProperty (ids::tsDen, 4));
}

int lengthTicks (const juce::ValueTree& p) { return barTicks (p) * juce::jmax (1, (int) p.getProperty (ids::bars, 1)); }
int stepTicks (const juce::ValueTree& p) { return ppq / juce::jlimit (1, 16, (int) p.getProperty (ids::grid, 4)); }

juce::ValueTree hitAt (const juce::ValueTree& p, int lane, int tick, int tol)
{
    for (auto h : p)
        if ((int) h[ids::lane] == lane && std::abs ((int) h[ids::tick] - tick) <= tol) return h;
    return {};
}

void setHit (juce::ValueTree p, int lane, int tick, int vel, juce::UndoManager* um)
{
    vel = juce::jlimit (1, 127, vel);
    if (auto h = hitAt (p, lane, tick); h.isValid())
    {
        h.setProperty (ids::vel, vel, um);
        return;
    }
    juce::ValueTree h (ids::HIT);
    h.setProperty (ids::lane, lane, nullptr);
    h.setProperty (ids::tick, tick, nullptr);
    h.setProperty (ids::vel, vel, nullptr);
    p.appendChild (h, um);
}

void removeHit (juce::ValueTree p, int lane, int tick, juce::UndoManager* um)
{
    if (auto h = hitAt (p, lane, tick); h.isValid()) p.removeChild (h, um);
}

void setBars (juce::ValueTree p, int bars, juce::UndoManager* um)
{
    bars = juce::jlimit (1, maxBars, bars);
    p.setProperty (ids::bars, bars, um);
    const int len = lengthTicks (p);
    for (int i = p.getNumChildren(); --i >= 0;)
        if ((int) p.getChild (i)[ids::tick] >= len) p.removeChild (i, um);
}

void replaceHits (juce::ValueTree p, const juce::ValueTree& src, juce::UndoManager* um)
{
    p.removeAllChildren (um);
    for (auto h : src) p.appendChild (h.createCopy(), um);
}

int swungTick (int tick, double swing, int grid)
{
    if (swing <= 0.0) return tick;
    const int unit = grid >= 4 ? ppq / 4 : ppq / 2;          // swing 16ths or 8ths
    if (tick % unit != 0 || (tick / unit) % 2 == 0) return tick;
    return tick + juce::roundToInt (juce::jlimit (0.0, 0.5, swing) * unit);
}

// ------------------------------------------------------------------ compile

namespace
{
void addPatternEvents (Compiled& c, const juce::ValueTree& d, const juce::ValueTree& p, double startQ, juce::uint32 salt)
{
    const double humMs = juce::jlimit (0.0, 50.0, (double) d.getProperty (ids::humanizeMs, 0.0));
    const double humVel = juce::jlimit (0.0, 1.0, (double) d.getProperty (ids::humanizeVel, 0.0));
    const double swing = (double) p.getProperty (ids::swing, 0.0);
    const int grid = (int) p.getProperty (ids::grid, 4);
    const int len = lengthTicks (p);
    int i = 0;
    for (auto h : p)
    {
        const int tick = (int) h[ids::tick];
        if (tick < 0 || tick >= len) continue;
        Event e;
        e.q = startQ + swungTick (tick, swing, grid) / (double) ppq;
        e.piece = juce::jlimit (0, (int) numPieces - 1, (int) h[ids::lane]);
        e.velocity = juce::jlimit (1, 127, (int) h.getProperty (ids::vel, 100)) / 127.0f;
        if (humMs > 0.0 || humVel > 0.0)
        {
            // deterministic per hit and repetition: the same groove plays the same way every time
            juce::Random r ((juce::int64) (salt * 2654435761u + (juce::uint32) tick * 40503u + (juce::uint32) e.piece * 9973u + 17u));
            const double t = (r.nextDouble() + r.nextDouble() - 1.0);   // triangular -1..1
            e.offsetSec = t * humMs / 1000.0;
            e.velocity = juce::jlimit (0.02f, 1.0f, e.velocity * (float) (1.0 + (r.nextDouble() * 2.0 - 1.0) * humVel));
        }
        c.events.push_back (e);
        ++i;
    }
    const int bars = (int) p.getProperty (ids::bars, 1);
    const double barQ = barTicks (p) / (double) ppq;
    for (int b = 0; b < bars; ++b)
        c.bars.push_back ({ startQ + b * barQ, (int) p.getProperty (ids::tsNum, 4), (int) p.getProperty (ids::tsDen, 4) });
}
} // namespace

Compiled compile (const juce::ValueTree& d, const juce::ValueTree& pattern, int times)
{
    Compiled c;
    juce::uint32 salt = 1;
    if (pattern.isValid())
    {
        for (int t = 0; t < juce::jmax (1, times); ++t)
        {
            addPatternEvents (c, d, pattern, c.lengthQ, salt++);
            c.lengthQ += lengthTicks (pattern) / (double) ppq;
        }
    }
    else
    {
        for (auto s : song (d))
        {
            auto p = patternById (d, s[ids::pattern].toString());
            if (! p.isValid()) continue;
            for (int r = 0; r < juce::jlimit (1, 64, (int) s.getProperty (ids::repeats, 1)); ++r)
            {
                addPatternEvents (c, d, p, c.lengthQ, salt++);
                c.lengthQ += lengthTicks (p) / (double) ppq;
            }
        }
    }
    std::stable_sort (c.events.begin(), c.events.end(), [] (const Event& a, const Event& b) { return a.q < b.q; });
    return c;
}

// ------------------------------------------------------------------ generator

const char* genreName (int g)
{
    static const char* names[numGenres] = { "Rock", "Hard rock", "Pop", "Punk", "Funk", "Blues shuffle", "Reggae one-drop", "Jazz swing",
                                            "Metal", "Thrash", "D-beat", "Doom", "Death metal", "Black metal", "Blast beats",
                                            "Double-bass gallop", "Djent / polyrhythm", "Metal mix (random)" };
    return names[juce::jlimit (0, (int) numGenres - 1, g)];
}

namespace
{
constexpr int Q = ppq, E8 = ppq / 2, S16 = ppq / 4, T8 = ppq / 3;

struct Gen
{
    juce::ValueTree p;
    juce::Random rng;
    double c = 0.5;
    int barLen = 0, beatLen = Q, beats = 4;
    bool compound = false;

    bool chance (double prob) { return rng.nextDouble() < prob; }
    int jitterVel (int v, int spread = 6) { return juce::jlimit (1, 127, v + rng.nextInt (spread * 2 + 1) - spread); }
    void hit (int lane, int tick, int vel)
    {
        if (tick < 0 || tick >= lengthTicks (p)) return;
        setHit (p, lane, tick, jitterVel (vel), nullptr);
    }
    void clear (int lane, int tick) { removeHit (p, lane, tick, nullptr); }
    void clearRange (int from, int to)
    {
        for (int i = p.getNumChildren(); --i >= 0;)
        {
            const int t = (int) p.getChild (i)[ids::tick];
            if (t >= from && t < to) p.removeChild (i, nullptr);
        }
    }
    /** Steady cymbal pulse with accents on the beats. */
    void pulse (int base, int lane, int step, int accent = 100, int soft = 78)
    {
        for (int t = 0; t < barLen; t += step)
            hit (lane, base + t, t % beatLen == 0 ? accent : soft);
    }
    std::vector<int> backbeats (bool halfTime) const
    {
        std::vector<int> r;
        if (compound) { for (int b = 1; b < beats; b += 2) r.push_back (b * beatLen); return r; }
        if (halfTime) { r.push_back ((beats / 2) * beatLen); return r; }
        for (int b = 1; b < beats; b += 2) r.push_back (b * beatLen);
        if (r.empty()) r.push_back (0);
        return r;
    }
};

void fillBar (Gen& g, int barStart, int genre)
{
    const bool triplet = genre == genreBlues || genre == genreJazz || g.compound;
    const int beatsInFill = g.c >= 0.55 && g.beats >= 3 ? 2 : 1;
    const int from = barStart + g.barLen - beatsInFill * g.beatLen;
    g.clearRange (from, barStart + g.barLen);
    const int step = triplet ? T8 : S16;
    const int count = (barStart + g.barLen - from) / step;
    const int seq[] = { snare, snare, tomHigh, tomHigh, tomMid, tomMid, tomLow, tomFloor, tomFloor };
    const bool heavy = genre >= genreMetal;
    for (int i = 0; i < count; ++i)
    {
        const int t = from + i * step;
        const int idx = juce::jlimit (0, 8, i * 9 / juce::jmax (1, count));
        int lane = seq[idx];
        if (g.c > 0.75 && g.chance (0.25)) lane = snare;
        g.hit (lane, t, (t - from) % g.beatLen == 0 ? 112 : 92);
        if (heavy && i % 2 == 1) g.hit (kick, t, 100);
        if ((t - from) % g.beatLen == 0) g.hit (kick, t, 100);
    }
}

/** A random fill for the end of a bar: one of several shapes (tom runs up or down, snare build, kick/tom double-bass fill, sparse
    syncopated hits, tom pyramid, snare roll into a crash), 1 to 2 beats long, crescendo, always finishing on the toms or a crash. */
void randomFill (Gen& g, int barStart, int genre, int beatsOverride = 0)
{
    const bool triplet = genre == genreBlues || genre == genreJazz || g.compound;
    int beatsInFill = beatsOverride > 0 ? beatsOverride : (g.beats >= 3 && g.chance (0.35 + 0.4 * g.c) ? 2 : 1);
    beatsInFill = juce::jmin (beatsInFill, g.beats);
    const int from = barStart + g.barLen - beatsInFill * g.beatLen;
    g.clearRange (from, barStart + g.barLen);
    const int step = triplet ? T8 : S16;
    const int count = (barStart + g.barLen - from) / step;
    if (count < 2) return;
    const bool heavy = genre >= genreMetal;
    const int toms[4] = { tomHigh, tomMid, tomLow, tomFloor };
    const bool down = g.chance (0.7);
    auto tomAt = [&] (int i, int n) {   // i of n through the toms, downwards (high -> floor) or upwards
        const int idx = juce::jlimit (0, 3, i * 4 / juce::jmax (1, n));
        return toms[down ? idx : 3 - idx];
    };
    auto vel = [&] (int i) { return 84 + 34 * i / juce::jmax (1, count - 1); };
    const int type = g.rng.nextInt (6);
    for (int i = 0; i < count; ++i)
    {
        const int t = from + i * step;
        const bool onBeat = (t - from) % g.beatLen == 0;
        switch (type)
        {
            case 0:   // tom run
                g.hit (tomAt (i, count), t, vel (i));
                if (heavy && i % 2 == 1 && g.chance (0.6)) g.hit (kick, t, 100);
                break;
            case 1:   // snare build into the toms
                g.hit (i < count * 5 / 8 ? snare : tomAt (i - count * 5 / 8, count - count * 5 / 8), t, 78 + 40 * i / (count - 1));
                if (onBeat) g.hit (kick, t, 100);
                break;
            case 2:   // double-bass fill: kick / tom / kick / tom
                if (i % 2 == 0) g.hit (kick, t, 104);
                else g.hit (tomAt (i, count), t, vel (i));
                break;
            case 3:   // sparse, syncopated
                if (i == count - 1 || onBeat || g.chance (0.5)) g.hit (toms[g.rng.nextInt (4)], t, i == count - 1 ? 118 : 90 + g.rng.nextInt (20));
                if (onBeat && g.chance (0.6)) g.hit (kick, t, 104);
                break;
            case 4:   // pyramid: two hits per tom
                g.hit (tomAt (i / 2 * 2, count), t, vel (i));
                if (i % 2 == 0 && g.chance (0.5)) g.hit (kick, t, 98);
                break;
            default:  // snare roll, ending on a crash and kick
                g.hit (i == count - 1 ? tomFloor : snare, t, 70 + 48 * i / (count - 1));
                if (i == count - 1) { g.hit (crash, t, 120); g.hit (kick, t, 118); }
                break;
        }
    }
    if (type != 5 && heavy && g.chance (0.35)) { g.hit (china, barStart + g.barLen - step, 112); g.hit (kick, barStart + g.barLen - step, 114); }
    // every fill ends on the toms or a crash: make sure the last beat has toms in it
    int tomHits = 0;
    for (auto h : g.p)
    {
        const int tick = (int) h[ids::tick], lane = (int) h[ids::lane];
        if (tick >= barStart + g.barLen - g.beatLen && tick < barStart + g.barLen && lane >= tomHigh && lane <= tomFloor) ++tomHits;
    }
    if (tomHits < 2 && count >= 4)
        for (int i = 0; i < 3; ++i) g.hit (toms[i + 1], barStart + g.barLen - (3 - i) * step, 100 + 6 * i);
}

/** One bar of the "Metal mix" genre. `m` carries the groove of the previous bar so odd bars repeat it with a small change. */
struct MetalMix { int groove = -1, cym = ride, gallop = 0, blast = 0; bool halfSnare = false; std::vector<int> kick; };

void metalMixBar (Gen& g, int base, MetalMix& m, bool repeatPrev)
{
    const int slots = juce::jmax (1, g.barLen / S16), perBeat = juce::jmax (1, g.beatLen / S16);
    const double c = g.c;
    if (! repeatPrev || m.groove < 0)
    {
        // weights: double-bass drive, gallop, thrash skank, breakdown, blast, syncopated chug, bursts
        const double w[7] = { 22, 14, 11, 14, 8 + 14 * c, 12 + 6 * c, 8 };
        double total = 0; for (double x : w) total += x;
        double r = g.rng.nextDouble() * total; int pick = 0;
        for (; pick < 6; ++pick) { if (r < w[pick]) break; r -= w[pick]; }
        m.groove = pick;
        const double cr = g.rng.nextDouble();
        m.cym = cr < 0.34 ? ride : cr < 0.54 ? hhClosed : cr < 0.70 ? china : cr < 0.86 ? crash : hhOpen;
        m.gallop = g.rng.nextInt (3);
        m.blast = g.rng.nextInt (3);
        m.halfSnare = g.chance (0.35);
        m.kick.assign ((size_t) slots, 0);
        auto K = [&] (int s, int v) { if (s >= 0 && s < slots) m.kick[(size_t) s] = v; };
        switch (m.groove)
        {
            case 0:   // double-bass drive
                for (int s = 0; s < slots; ++s)
                    if (c > 0.35 || s % 4 == 0 || g.chance (0.65)) K (s, s % 4 == 0 ? 108 : 98);
                break;
            case 1:   // gallop: K . K K / K K K . / K . . K per beat
            {
                const int pats[3][3] = { { 0, 2, 3 }, { 0, 1, 2 }, { 0, 2, 3 } };
                for (int b = 0; b * perBeat < slots; ++b)
                    for (int p : pats[m.gallop]) K (b * perBeat + p, p == 0 ? 108 : 98);
                break;
            }
            case 2:   // thrash skank: kick on the beat, snare on the "and"
                for (int s = 0; s < slots; s += 4) { K (s, 108); if (c > 0.5 && g.chance (0.35)) K (s + 3, 92); }
                break;
            case 3:   // breakdown: heavy, syncopated, half-time snare
                m.halfSnare = true;
                K (0, 114);
                for (int s = 1; s < slots; ++s)
                {
                    const double p = (s % 4 == 0 ? 0.4 : s % 2 == 0 ? 0.3 : 0.18) * (0.7 + c);
                    if (g.chance (p)) K (s, s % 4 == 0 ? 108 : 96);
                }
                break;
            case 4: break;   // blast: handled when rendering
            case 5:   // syncopated chug: groups of 2-5 sixteenths
            {
                int s = 0;
                while (s < slots)
                {
                    const int len = 2 + g.rng.nextInt (4);
                    K (s, 108);
                    if (len >= 3 && g.chance (0.5)) K (s + 1, 92);
                    s += len;
                }
                break;
            }
            default:  // 8th-note kicks with 16th bursts at the ends of beats
                for (int s = 0; s < slots; s += 2) K (s, s % 4 == 0 ? 108 : 98);
                for (int b = 0; b * perBeat < slots; ++b)
                    if (g.chance (0.35 + 0.4 * c))
                        for (int k = perBeat - 2; k < perBeat; ++k) K (b * perBeat + k, 100);
                break;
        }
    }
    else
    {   // the repeat: nudge a couple of kicks
        for (int n = 0, cnt = 1 + g.rng.nextInt (3); n < cnt && ! m.kick.empty(); ++n)
        {
            const int s = 1 + g.rng.nextInt (juce::jmax (1, slots - 1));
            if (s < (int) m.kick.size()) m.kick[(size_t) s] = m.kick[(size_t) s] > 0 ? 0 : 96;
        }
    }

    // cymbals
    const int step = (m.cym == ride || m.cym == hhClosed) ? E8 : g.beatLen;
    for (int t = 0; t < g.barLen; t += step)
    {
        int lane = m.cym;
        if (m.cym == hhOpen) lane = (t / step) % 2 == 0 ? hhClosed : hhOpen;
        g.hit (lane, base + t, t % g.beatLen == 0 ? 100 : 82);
    }
    // snare
    if (m.groove == 4)
    {   // blast: 0 traditional, 1 hammer, 2 bomb
        for (int s = 0; s < slots; ++s)
        {
            const int t = base + s * S16;
            if (m.blast == 0) g.hit (s % 2 == 0 ? kick : snare, t, 106);
            else if (m.blast == 1 && (s % 2 == 0 || c > 0.7)) { g.hit (kick, t, 104); g.hit (snare, t, 108); }
            else { g.hit (kick, t, 102); if (s % 2 == 0) g.hit (snare, t, 110); }
        }
    }
    else if (m.groove == 2)
        for (int s = 2; s < slots; s += 4) g.hit (snare, base + s * S16, 112);
    else
        for (int t : g.backbeats (m.halfSnare)) g.hit (snare, base + t, 118);
    if (m.groove != 4)
        for (int s = 0; s < slots; ++s)
            if (m.kick[(size_t) s] > 0) g.hit (kick, base + s * S16, m.kick[(size_t) s]);
    // spice: ghost snares, a crash/splash accent on the last 16th, a china on beat 3
    if (c > 0.45 && m.groove != 4)
        for (int s = 1; s < slots; ++s)
            if (s % 4 != 0 && s % 4 != 2 && g.chance (0.07 * c)) g.hit (snare, base + s * S16, 40 + g.rng.nextInt (10));
    if (g.chance (0.3 * c)) g.hit (g.chance (0.5) ? splash : crash, base + g.barLen - S16, 96);
}
} // namespace

juce::ValueTree generate (const GenOptions& o)
{
    const int genre = juce::jlimit (0, (int) numGenres - 1, o.genre);
    const bool tripletGrid = genre == genreBlues || genre == genreJazz;
    auto pattern = makePattern (juce::String (genreName (genre)) + (o.halfTime ? " (half-time)" : ""), o.tsNum, o.tsDen,
                                juce::jlimit (1, 16, o.bars), tripletGrid ? 3 : 4);
    Gen g { pattern, juce::Random ((juce::int64) o.seed * 7919 + genre * 104729 + 12345) };
    g.c = juce::jlimit (0.0, 1.0, o.complexity);
    g.barLen = barTicks (pattern);
    g.compound = o.tsDen == 8 && o.tsNum % 3 == 0 && o.tsNum > 3;
    g.beatLen = g.compound ? Q * 3 / 2 : Q * 4 / juce::jmax (1, o.tsDen);
    g.beats = juce::jmax (1, g.barLen / g.beatLen);
    const bool half = o.halfTime || genre == genreDoom;
    if (genre == genreReggae) pattern.setProperty (ids::swing, 0.25, nullptr);

    MetalMix mix;
    for (int bar = 0; bar < o.bars; ++bar)
    {
        const int base = bar * g.barLen;
        const bool variation = bar % 2 == 1;   // later bars vary the kick a little
        const auto bb = g.backbeats (half);
        auto backbeat = [&] (int lane, int vel) { for (int t : bb) g.hit (lane, base + t, vel); };
        auto beatKicks = [&] (std::initializer_list<int> beatsIdx) {
            for (int b : beatsIdx) if (b < g.beats) g.hit (kick, base + b * g.beatLen, 108);
        };

        switch (genre)
        {
            case genreRock:
            case genreHardRock:
            case genrePop:
            {
                const bool sixteenths = genre == genrePop ? g.c > 0.4 : g.c > 0.8;
                const int cym = genre == genreHardRock && g.c > 0.5 && g.chance (0.5) ? ride : hhClosed;
                g.pulse (base, cym, sixteenths ? S16 : E8, 96, sixteenths ? 62 : 74);
                backbeat (snare, 112);
                if (genre == genrePop && g.c > 0.6) backbeat (clap, 90);
                beatKicks ({ 0 });
                if (! half) beatKicks ({ g.beats / 2 });
                if (g.chance (0.3 + 0.5 * g.c)) g.hit (kick, base + (g.beats / 2) * g.beatLen + E8, 96);
                if (g.chance (0.25 * g.c + (variation ? 0.3 : 0.0))) g.hit (kick, base + g.beatLen + E8, 92);
                if (genre != genrePop && g.chance (0.3 * g.c)) g.hit (kick, base + 3 * S16, 84);
                if (genre == genreHardRock && g.chance (0.4 + 0.3 * g.c) && g.beats >= 4)
                {
                    g.clear (hhClosed, base + (g.beats - 1) * g.beatLen + E8);
                    g.hit (hhOpen, base + (g.beats - 1) * g.beatLen + E8, 92);
                }
                for (int t = S16; t < g.barLen; t += 2 * S16)
                    if (g.chance (0.18 * g.c)) g.hit (snare, base + t, 30);
                break;
            }
            case genrePunk:
            {
                if (g.c > 0.6)
                {   // skank / polka beat
                    for (int b = 0; b < g.beats; ++b)
                    {
                        g.hit (kick, base + b * g.beatLen, 108);
                        g.hit (snare, base + b * g.beatLen + E8, 110);
                        g.hit (g.c > 0.8 ? crash : hhClosed, base + b * g.beatLen, 96);
                    }
                }
                else
                {
                    g.pulse (base, hhClosed, E8, 104, 92);
                    backbeat (snare, 115);
                    beatKicks ({ 0, g.beats / 2 });
                    g.hit (kick, base + g.beatLen + E8, 100);
                    if (g.chance (0.4)) g.hit (kick, base + E8, 96);
                }
                break;
            }
            case genreFunk:
            {
                g.pulse (base, hhClosed, S16, 92, 58);
                backbeat (snare, 116);
                const int ghostSpots[] = { S16, 3 * S16, Q + 3 * S16, 2 * Q + S16, 3 * Q + S16, 3 * Q + 3 * S16 };
                for (int t : ghostSpots)
                    if (t < g.barLen && g.chance (0.4 + 0.4 * g.c)) g.hit (snare, base + t, 34);
                g.hit (kick, base, 110);
                const int kickSpots[] = { 3 * S16, E8 + Q, 2 * Q + E8, 2 * Q + 3 * S16, Q + S16 };
                for (int t : kickSpots)
                    if (t < g.barLen && g.chance (0.35 + 0.35 * g.c)) g.hit (kick, base + t, 96);
                if (g.beats >= 4)
                {
                    g.clear (hhClosed, base + 3 * Q + E8);
                    g.hit (hhOpen, base + 3 * Q + E8, 90);
                }
                break;
            }
            case genreBlues:
            {
                for (int b = 0; b < g.beats; ++b)
                {
                    g.hit (g.c > 0.5 ? ride : hhClosed, base + b * g.beatLen, 96);
                    g.hit (g.c > 0.5 ? ride : hhClosed, base + b * g.beatLen + 2 * T8, 70);
                }
                backbeat (snare, 108);
                beatKicks ({ 0, g.beats / 2 });
                if (g.chance (0.5 * g.c)) g.hit (kick, base + (g.beats / 2) * g.beatLen - T8, 80);
                break;
            }
            case genreReggae:
            {
                g.pulse (base, hhClosed, E8, 84, 70);
                const int three = (g.beats / 2) * g.beatLen;
                g.hit (kick, base + three, 110);
                g.hit (sideStick, base + three, 104);
                if (g.chance (0.5 * g.c)) g.hit (sideStick, base + g.beatLen + E8, 60);
                break;
            }
            case genreJazz:
            {
                for (int b = 0; b < g.beats; ++b)
                {
                    g.hit (ride, base + b * g.beatLen, 92);
                    if (b % 2 == 1) g.hit (ride, base + b * g.beatLen + 2 * T8, 70);
                    g.hit (kick, base + b * g.beatLen, 34);  // feathered
                    if (b % 2 == 1) g.hit (hhPedal, base + b * g.beatLen, 84);
                }
                for (int t = 0; t < g.barLen; t += T8)
                    if (t % g.beatLen != 0 && g.chance (0.22 * g.c + 0.05)) g.hit (snare, base + t, 44);
                break;
            }
            case genreMetal:
            {
                const int cym = g.c > 0.6 ? ride : hhClosed;
                g.pulse (base, cym, E8, 100, 84);
                backbeat (snare, 118);
                if (g.c > 0.5)
                    for (int t = 0; t < g.barLen; t += S16) g.hit (kick, base + t, 100);
                else
                    for (int t = 0; t < g.barLen; t += E8)
                        if (t % g.beatLen == 0 || g.chance (0.5)) g.hit (kick, base + t, 104);
                break;
            }
            case genreThrash:
            {
                for (int b = 0; b < g.beats; ++b)
                {
                    g.hit (kick, base + b * g.beatLen, 110);
                    g.hit (snare, base + b * g.beatLen + E8, 112);
                    g.hit (g.c > 0.4 ? crash : hhOpen, base + b * g.beatLen, 96);
                    if (g.c > 0.7) g.hit (kick, base + b * g.beatLen + E8, 100);
                }
                break;
            }
            case genreDBeat:
            {
                g.pulse (base, g.c > 0.5 ? crash : hhClosed, g.c > 0.5 ? Q : E8, 100, 86);
                // K . S K | K . S .
                const int k[] = { 0, 3 * E8, 4 * E8 };
                const int s[] = { 2 * E8, 6 * E8 };
                for (int t : k) if (t < g.barLen) g.hit (kick, base + t, 110);
                for (int t : s) if (t < g.barLen) g.hit (snare, base + t, 116);
                break;
            }
            case genreDoom:
            {
                for (int b = 0; b < g.beats; ++b) g.hit (g.c > 0.5 ? ride : crash, base + b * g.beatLen, 100);
                g.hit (kick, base, 118);
                g.hit (snare, base + (g.beats / 2) * g.beatLen, 122);
                if (g.chance (0.4 + 0.4 * g.c)) g.hit (kick, base + g.beatLen + E8, 100);
                if (g.chance (0.3 * g.c)) g.hit (kick, base + (g.beats - 1) * g.beatLen + E8, 96);
                break;
            }
            case genreDeath:
            case genreBlackMetal:
            case genreBlast:
            {
                // blast types: 0 traditional (kick/snare alternate), 1 hammer (together), 2 bomb (16th kick, 8th snare)
                int type = genre == genreBlackMetal ? (g.c > 0.5 && variation ? 1 : 0) : genre == genreBlast ? (g.c < 0.5 ? 1 : 2) : -1;
                if (genre == genreDeath && (g.c >= 0.5 || variation)) type = variation ? 2 : 0;
                const int cym = genre == genreBlackMetal ? ride : crash;
                if (type < 0)
                {   // death metal double bass groove
                    for (int t = 0; t < g.barLen; t += S16) g.hit (kick, base + t, 102);
                    backbeat (snare, 118);
                    g.pulse (base, hhClosed, E8, 100, 86);
                }
                else if (type == 0)
                {
                    for (int t = 0; t < g.barLen; t += S16)
                    {
                        const bool down = (t / S16) % 2 == 0;
                        g.hit (down ? kick : snare, base + t, down ? 104 : 108);
                        if (down) g.hit (cym, base + t, (t % g.beatLen == 0) ? 100 : 80);
                    }
                }
                else if (type == 1)
                {
                    const int step = g.c > 0.75 ? S16 : E8;
                    for (int t = 0; t < g.barLen; t += step)
                    {
                        g.hit (kick, base + t, 104);
                        g.hit (snare, base + t, 108);
                        g.hit (cym, base + t, t % g.beatLen == 0 ? 102 : 84);
                    }
                }
                else
                {
                    for (int t = 0; t < g.barLen; t += S16) g.hit (kick, base + t, 102);
                    for (int t = 0; t < g.barLen; t += E8) { g.hit (snare, base + t, 110); g.hit (cym, base + t, t % g.beatLen == 0 ? 100 : 82); }
                }
                break;
            }
            case genreMetalMix:
                metalMixBar (g, base, mix, variation && g.chance (0.7));
                break;
            case genreGallop:
            {
                g.pulse (base, g.c > 0.5 ? crash : hhClosed, Q, 100, 90);
                backbeat (snare, 116);
                for (int b = 0; b < g.beats; ++b)
                    for (int t : { 0, E8, E8 + S16 })
                        g.hit (kick, base + b * g.beatLen + t, t == 0 ? 108 : 98);
                break;
            }
            case genreDjent:
            {
                // groups of three 16ths (K K .) running across the bar lines: a 3-over-4 polyrhythm
                g.pulse (base, china, Q, 104, 104);
                g.hit (snare, base + (g.beats / 2) * g.beatLen, 120);
                const int group = 3 * S16;
                for (int t = 0; t < g.barLen; t += S16)
                {
                    const int abs = base + t;
                    const int pos = (abs / S16) % 3;
                    if (pos == 0 || (pos == 1 && g.c > 0.4)) g.hit (kick, abs, pos == 0 ? 112 : 96);
                }
                juce::ignoreUnused (group);
                break;
            }
            default: break;
        }

        if (o.crashOnOne && bar == 0)
        {
            for (int lane : { hhClosed, hhOpen, ride }) g.clear (lane, base);
            g.hit (crash, base, 116);
            g.hit (kick, base, 112);
        }
        if (o.fill && bar == o.bars - 1)
        {
            if (genre >= genreMetal) randomFill (g, base, genre);
            else fillBar (g, base, genre);
        }
        else if (o.fill && genre >= genreMetal && o.bars >= 4 && bar % 4 == 3 && g.chance (0.6))
            randomFill (g, base, genre, 1);   // a short fill every four bars
    }
    return pattern;
}

// ------------------------------------------------------------------ MIDI

juce::Result exportMidi (const juce::ValueTree& d, const juce::ValueTree& pattern, double tempo, const juce::File& file)
{
    const auto c = compile (d, pattern, 1);
    if (c.events.empty()) return juce::Result::fail ("There are no drum hits to export.");
    juce::MidiFile mf;
    mf.setTicksPerQuarterNote (ppq);
    juce::MidiMessageSequence seq;
    seq.addEvent (juce::MidiMessage::tempoMetaEvent ((int) (60000000.0 / juce::jlimit (10.0, 999.0, tempo))), 0.0);
    int pn = 0, pd = 0;
    for (auto& b : c.bars)
        if (b.num != pn || b.den != pd)
        {
            seq.addEvent (juce::MidiMessage::timeSignatureMetaEvent (b.num, b.den), b.q * ppq);
            pn = b.num; pd = b.den;
        }
    auto name = juce::MidiMessage::textMetaEvent (3, pattern.isValid() ? pattern[ids::name].toString() : juce::String ("Drums"));
    seq.addEvent (name, 0.0);
    const double swingTicksPerSec = tempo / 60.0 * ppq;
    for (auto& e : c.events)
    {
        const double t = juce::jmax (0.0, e.q * ppq + e.offsetSec * swingTicksPerSec);
        const int note = pieceInfo (e.piece).gmNote;
        const auto vel = (juce::uint8) juce::jlimit (1, 127, juce::roundToInt (e.velocity * 127.0f));
        seq.addEvent (juce::MidiMessage::noteOn (10, note, vel), t);
        seq.addEvent (juce::MidiMessage::noteOff (10, note), t + ppq / 8.0);
    }
    seq.updateMatchedPairs();
    mf.addTrack (seq);
    file.deleteFile();
    juce::FileOutputStream out (file);
    if (! out.openedOk() || ! mf.writeTo (out, 1)) return juce::Result::fail ("Could not write " + file.getFullPathName());
    return juce::Result::ok();
}

MidiImport importAsOnePattern (juce::ValueTree d, std::vector<ImportBar> input, const juce::String& name, bool replaceSong,
                               juce::UndoManager* um)
{
    MidiImport res;
    // trailing empty bars are dropped; leading ones stay so bar 1 of the pattern is bar 1 of the song
    while (! input.empty() && input.back().hits.empty()) input.pop_back();
    if (input.empty()) { res.result = juce::Result::fail ("No playable drum notes were found."); return res; }
    bool meterChanges = false, triplets = false, fine = false;
    for (auto& b : input) meterChanges = meterChanges || b.num != input.front().num || b.den != input.front().den;
    auto p = makePattern (name, juce::jlimit (1, 32, input.front().num), juce::jlimit (1, 32, input.front().den), 1, 4);
    std::set<std::pair<int, int>> seen;   // the same piece twice at one tick: keep the first
    int start = 0;
    for (auto& b : input)
    {
        for (auto& x : b.hits)
        {
            const int tick = start + x[1];
            if (! seen.insert ({ x[0], tick }).second) continue;
            if (tick % (ppq / 4) != 0 && tick % (ppq / 6) == 0) triplets = true;
            else if (tick % (ppq / 4) != 0) fine = true;
            juce::ValueTree hit (ids::HIT);
            hit.setProperty (ids::lane, x[0], nullptr);
            hit.setProperty (ids::tick, tick, nullptr);
            hit.setProperty (ids::vel, juce::jlimit (1, 127, x[2]), nullptr);
            p.appendChild (hit, nullptr);
            ++res.hits;
        }
        start += juce::jlimit (1, 32, b.num) * ppq * 4 / juce::jlimit (1, 32, b.den);
    }
    p.setProperty (ids::grid, triplets ? 6 : (fine ? 8 : 4), nullptr);
    p.setProperty (ids::bars, juce::jlimit (1, maxBars, (start + barTicks (p) - 1) / barTicks (p)), nullptr);
    patterns (d).appendChild (p, um);
    if (replaceSong) song (d).removeAllChildren (um);
    if (song (d).getNumChildren() == 0) { addSection (d, p[ids::id].toString(), 1, -1, um); res.sections = 1; }
    if (meterChanges)
        res.warnings.add ("The drums change time signature; they are kept as one pattern in " + juce::String (input.front().num) + "/"
                          + juce::String (input.front().den) + " (every hit keeps its exact position, but bar lines after the change are drawn in that meter).");
    res.patterns = 1;
    res.bars = (int) p[ids::bars];
    res.firstPatternId = p[ids::id].toString();
    d.setProperty (ids::selected, res.firstPatternId, nullptr);
    return res;
}

MidiImport importMidi (juce::ValueTree d, const juce::File& file, juce::UndoManager* um)
{
    MidiImport res;
    juce::FileInputStream in (file);
    juce::MidiFile mf;
    if (! in.openedOk() || ! mf.readFrom (in)) { res.result = juce::Result::fail ("Not a readable MIDI file."); return res; }
    if (mf.getTimeFormat() <= 0) { res.result = juce::Result::fail ("SMPTE-timed MIDI files are not supported."); return res; }
    const double scale = (double) ppq / mf.getTimeFormat();

    struct Sig { int tick, num, den; };
    struct N { int tick, note, vel; };
    std::vector<Sig> sigs;
    std::vector<std::pair<int, double>> tempos;
    std::vector<N> all, ch10;
    for (int t = 0; t < mf.getNumTracks(); ++t)
        for (auto* ev : *mf.getTrack (t))
        {
            const auto& m = ev->message;
            const int tick = juce::roundToInt (m.getTimeStamp() * scale);
            if (m.isTimeSignatureMetaEvent()) { int n = 4, dd = 4; m.getTimeSignatureInfo (n, dd); sigs.push_back ({ tick, juce::jlimit (1, 32, n), juce::jlimit (1, 32, dd) }); }
            else if (m.isTempoMetaEvent()) tempos.push_back ({ tick, 60.0 / m.getTempoSecondsPerQuarterNote() });
            else if (m.isNoteOn())
            {
                N n { tick, m.getNoteNumber(), m.getVelocity() };
                all.push_back (n);
                if (m.getChannel() == 10) ch10.push_back (n);
            }
        }
    auto& notes = ch10.empty() ? all : ch10;
    if (notes.empty()) { res.result = juce::Result::fail ("The MIDI file contains no notes."); return res; }
    std::stable_sort (sigs.begin(), sigs.end(), [] (const Sig& a, const Sig& b) { return a.tick < b.tick; });
    std::stable_sort (tempos.begin(), tempos.end());
    std::stable_sort (notes.begin(), notes.end(), [] (const N& a, const N& b) { return a.tick < b.tick; });

    // tempo
    if (! tempos.empty())
    {
        res.tempo = std::round (juce::jlimit (10.0, 999.0, tempos.front().second) * 100.0) / 100.0;  // MIDI stores whole microseconds
        bool changes = false;
        for (auto& [tick, bpm] : tempos) changes = changes || std::abs (bpm - tempos.front().second) > 0.05;
        if (changes) res.warnings.add ("The file changes tempo; the drum song plays at " + juce::String (res.tempo, 1)
                                       + " BPM throughout (tempo changes in drum songs are not supported yet).");
    }

    // bar grid following the meter changes
    struct Bar { int start, len, num, den; };
    std::vector<Bar> bars;
    const int lastTick = notes.back().tick;
    int num = 4, den = 4, pos = 0;
    size_t si = 0;
    while (pos <= lastTick && bars.size() < 4000)
    {
        while (si < sigs.size() && sigs[si].tick <= pos) { num = sigs[si].num; den = sigs[si].den; ++si; }
        const int len = num * ppq * 4 / den;
        bars.push_back ({ pos, len, num, den });
        pos += len;
    }
    if (bars.size() >= 4000) res.warnings.add ("Only the first 4000 bars were imported.");

    // hits per bar (mapped to kit pieces)
    std::map<int, int> unmapped;
    std::vector<std::vector<std::array<int, 3>>> barHits (bars.size());
    size_t bi = 0;
    for (auto& n : notes)
    {
        while (bi + 1 < bars.size() && n.tick >= bars[bi].start + bars[bi].len) ++bi;
        if (n.tick >= bars[bi].start + bars[bi].len) continue;
        const int piece = pieceForGmNote (n.note);
        if (piece < 0) { ++unmapped[n.note]; continue; }
        barHits[bi].push_back ({ piece, n.tick - bars[bi].start, juce::jlimit (1, 127, n.vel) });
        ++res.hits;
    }
    if (! unmapped.empty())
    {
        juce::StringArray list;
        int count = 0;
        for (auto& [note, c] : unmapped) { list.add (juce::String (note)); count += c; }
        res.warnings.add (juce::String (count) + " note(s) use sounds this kit doesn't have (MIDI notes " + list.joinIntoString (", ")
                          + ", e.g. tambourine or Latin percussion) and were skipped.");
    }
    std::vector<ImportBar> ib;
    for (size_t b = 0; b < bars.size(); ++b) ib.push_back ({ bars[b].num, bars[b].den, barHits[b] });
    const int counted = res.hits;
    auto one = importAsOnePattern (d, ib, file.getFileNameWithoutExtension(), false, um);
    if (one.result.failed()) { res.result = one.result; return res; }
    res.hits = counted;
    res.patterns = one.patterns;
    res.sections = one.sections;
    res.bars = one.bars;
    res.firstPatternId = one.firstPatternId;
    res.warnings.addArray (one.warnings);
    return res;
}

} // namespace ff::drums
