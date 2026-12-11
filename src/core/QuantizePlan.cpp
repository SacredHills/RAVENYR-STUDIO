#include "QuantizePlan.h"
#include "Timeline.h"
#include <algorithm>
#include <cmath>

namespace ff::quantize
{
std::vector<HitPlan> plan (const std::vector<double>& hits, const TempoMap& map, const Settings& s)
{
    std::vector<HitPlan> out;
    double step = 4.0 / juce::jmax (1.0, s.gridNote);   // quarter notes per grid step
    if (s.triplet) step *= 2.0 / 3.0;
    for (auto t : hits)
    {
        HitPlan h;
        h.time = t;
        const double q = map.quarterAtSeconds (t);
        h.target = map.secondsAtQuarter (std::round (q / step) * step);
        h.errorSec = t - h.target;
        const double away = std::abs (h.errorSec);
        h.moves = away > s.thresholdSec && away <= s.maxShiftSec && h.target >= 0.0;
        h.shift = h.moves ? -h.errorSec * juce::jlimit (0.0, 1.0, s.strength) : 0.0;
        out.push_back (h);
    }
    return out;
}

std::vector<Cut> cuts (const std::vector<HitPlan>& hits, double preroll, double xfade)
{
    return cuts (hits, {}, preroll, xfade);
}

std::vector<Cut> cuts (const std::vector<HitPlan>& hits, const std::vector<double>& guards, double preroll, double xfade, double cluster)
{
    std::vector<Cut> out;
    double current = 0.0, prevTime = -1.0e9;
    // the latest guard onset strictly in front of t (more than half a millisecond: the same hit found on another track is not "in front")
    const auto guardBefore = [&guards] (double t) {
        auto it = std::lower_bound (guards.begin(), guards.end(), t - 0.0005);
        return it == guards.begin() ? -1.0e9 : *(it - 1);
    };
    for (auto& h : hits)
    {
        if (std::abs (h.shift - current) > 1.0e-5)
        {
            // the transient the cut has to stay in front of: the first of a run of onsets (on any track) that lead into this hit,
            // but never one that belongs to the previous hit
            double front = h.time;
            for (;;)
            {
                const double g = guardBefore (front);
                if (g <= prevTime + 0.004 || front - g > cluster) break;
                front = g;
            }
            const double before = juce::jmax (prevTime, guardBefore (front));
            const double room = front - before;
            const double later = juce::jmax (0.0, h.shift - current);   // the gap this cut opens up in front of the hit
            const double lead = juce::jmin (preroll + later + xfade, 0.5 * room);
            out.push_back ({ juce::jmax (0.0, front - lead), h.shift, front });
            current = h.shift;
        }
        prevTime = h.time;
    }
    return out;
}

double shiftAt (const std::vector<Cut>& cs, double t)
{
    double s = 0.0;
    for (auto& c : cs) { if (c.time <= t + 1.0e-9) s = c.shift; else break; }
    return s;
}

int shiftClip (juce::ValueTree clip, const std::vector<Cut>& cs, double xfade, double fillMax, juce::UndoManager* um)
{
    using namespace timeline;
    constexpr double guard = 0.002;   // stay this far in front of a transient
    const double start = (double) clip[ids::start], len = (double) clip[ids::length], off = (double) clip[ids::offset];
    const double end = start + len;
    std::vector<double> bounds { start };
    std::vector<const Cut*> at_ { nullptr };
    for (auto& c : cs)
        if (c.time > start + 0.002 && c.time < end - 0.002) { bounds.push_back (c.time); at_.push_back (&c); }
    bounds.push_back (end);
    at_.push_back (nullptr);
    const int n = (int) bounds.size() - 1;
    auto parent = clip.getParent();
    const int at = parent.indexOf (clip);
    int insertAt = at + 1;
    const double fadeIn0 = (double) clip[ids::fadeIn], fadeOut0 = (double) clip[ids::fadeOut];

    // crossfade at each cut: as long as asked, but it must be over before the transient behind the cut
    std::vector<double> xf (bounds.size(), xfade);
    for (size_t k = 0; k < at_.size(); ++k)
        if (at_[k] != nullptr && at_[k]->hit >= 0.0)
            xf[k] = juce::jlimit (0.0005, xfade, at_[k]->hit - at_[k]->time - guard);

    std::vector<double> rest ((size_t) n + 1, 0.0);   // the part of a gap in front of piece i that the piece before could not cover
    std::vector<juce::ValueTree> pieces;
    for (int i = 0; i < n; ++i)
    {
        if (i == 0) pieces.push_back (clip);
        else
        {
            auto c = clip.createCopy();
            c.setProperty (ids::id, newId(), nullptr);
            pieces.push_back (c);
        }
    }
    for (int i = 0; i < n; ++i)
    {
        const double s = bounds[(size_t) i], e = bounds[(size_t) i + 1];
        const double d = shiftAt (cs, s), dNext = i + 1 < n ? shiftAt (cs, bounds[(size_t) i + 1]) : d;
        const double g = dNext - d;
        double fill = 0.0;
        if (g > 0.0 && i + 1 < n)   // the next piece starts later: keep playing the original audio, but stop before its transient
        {
            fill = juce::jmin (g, fillMax);
            if (auto* nx = at_[(size_t) i + 1]; nx != nullptr && nx->hit >= 0.0)
                fill = juce::jmin (fill, juce::jmax (0.0, nx->hit - nx->time - guard - xf[(size_t) i + 1]));
            rest[(size_t) i + 1] = juce::jmax (0.0, g - fill);   // never a hole: the next piece reaches back for it (below)
        }
        double newLen = (e - s) + (g < 0 ? g : fill);
        double newStart = s + d, srcOff = off + (s - start);
        if (rest[(size_t) i] > 0.0)   // start this piece a little earlier in the source, so it begins where the piece before runs out
        {
            newStart -= rest[(size_t) i]; srcOff -= rest[(size_t) i]; newLen += rest[(size_t) i];
            if (srcOff < 0.0) { newStart -= srcOff; newLen += srcOff; srcOff = 0.0; }
        }
        if (newStart < 0.0) { srcOff -= newStart; newLen += newStart; newStart = 0.0; }
        if (newLen < 0.001 && n > 1)   // slid entirely before time zero: nothing left of it
        {
            if (i == 0) { parent.removeChild (clip, um); insertAt = at; }
            continue;
        }
        if (i + 1 < n) newLen += xf[(size_t) i + 1];   // run on under the next piece's fade-in: a crossfade, not a dip
        newLen = juce::jmax (0.001, newLen);
        auto p = pieces[(size_t) i];
        auto set = [&] (const juce::Identifier& id, double v) { p.setProperty (id, v, i == 0 ? um : nullptr); };   // new pieces are not in the tree yet; adding them is the undoable step
        set (ids::start, newStart);
        set (ids::length, newLen);
        set (ids::offset, srcOff);
        set (ids::fadeIn, juce::jmin (i == 0 ? fadeIn0 : xf[(size_t) i], newLen * 0.5));
        set (ids::fadeOut, juce::jmin (i == n - 1 ? fadeOut0 : xf[(size_t) i + 1], newLen * 0.5));
        if (i > 0) parent.addChild (p, insertAt++, um);
    }
    return n;
}
}
