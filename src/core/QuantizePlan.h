#pragma once
#include "TempoMap.h"
#include <juce_data_structures/juce_data_structures.h>
#include <vector>

/** Lining recorded audio (a drum kit, say) up to the tempo grid: where each hit should go, and how to cut and move the clips to get there. */
namespace ff::quantize
{
struct Settings
{
    double gridNote = 16.0;       // 4 = quarter notes, 8 = eighths, 16 = sixteenths, 32 ...
    bool triplet = false;
    double strength = 1.0;        // 0..1: how far a hit moves towards the grid (0.7 keeps some of the feel)
    double thresholdSec = 0.002;  // hits already this close to the grid are left alone
    double maxShiftSec = 0.05;    // a hit further off than this is not "a bit early / late" (a deliberate off-grid note): left alone
};

struct HitPlan
{
    double time = 0, target = 0, shift = 0;
    double errorSec = 0;          // the whole distance to the grid, before strength: + = late
    bool moves = false;
};

std::vector<HitPlan> plan (const std::vector<double>& hits, const TempoMap&, const Settings&);

/** From `time` on, until the next cut, audio moves by `shift` seconds. `hit` is where the transient the cut sits in front of starts
    (negative = not known), so the piece before the cut knows how far it may keep playing without reaching that transient. */
struct Cut { double time = 0, shift = 0, hit = -1.0; };
/** One cut just before every hit whose shift differs from the one before it. The cut is `preroll` in front of the transient, and
    further ahead (by the distance the hit moves later, plus `xfade`) so that the piece before it can keep playing the original audio
    across the gap that opens up; never more than half the gap to the previous hit. */
std::vector<Cut> cuts (const std::vector<HitPlan>&, double preroll = 0.015, double xfade = 0.0);
/** The same, but a cut never lands inside a drum hit of another track. `guards` are the onset times (sorted) found on every track
    that moves with the kit: if a tom is struck just before the snare that has to move, the cut goes in front of the tom, not
    between its attack and its decay. Onsets closer together than `cluster` (120 ms, a fill) count as one gesture. */
std::vector<Cut> cuts (const std::vector<HitPlan>&, const std::vector<double>& guards, double preroll, double xfade, double cluster = 0.12);
/** The shift that applies at `t` (0 before the first cut). */
double shiftAt (const std::vector<Cut>&, double t);

/** Cuts a clip at the cuts that fall inside it and moves each piece by its shift (children of the clip's track; one undo
    transaction is the caller's business). Where a piece moves later, the piece before it keeps playing the original audio to
    cover the gap (by up to `fillMax`, and never into the transient it sits in front of); where it moves earlier the piece before it
    is shortened. Every cut is a real crossfade of `xfade`: the piece before runs on under the fade-in of the next one.
    Returns how many pieces the clip became. */
int shiftClip (juce::ValueTree clip, const std::vector<Cut>&, double xfade, double fillMax, juce::UndoManager*);
}
