#include "GenericPluginPanel.h"
#include "../StudioLookAndFeel.h"
#include "engine/fx/ScrollSafeSlider.h"

namespace ff
{
GenericPanelStyle& GenericPanelStyle::live() { static GenericPanelStyle s; return s; }

const std::vector<GenericPanelStyle::Preset>& GenericPanelStyle::presets()
{
    static const std::vector<Preset> p {
        { "Graphite",          0xff2b2d31, 0xff3a3a3a, 0xffe6e8ec, 0xffb8bcc4 },
        { "Console blue",      0xff22303f, 0xff2f3b47, 0xff7fc4ff, 0xffa9bdd1 },
        { "Warm walnut",       0xff2f2a24, 0xff3b342b, 0xfff0b35a, 0xffcdbfae },
        { "Rack green",        0xff1f2d28, 0xff2c3b35, 0xff6fe0a8, 0xffa7c4b8 },
        { "Vintage cream",     0xffe4dcc4, 0xff2a2823, 0xfff4efe0, 0xff4a4332 },
        { "Midnight + accent", 0xff25262a, 0xff303136, 0xff3d8bff, 0xffb8bcc4 },
    };
    return p;
}

void GenericPanelStyle::apply (const Preset& p)
{
    plate = juce::Colour (p.plate); knob = juce::Colour (p.knob); ink = juce::Colour (p.ink); text = juce::Colour (p.text);
    ++version();
}

void GenericPanelStyle::load (juce::PropertiesFile& f)
{
    const auto get = [&] (const char* key, juce::Colour def) { return juce::Colour::fromString (f.getValue (key, def.toString())); };
    plate = get ("genericPlate", plate); knob = get ("genericKnob", knob); ink = get ("genericInk", ink); text = get ("genericText", text);
    texture = juce::jlimit (0, 2, f.getIntValue ("genericTexture", texture));
    ++version();
}

void GenericPanelStyle::save (juce::PropertiesFile& f) const
{
    f.setValue ("genericPlate", plate.toString()); f.setValue ("genericKnob", knob.toString());
    f.setValue ("genericInk", ink.toString()); f.setValue ("genericText", text.toString());
    f.setValue ("genericTexture", texture);
}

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

/** The knobs: a lit cap on a bevelled body with a scale, the indicator and a value ring, in the style's colours (like the built-ins). */
struct GenericPluginPanel::KnobLook final : juce::LookAndFeel_V4
{
    void drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float start, float end, juce::Slider&) override
    {
        const auto& st = GenericPanelStyle::live();
        const auto b = juce::Rectangle<float> ((float) x, (float) y, (float) w, (float) h).reduced (2.0f);
        const float r = juce::jmin (b.getWidth(), b.getHeight()) * 0.5f;
        const auto c = b.getCentre();
        const auto pt = [&] (float a, float rad) { return juce::Point<float> (c.x + std::sin (a) * rad, c.y - std::cos (a) * rad); };
        for (int i = 0; i <= 10; ++i)   // scale
        {
            const float a = start + (float) i / 10.0f * (end - start);
            g.setColour (st.text.withAlpha (i % 5 == 0 ? 0.6f : 0.3f));
            g.drawLine (juce::Line<float> (pt (a, r * 0.84f), pt (a, r * (i % 5 == 0 ? 1.0f : 0.94f))), i % 5 == 0 ? 1.4f : 1.0f);
        }
        const float kr = r * 0.68f;
        g.setColour (juce::Colours::black.withAlpha (0.55f));   // drop shadow
        g.fillEllipse (c.x - kr, c.y - kr + 2.0f, kr * 2.0f, kr * 2.0f);
        g.setGradientFill (juce::ColourGradient (st.knob.brighter (0.9f), c.x - kr * 0.5f, c.y - kr * 0.7f, st.knob.darker (0.8f), c.x + kr * 0.6f, c.y + kr, true));
        g.fillEllipse (c.x - kr, c.y - kr, kr * 2.0f, kr * 2.0f);
        const float tr = kr * 0.82f;
        g.setGradientFill (juce::ColourGradient (st.knob.brighter (0.35f), c.x, c.y - tr, st.knob.darker (0.5f), c.x, c.y + tr, false));
        g.fillEllipse (c.x - tr, c.y - tr, tr * 2.0f, tr * 2.0f);
        g.setColour (juce::Colours::black);
        g.drawEllipse (c.x - kr, c.y - kr, kr * 2.0f, kr * 2.0f, 1.0f);
        const float ang = start + pos * (end - start);
        g.setColour (st.ink);
        g.drawLine (juce::Line<float> (pt (ang, tr * 0.25f), pt (ang, tr * 0.95f)), 2.4f);
        juce::Path arc;   // value ring
        arc.addCentredArc (c.x, c.y, r * 0.8f, r * 0.8f, 0.0f, start, ang, true);
        g.setColour (st.ink.withAlpha (0.8f));
        g.strokePath (arc, juce::PathStrokeType (1.6f));
    }
};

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
            slider.setLookAndFeel (owner.knobLook.get());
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
    ~Cell() override { slider.setLookAndFeel (nullptr); }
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
    knobLook = std::make_unique<KnobLook>();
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
    applyStyle();
    startTimerHz (10);
}

GenericPluginPanel::~GenericPluginPanel()
{
    stopTimer();
    if (editing) endEdit();
    cells.clear();   // their knobs use knobLook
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
    applyStyle();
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
    const auto& st = GenericPanelStyle::live();
    const auto r = getLocalBounds().toFloat();
    if (st.texture == 2) g.setColour (st.plate);
    else g.setGradientFill (juce::ColourGradient (st.plate.brighter (0.12f), 0.0f, 0.0f, st.plate.darker (0.35f), 0.0f, r.getBottom(), false));
    g.fillRoundedRectangle (r, 3.0f);
    if (st.texture == 0)   // brushed metal, like the built-ins
    {
        g.setColour (juce::Colours::white.withAlpha (0.035f));
        for (float y = 1.0f; y < r.getBottom(); y += 3.0f) g.drawHorizontalLine ((int) y, 0.0f, r.getRight());
    }
    else if (st.texture == 1)   // fine grain: a fixed pseudo-random speckle
    {
        juce::uint32 seed = 12345u;
        for (int y = 0; y < getHeight(); y += 2)
            for (int x = 0; x < getWidth(); x += 2)
            {
                seed = seed * 1664525u + 1013904223u;
                const float v = (float) ((seed >> 16) & 0xff) / 255.0f;
                g.setColour ((v > 0.5f ? juce::Colours::white : juce::Colours::black).withAlpha (0.045f * std::abs (v - 0.5f) * 4.0f));
                g.fillRect (x, y, 2, 2);
            }
    }
    g.setColour (juce::Colours::white.withAlpha (0.22f));   // bevel
    g.drawRoundedRectangle (r.reduced (0.5f), 3.0f, 1.0f);
    g.setColour (juce::Colours::black.withAlpha (0.8f));
    g.drawLine (1.0f, r.getBottom() - 0.5f, r.getRight() - 1.0f, r.getBottom() - 0.5f, 1.0f);
}

void GenericPluginPanel::paintOverChildren (juce::Graphics& g)
{
    if (note.isEmpty()) return;
    g.setColour (GenericPanelStyle::live().text.withAlpha (0.8f));
    g.setFont (uiFont (10.5f));
    const auto area = cells.empty() ? getLocalBounds().reduced (10).withTrimmedTop (34) : getLocalBounds().reduced (6).removeFromBottom (14);
    g.drawFittedText (note, area, cells.empty() ? juce::Justification::topLeft : juce::Justification::centredLeft, 3);
}

void GenericPluginPanel::applyStyle()
{
    const auto& st = GenericPanelStyle::live();
    styleSeen = GenericPanelStyle::version();
    const bool light = st.plate.getPerceivedBrightness() > 0.5f;   // a pale plate keeps its fields pale, with darker text
    const auto dark = light ? st.plate.darker (0.15f) : st.plate.darker (0.6f);
    const auto strongText = light ? st.text.darker (0.4f) : st.text.brighter (0.2f);
    search.setColour (juce::TextEditor::backgroundColourId, dark);
    search.setColour (juce::TextEditor::textColourId, strongText);
    search.setColour (juce::TextEditor::outlineColourId, st.plate.brighter (0.2f));
    search.setColour (juce::TextEditor::focusedOutlineColourId, st.ink);
    search.setColour (juce::CaretComponent::caretColourId, st.ink);
    search.applyColourToAllText (strongText, true);
    search.setTextToShowWhenEmpty ("Search " + juce::String ((int) params.size()) + " parameters...", st.text.withAlpha (0.6f));
    view.getVerticalScrollBar().setColour (juce::ScrollBar::thumbColourId, st.text.withAlpha (0.6f));
    for (auto& c : cells)
    {
        c->name.setColour (juce::Label::textColourId, st.text);
        c->text.setColour (juce::Label::textColourId, strongText);
        c->toggle.setColour (juce::TextButton::buttonColourId, dark);
        c->toggle.setColour (juce::TextButton::buttonOnColourId, st.ink);
        c->toggle.setColour (juce::TextButton::textColourOffId, st.text);
        c->toggle.setColour (juce::TextButton::textColourOnId, st.plate.darker (0.8f));
        c->combo.setColour (juce::ComboBox::backgroundColourId, dark);
        c->combo.setColour (juce::ComboBox::textColourId, strongText);
        c->combo.setColour (juce::ComboBox::outlineColourId, st.plate.brighter (0.2f));
        c->combo.setColour (juce::ComboBox::arrowColourId, st.text);
        c->repaint();
    }
    repaint();
}

void GenericPluginPanel::timerCallback()
{
    if (styleSeen != GenericPanelStyle::version()) applyStyle();   // changed in Settings
    for (auto& c : cells) c->sync (false);   // the plugin or automation may have moved them
}
} // namespace ff
