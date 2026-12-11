#include "QuantizeDialog.h"

namespace ff
{
using namespace timeline;

QuantizeDialog::Row::Row (QuantizeDialog&, juce::String i, juce::String n) : id (std::move (i)), name (std::move (n))
{
    label.setText (name, juce::dontSendNotification);
    styleLabel (label, 13.0f, palette::text);
    label.setMinimumHorizontalScale (0.7f);
    addAndMakeVisible (label);
    for (auto* b : { &move, &find, &protect }) addAndMakeVisible (b);
}

void QuantizeDialog::Row::resized()
{
    auto r = getLocalBounds();
    protect.setBounds (r.removeFromRight (80).withSizeKeepingCentre (24, 24));
    find.setBounds (r.removeFromRight (80).withSizeKeepingCentre (24, 24));
    move.setBounds (r.removeFromRight (80).withSizeKeepingCentre (24, 24));
    label.setBounds (r);
}

QuantizeDialog::QuantizeDialog (ProjectDocument& d, McpServer& s, juce::PropertiesFile& p) : doc (d), server (s), settings (p)
{
    styleLabel (intro, 13.0f, palette::textDim);
    intro.setJustificationType (juce::Justification::topLeft);
    intro.setText ("Moves the hits of a recorded kit onto the grid. Tick the tracks that should move (all of them, so the kit stays in phase), "
                   "the track whose hits decide where (usually the snare), and the tracks no cut may go through (kick, snare, toms).", juce::dontSendNotification);
    addAndMakeVisible (intro);
    for (auto* h : { &headMove, &headFind, &headProtect }) { styleLabel (*h, 12.0f, palette::textDim, true); h->setJustificationType (juce::Justification::centred); addAndMakeVisible (h); }
    headMove.setText ("Move", juce::dontSendNotification);
    headFind.setText ("Find hits", juce::dontSendNotification);
    headProtect.setText ("Don't cut", juce::dontSendNotification);
    viewport.setViewedComponent (&rowHolder, false);
    viewport.setScrollBarsShown (true, false);
    addAndMakeVisible (viewport);

    rangeLabel.setText ("Where", juce::dontSendNotification);
    styleLabel (rangeLabel, 13.0f, palette::textDim);
    range.addItem ("The whole song", 1);
    range.addItem ("The loop range on the ruler", 2);
    range.addItem ("Only the selected clips", 3);
    range.setItemEnabled (3, false);
    range.setSelectedId (1, juce::dontSendNotification);
    range.onChange = [this] { applyButton.setEnabled (false); };
    addAndMakeVisible (rangeLabel);
    addAndMakeVisible (range);

    grid.addItem ("1/4 (beat)", 4);
    grid.addItem ("1/8", 8);
    grid.addItem ("1/16", 16);
    grid.addItem ("1/32", 32);
    grid.setSelectedId (settings.getIntValue ("qzGrid", 16), juce::dontSendNotification);
    triplet.setToggleState (settings.getBoolValue ("qzTriplet", false), juce::dontSendNotification);
    addAndMakeVisible (grid);
    addAndMakeVisible (triplet);

    auto setup = [this] (Knob& k, const juce::String& text, double lo, double hi, double step, double def, const juce::String& key, const juce::String& suffix, const juce::String& tip) {
        k.label.setText (text, juce::dontSendNotification);
        styleLabel (k.label, 13.0f, palette::textDim);
        k.label.setTooltip (tip);
        k.slider.setSliderStyle (juce::Slider::LinearHorizontal);
        k.slider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 72, 22);
        k.slider.setRange (lo, hi, step);
        k.slider.setTextValueSuffix (suffix);
        k.slider.setValue (settings.getDoubleValue (key, def), juce::dontSendNotification);
        k.slider.setTooltip (tip);
        k.slider.onValueChange = [this, key, &k] { settings.setValue (key, k.slider.getValue()); applyButton.setEnabled (false); };
        addAndMakeVisible (k.label);
        addAndMakeVisible (k.slider);
    };
    setup (tolerance, "Leave alone if closer than", 0, 40, 1, 20, "qzTol", " ms", "A hit already this close to a grid line stays where it is (this keeps the feel and means fewer cuts).");
    setup (maxShift, "Leave alone if further than", 10, 150, 1, 60, "qzMax", " ms", "A hit this far from every grid line is probably a deliberate push or drag, so it is not moved.");
    setup (strength, "Strength", 0, 100, 1, 100, "qzStr", " %", "100 % puts a hit exactly on the grid; less moves it only part of the way.");
    setup (sensitivity, "Hit detection", 0, 100, 1, 50, "qzSens", " %", "Higher finds softer hits; lower ignores them.");
    setup (fade, "Crossfade at each cut", 1, 12, 1, 6, "qzFade", " ms", "Every cut is a crossfade of this length.");

    result.setJustificationType (juce::Justification::topLeft);
    styleLabel (result, 13.0f, palette::text);
    addAndMakeVisible (result);

    analyzeButton.onClick = [this] { run (false); };
    applyButton.onClick = [this] { run (true); };
    applyButton.setColour (juce::TextButton::buttonColourId, palette::accent);
    applyButton.setColour (juce::TextButton::textColourOffId, palette::onAccent);
    applyButton.setEnabled (false);
    addAndMakeVisible (analyzeButton);
    addAndMakeVisible (applyButton);
    for (auto* b : { (juce::Component*) &grid, (juce::Component*) &triplet }) (void) b;
    grid.onChange = [this] { settings.setValue ("qzGrid", grid.getSelectedId()); applyButton.setEnabled (false); };
    triplet.onClick = [this] { settings.setValue ("qzTriplet", triplet.getToggleState()); applyButton.setEnabled (false); };
    setSize (640, 680);
    refresh();
}

QuantizeDialog::~QuantizeDialog() = default;

static juce::String clock (double t)
{
    const int m = (int) (t / 60.0);
    return juce::String (m) + ":" + juce::String (t - m * 60.0, 1).paddedLeft ('0', 4);
}

void QuantizeDialog::readLoopRange()
{
    auto t = doc.transport();
    rangeStart = (double) t[project::ids::loopStart];
    rangeEnd = (double) t[project::ids::loopEnd];
    const bool has = rangeEnd > rangeStart + 0.01;
    range.changeItemText (2, has ? "The loop range on the ruler  (" + clock (rangeStart) + " to " + clock (rangeEnd) + ")"
                                 : juce::String ("The loop range on the ruler  (none drawn: drag in the ruler's top strip)"));
    range.setItemEnabled (2, has);
    if (! has && range.getSelectedId() == 2) range.setSelectedId (1, juce::dontSendNotification);
}

void QuantizeDialog::setScope (bool fromMenu, bool hasSelection, double s0, double s1, const juce::Array<juce::ValueTree>& movers)
{
    refresh();
    selStart = hasSelection ? s0 : 0.0;
    selEnd = hasSelection ? s1 : 0.0;
    range.changeItemText (3, hasSelection ? "Only the selected clips  (" + clock (selStart) + " to " + clock (selEnd) + ")" : juce::String ("Only the selected clips  (none selected)"));
    range.setItemEnabled (3, hasSelection);
    if (! hasSelection && range.getSelectedId() == 3) range.setSelectedId (1, juce::dontSendNotification);
    if (! fromMenu) return;
    if (! movers.isEmpty())
        for (auto* r : rows)
        {
            bool in = false;
            for (auto& m : movers) in = in || m[ids::id].toString() == r->id;
            r->move.setToggleState (in, juce::dontSendNotification);
        }
    if (hasSelection) range.setSelectedId (3, juce::dontSendNotification);
    else if (rangeEnd > rangeStart + 0.01) range.setSelectedId (2, juce::dontSendNotification);
    else result.setText ("Nothing is selected and there is no loop range. Slice the part you want to fix, select its clips on every track, then right-click one. "
                         "For now this is set to the whole song.", juce::dontSendNotification);
    saveChoices();
}

void QuantizeDialog::autoPick (Row& r, bool anySnare)
{
    const auto n = r.name.toLowerCase();
    const bool drumPart = n.contains ("kick") || n.contains ("snare") || n.contains ("tom");
    r.move.setToggleState (true, juce::dontSendNotification);
    r.find.setToggleState (anySnare ? n.contains ("snare") : n.contains ("kick"), juce::dontSendNotification);
    r.protect.setToggleState (drumPart, juce::dontSendNotification);
}

void QuantizeDialog::saveChoices()
{
    for (auto* r : rows) remembered[r->id] = { r->move.getToggleState(), r->find.getToggleState(), r->protect.getToggleState() };
}

void QuantizeDialog::refresh()
{
    saveChoices();
    readLoopRange();
    rows.clear();
    rowHolder.removeAllChildren();
    bool anySnare = false;
    juce::Array<std::pair<juce::String, juce::String>> found;
    for (auto t : doc.tracks())
    {
        if (! isAudioTrack (t) || isFolder (t)) continue;
        found.add ({ t[ids::id].toString(), t[ids::name].toString() });
        anySnare = anySnare || t[ids::name].toString().containsIgnoreCase ("snare");
    }
    for (auto& f : found)
    {
        auto* r = rows.add (new Row (*this, f.first, f.second));
        if (auto it = remembered.find (f.first); it != remembered.end())
        {
            r->move.setToggleState (it->second[0], juce::dontSendNotification);
            r->find.setToggleState (it->second[1], juce::dontSendNotification);
            r->protect.setToggleState (it->second[2], juce::dontSendNotification);
        }
        else autoPick (*r, anySnare);
        for (auto* b : { &r->move, &r->find, &r->protect }) b->onClick = [this] { applyButton.setEnabled (false); };
        rowHolder.addAndMakeVisible (r);
    }
    result.setText (found.isEmpty() ? "There are no audio tracks to quantize. Import or record some drums first." : "Press Analyze to see what would change. Nothing is touched until you press Apply.",
                    juce::dontSendNotification);
    analyzeButton.setEnabled (! found.isEmpty());
    applyButton.setEnabled (false);
    resized();
}

juce::var QuantizeDialog::buildArgs (bool apply) const
{
    auto* o = new juce::DynamicObject();
    juce::Array<juce::var> move, find, protect;
    for (auto* r : rows)
    {
        if (r->move.getToggleState()) move.add (r->id);
        if (r->find.getToggleState()) find.add (r->id);
        if (r->protect.getToggleState()) protect.add (r->id);
    }
    o->setProperty ("tracks", move);
    o->setProperty ("detect_from", find);
    o->setProperty ("guard_from", protect.isEmpty() ? find : protect);
    o->setProperty ("grid", grid.getSelectedId());
    o->setProperty ("triplet", triplet.getToggleState());
    o->setProperty ("threshold_ms", tolerance.slider.getValue());
    o->setProperty ("max_shift_ms", maxShift.slider.getValue());
    o->setProperty ("strength", strength.slider.getValue() / 100.0);
    o->setProperty ("sensitivity", sensitivity.slider.getValue() / 100.0);
    o->setProperty ("crossfade_ms", fade.slider.getValue());
    if (range.getSelectedId() == 2) { o->setProperty ("start", rangeStart); o->setProperty ("end", rangeEnd); }
    if (range.getSelectedId() == 3) { o->setProperty ("start", selStart); o->setProperty ("end", selEnd); }
    o->setProperty ("apply", apply);
    return juce::var (o);
}

void QuantizeDialog::setBusy (bool b)
{
    busy = b;
    analyzeButton.setEnabled (! b);
    if (b) applyButton.setEnabled (false);
    setMouseCursor (b ? juce::MouseCursor::WaitCursor : juce::MouseCursor::NormalCursor);
}

void QuantizeDialog::run (bool apply)
{
    if (busy) return;
    saveChoices();
    bool anyMove = false, anyFind = false;
    for (auto* r : rows) { anyMove = anyMove || r->move.getToggleState(); anyFind = anyFind || r->find.getToggleState(); }
    if (! anyMove || ! anyFind)
    {
        result.setText ("Tick at least one track under \"Move\" and one under \"Find hits\" (the snare is a good choice).", juce::dontSendNotification);
        return;
    }
    const auto args = buildArgs (apply);
    setBusy (true);
    result.setText (apply ? "Applying..." : "Listening for hits...", juce::dontSendNotification);
    juce::Component::SafePointer<QuantizeDialog> safe (this);
    juce::Thread::launch ([safe, args, apply, this] {
        juce::var out;
        juce::String error;
        try { out = server.callTool ("quantize_audio", args); }
        catch (const std::exception& e) { error = e.what(); }
        juce::MessageManager::callAsync ([safe, out, error, apply] {
            if (safe == nullptr) return;
            safe->setBusy (false);
            if (error.isNotEmpty()) { safe->result.setText ("Could not do that: " + error, juce::dontSendNotification); return; }
            safe->showResult (out, apply);
        });
    });
}

void QuantizeDialog::showResult (const juce::var& v, bool applied)
{
    auto num = [&v] (const char* a, const char* b) { return (double) v[a][b]; };
    const int found = (int) v["hits_found"], moved = (int) v["hits_moved"];
    juce::String t;
    if (found == 0) t = "No hits were found on the \"Find hits\" tracks. Try a higher hit detection, or pick the snare or kick.";
    else
    {
        t << found << " hits found, " << moved << " would move (the biggest by " << juce::String ((double) v["largest_move_ms"], 1) << " ms); " << (found - moved) << " are left alone.\n"
          << "Timing against the grid: spread " << juce::String (num ("timing_before", "spread_ms"), 1) << " ms  ->  " << juce::String (num ("timing_after", "spread_ms"), 1) << " ms.  "
          << "Within 5 ms: " << (int) num ("timing_before", "within_5ms") << "  ->  " << (int) num ("timing_after", "within_5ms") << " of " << found << ".";
        if (applied) t = "Done. " + t.replace ("would move", "moved") + "\nIt is one undo step: Edit > Undo takes it all back. Listen to it, and undo if a hit sounds wrong.";
        else if (moved == 0) t << "\nNothing needs to move at these settings.";
    }
    result.setText (t, juce::dontSendNotification);
    applyButton.setEnabled (! applied && moved > 0);
}

void QuantizeDialog::paint (juce::Graphics& g) { g.fillAll (palette::panel); }

void QuantizeDialog::resized()
{
    auto r = getLocalBounds().reduced (16);
    intro.setBounds (r.removeFromTop (54));
    r.removeFromTop (4);
    auto head = r.removeFromTop (22);
    head.removeFromRight (viewport.getScrollBarThickness());
    headProtect.setBounds (head.removeFromRight (80));
    headFind.setBounds (head.removeFromRight (80));
    headMove.setBounds (head.removeFromRight (80));
    const int listH = juce::jlimit (60, 250, rows.size() * 28 + 2);
    viewport.setBounds (r.removeFromTop (listH));
    const int w = viewport.getMaximumVisibleWidth();
    int y = 0;
    for (auto* row : rows) { row->setBounds (0, y, w, 28); y += 28; }
    rowHolder.setSize (w, y);
    r.removeFromTop (10);
    {
        auto w = r.removeFromTop (28);
        rangeLabel.setBounds (w.removeFromLeft (60));
        range.setBounds (w);
        r.removeFromTop (8);
    }
    auto g = r.removeFromTop (28);
    grid.setBounds (g.removeFromLeft (150));
    g.removeFromLeft (10);
    triplet.setBounds (g.removeFromLeft (100));
    r.removeFromTop (8);
    for (auto* k : { &tolerance, &maxShift, &strength, &sensitivity, &fade })
    {
        auto row = r.removeFromTop (30);
        k->label.setBounds (row.removeFromLeft (200));
        k->slider.setBounds (row);
        r.removeFromTop (2);
    }
    r.removeFromTop (6);
    auto buttons = r.removeFromBottom (34);
    applyButton.setBounds (buttons.removeFromRight (110));
    buttons.removeFromRight (8);
    analyzeButton.setBounds (buttons.removeFromRight (110));
    result.setBounds (r.reduced (0, 4));
}
}
