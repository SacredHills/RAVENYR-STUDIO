#include "QuantizePlan.h"
#include "Timeline.h"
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

std::vector<Cut> cuts (const std::vector<HitPlan>& hits, double preroll)
{
    std::vector<Cut> out;
    double current = 0.0, prevTime = -1.0e9;
    for (auto& h : hits)
    {
        if (std::abs (h.shift - current) > 1.0e-5)
        {
            const double room = h.time - prevTime;
            const double lead = juce::jmin (preroll, 0.4 * room);
            out.push_back ({ juce::jmax (0.0, h.time - lead), h.shift });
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
    const double start = (double) clip[ids::start], len = (double) clip[ids::length], off = (double) clip[ids::offset];
    const double end = start + len;
    std::vector<double> bounds { start };
    for (auto& c : cs)
        if (c.time > start + 0.002 && c.time < end - 0.002) bounds.push_back (c.time);
    bounds.push_back (end);
    const int n = (int) bounds.size() - 1;
    auto parent = clip.getParent();
    const int at = parent.indexOf (clip);
    int insertAt = at + 1;
    const double fadeIn0 = (double) clip[ids::fadeIn], fadeOut0 = (double) clip[ids::fadeOut];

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
        double newLen = (e - s) + (g < 0 ? g : juce::jmin (g, fillMax));
        double newStart = s + d, srcOff = off + (s - start);
        if (newStart < 0.0) { srcOff -= newStart; newLen += newStart; newStart = 0.0; }
        if (newLen < 0.001 && n > 1)   // slid entirely before time zero: nothing left of it
        {
            if (i == 0) { parent.removeChild (clip, um); insertAt = at; }
            continue;
        }
        newLen = juce::jmax (0.001, newLen);
        auto p = pieces[(size_t) i];
        auto set = [&] (const juce::Identifier& id, double v) { p.setProperty (id, v, i == 0 ? um : nullptr); };   // new pieces are not in the tree yet; adding them is the undoable step
        set (ids::start, newStart);
        set (ids::length, newLen);
        set (ids::offset, srcOff);
        set (ids::fadeIn, juce::jmin (i == 0 ? fadeIn0 : xfade, newLen * 0.5));
        set (ids::fadeOut, juce::jmin (i == n - 1 ? fadeOut0 : xfade, newLen * 0.5));
        if (i > 0) parent.addChild (p, insertAt++, um);
    }
    return n;
}
}
