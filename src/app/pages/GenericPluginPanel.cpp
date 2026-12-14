#include "GenericPluginPanel.h"
#include "../StudioLookAndFeel.h"
#include "engine/fx/ScrollSafeSlider.h"

namespace ff
{
namespace
{
constexpr int cellW = 60, cellH = 82, maxShown = 240;

juce::String valueText (juce::AudioProcessorParameter& p, float normalised)
{
    auto t = p.getText (normalised, 24);
    const auto unit = p.getLabel();
    if (unit.isNotEmpty() && ! t.containsIgnoreCase (unit)) t << " " << unit;
    return t;
}
} // namespace

/** One parameter's control: label on top, the control, the plugin's value text below. */
struct GenericPluginPanel::Cell final : juce::Component
{
    Cell (GenericPluginPanel& o, juce::AudioProcessorParameter& prm) : owner (o), p (prm)
    {
        name.setText (p.getName (32), juce::dontSendNotification);
        name.setJustificationType (juce::Justification::centred);
        name.setFont (uiFont (10.5f));
        name.setColour (juce::Label::textColourId, palette::textDim);
        name.setMinimumHorizontalScale (0.7f);
        addAndMakeVisible (name);
        const int steps = p.getNumSteps();
        if (p.isBoolean() || steps == 2)
        {
            kind = 1;
            toggle.setClickingTogglesState (false);
            toggle.onClick = [this] { owner.beginEdit(); p.beginChangeGesture(); p.setValueNotifyingHost (p.getValue() > 0.5f ? 0.0f : 1.0f); p.endChangeGesture(); owner.endEdit(); sync (true); };
            addAndMakeVisible (toggle);
        }
        else if (p.isDiscrete() && steps > 2 && steps <= 32)
        {
            kind = 2;
            for (int i = 0; i < steps; ++i) combo.addItem (p.getText ((float) i / (float) (steps - 1), 24), i + 1);
            combo.onChange = [this] {
                if (syncing) return;
                owner.beginEdit(); p.beginChangeGesture();
                p.setValueNotifyingHost ((float) (combo.getSelectedId() - 1) / (float) (p.getNumSteps() - 1));
                p.endChangeGesture(); owner.endEdit();
            };
            addAndMakeVisible (combo);
        }
        else
        {
            slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
            slider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
            slider.setRange (0.0, 1.0, steps > 2 && steps < 1000 ? 1.0 / (steps - 1) : 0.0);
            slider.setDoubleClickReturnValue (true, (double) p.getDefaultValue());
            slider.onDragStart = [this] { dragging = true; owner.beginEdit(); p.beginChangeGesture(); };
            slider.onValueChange = [this] { if (! syncing) p.setValueNotifyingHost ((float) slider.getValue()); text.setText (valueText (p, (float) slider.getValue()), juce::dontSendNotification); };
            slider.onDragEnd = [this] { p.endChangeGesture(); dragging = false; owner.endEdit(); };
            addAndMakeVisible (slider);
        }
        text.setJustificationType (juce::Justification::centred);
        text.setFont (uiFont (10.5f));
        text.setMinimumHorizontalScale (0.7f);
        addAndMakeVisible (text);
        sync (true);
    }
    void sync (bool force)
    {
        if (dragging) return;
        const float v = p.getValue();
        if (! force && std::abs (v - last) < 1.0e-6f) return;
        last = v;
        const juce::ScopedValueSetter<bool> s (syncing, true);
        if (kind == 0) slider.setValue ((double) v, juce::dontSendNotification);
        else if (kind == 1) { toggle.setToggleState (v > 0.5f, juce::dontSendNotification); toggle.setButtonText (v > 0.5f ? "On" : "Off"); }
        else combo.setSelectedId (juce::roundToInt (v * (float) (p.getNumSteps() - 1)) + 1, juce::dontSendNotification);
        text.setText (kind == 0 ? valueText (p, v) : juce::String(), juce::dontSendNotification);
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced (2, 0);
        name.setBounds (r.removeFromTop (16));
        if (kind == 0) { text.setBounds (r.removeFromBottom (14)); slider.setBounds (r.reduced (6, 0)); }
        else if (kind == 1) toggle.setBounds (r.withSizeKeepingCentre (juce::jmin (56, r.getWidth()), 26));
        else combo.setBounds (r.withSizeKeepingCentre (r.getWidth(), 24));
    }
    GenericPluginPanel& owner;
    juce::AudioProcessorParameter& p;
    int kind = 0;   // 0 knob, 1 on/off, 2 stepped
    juce::Label name, text;
    ScrollSafeSlider slider;
    juce::TextButton toggle;
    juce::ComboBox combo;
    float last = -1.0f;
    bool dragging = false, syncing = false;
};

GenericPluginPanel::GenericPluginPanel (juce::AudioPluginInstance& pl, EditCallback cb) : plugin (pl), onEdit (std::move (cb))
{
    for (auto* p : plugin.getParameters())
    {
        if (p == nullptr || p->isMetaParameter() || ! p->isAutomatable()) continue;
        if (p->getName (32).isEmpty()) continue;
        if (p == plugin.getBypassParameter()) continue;   // the rack's lamp does that
        params.push_back (p);
    }
    search.setTextToShowWhenEmpty ("Search " + juce::String ((int) params.size()) + " parameters...", palette::textDim);
    search.setFont (uiFont (12.0f));
    search.onTextChange = [this] { rebuild(); };
    addAndMakeVisible (search);
    view.setViewedComponent (&grid, false);
    view.setScrollBarsShown (true, false);
    view.setScrollBarThickness (8);
    addAndMakeVisible (view);
    rebuild();
    startTimerHz (10);
}

GenericPluginPanel::~GenericPluginPanel()
{
    stopTimer();
    if (editing) endEdit();
    view.setViewedComponent (nullptr, false);
}

void GenericPluginPanel::beginEdit()
{
    if (editing) return;
    editing = true;
    editBefore.reset();
    plugin.getStateInformation (editBefore);
}

void GenericPluginPanel::endEdit()
{
    if (! editing) return;
    editing = false;
    juce::MemoryBlock after;
    plugin.getStateInformation (after);
    if (onEdit && after != editBefore) onEdit (editBefore, after);
}

void GenericPluginPanel::rebuild()
{
    cells.clear();
    const auto q = search.getText().trim().toLowerCase();
    int shown = 0, matching = 0;
    for (auto* p : params)
    {
        if (q.isNotEmpty() && ! p->getName (64).toLowerCase().contains (q)) continue;
        ++matching;
        if (shown >= maxShown) continue;
        auto c = std::make_unique<Cell> (*this, *p);
        grid.addAndMakeVisible (*c);
        cells.push_back (std::move (c));
        ++shown;
    }
    note = params.empty() ? "This plugin does not expose parameters to the host. Use the window button (right side of its row) to open it."
         : matching == 0 ? "No parameter matches."
         : matching > shown ? "Showing the first " + juce::String (shown) + " of " + juce::String (matching) + ": search to narrow it down." : juce::String();
    layoutCells();
    repaint();
}

void GenericPluginPanel::layoutCells()
{
    const int w = juce::jmax (cellW, view.getWidth() - view.getScrollBarThickness() - 2);
    const int perRow = juce::jmax (1, w / cellW);
    const int cw = w / perRow;
    int i = 0;
    for (auto& c : cells) { c->setBounds ((i % perRow) * cw, (i / perRow) * cellH, cw, cellH); ++i; }
    grid.setSize (w, juce::jmax (1, (i + perRow - 1) / perRow) * cellH);
}

void GenericPluginPanel::resized()
{
    auto r = getLocalBounds().reduced (4);
    search.setBounds (r.removeFromTop (22));
    r.removeFromTop (4);
    if (note.isNotEmpty() && cells.empty()) { view.setBounds (r.withHeight (0)); }
    else view.setBounds (note.isNotEmpty() ? r.withTrimmedBottom (16) : r);
    layoutCells();
}

void GenericPluginPanel::paint (juce::Graphics& g)
{
    g.fillAll (palette::well);
    if (note.isNotEmpty())
    {
        g.setColour (palette::textDim);
        g.setFont (uiFont (10.5f));
        const auto area = cells.empty() ? getLocalBounds().reduced (10).withTrimmedTop (34) : getLocalBounds().reduced (4).removeFromBottom (14);
        g.drawFittedText (note, area, cells.empty() ? juce::Justification::topLeft : juce::Justification::centredLeft, 3);
    }
}

void GenericPluginPanel::timerCallback()
{
    for (auto& c : cells) c->sync (false);   // the plugin or automation may have moved them
}
} // namespace ff
