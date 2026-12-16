#include "MixerPage.h"
#include "GenericPluginPanel.h"
#include "core/Automation.h"
#include "core/Timeline.h"
#include "core/ProjectFile.h"
#include "core/MidiClip.h"

namespace ff
{
using namespace timeline;

static void setupFader (juce::Slider& f)
{
    f.setSliderStyle (juce::Slider::LinearVertical);
    f.setSliderSnapsToMousePosition (false);   // a click beside the fader must not move it; grab the handle
    f.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 70, 20);
    f.setRange (-60.0, 6.0, 0.1);
    f.setSkewFactorFromMidPoint (-12.0);
    f.setDoubleClickReturnValue (true, 0.0);
    f.textFromValueFunction = [] (double v) { return v <= -59.95 ? juce::String ("-inf dB") : juce::String (v, 1) + " dB"; };
    f.valueFromTextFunction = [] (const juce::String& t) { return t.retainCharacters ("-0123456789.").getDoubleValue(); };
}

// ------------------------------------------------------------------ strip

namespace
{
/** The channel window's level bar. The strips and the arrange view each take the meter's peak (which resets it), so a third
    reader of that would see almost nothing; this one reads the latest block's peak, which nobody takes. */
class LevelBar final : public juce::Component
{
public:
    explicit LevelBar (LevelMeter& m) : meter (m) {}
    void tick()
    {
        const float db = gainToDb (meter.blockPeak.load (std::memory_order_relaxed));
        meterStep (db, level);
        if (db >= hold) { hold = db; holdTicks = 45; }
        else if (--holdTicks <= 0) hold = juce::jmax (-60.0f, hold - 0.5f);
        repaint();
    }
    void paint (juce::Graphics& g) override { drawLevelMeter (g, getLocalBounds(), level, hold, false, false); }
private:
    LevelMeter& meter;
    float level = -120.0f, hold = -60.0f;
    int holdTicks = 0;
};

/** The FX button's channel settings window (like Cubase's): fader, pan, drive, polarity, mute / solo, the inserts, the sends with their
    levels, and the output of one track. It follows the project, so it can stay open while you mix. */
class ChannelPanel final : public juce::Component, private juce::Timer
{
public:
    ChannelPanel (SessionController& s, ProjectDocument& d, juce::ValueTree t, LevelMeter& lm) : session (s), doc (d), track (t), meterView (lm)
    {
        addAndMakeVisible (meterView);
        addPluginButton.onClick = [this] { session.showAddInsertMenu (track, &addPluginButton); };
        addAndMakeVisible (addPluginButton);
        setupSlider (volume, -60.0, 6.0, 0.1, " dB", 0.0);
        setupSlider (pan, -1.0, 1.0, 0.01, "", 0.0);
        setupSlider (drive, 0.0, 1.0, 0.01, "", 0.0);
        pan.setTextBoxStyle (juce::Slider::TextBoxRight, false, 52, 20);
        volume.onDragStart = [this] { doc.undo().beginNewTransaction ("Track volume"); dragging = true; session.setMixDragging (true); };
        volume.onValueChange = [this] { if (! updating) { track.setProperty (ids::gainDb, volume.getValue(), &doc.undo()); session.pushLiveMix (track); } };
        volume.onDragEnd = [this] { dragging = false; session.setMixDragging (false); };
        pan.onDragStart = [this] { doc.undo().beginNewTransaction ("Track pan"); dragging = true; session.setMixDragging (true); };
        pan.onValueChange = [this] { if (! updating) { track.setProperty (ids::pan, pan.getValue(), &doc.undo()); session.pushLiveMix (track); } };
        pan.onDragEnd = [this] { dragging = false; session.setMixDragging (false); };
        drive.onDragStart = [this] { doc.undo().beginNewTransaction ("Track drive"); dragging = true; session.setDriveDragging (true); };
        drive.onValueChange = [this] { if (! updating) { track.setProperty (ids::drive, drive.getValue(), &doc.undo()); } };
        drive.onDragEnd = [this] { dragging = false; session.setDriveDragging (false); };
        for (auto* c : { &volume, &pan, &drive }) addAndMakeVisible (*c);
        for (auto* b : { &phase, &mute, &solo }) { b->setClickingTogglesState (false); addAndMakeVisible (*b); }
        phase.onClick = [this] { doc.undo().beginNewTransaction ("Phase"); track.setProperty (ids::phase, ! (bool) track[ids::phase], &doc.undo()); };
        mute.onClick = [this] { session.setOnTracks (track, ids::mute, ! (bool) track[ids::mute], true, "Mute"); };
        solo.onClick = [this] { session.setOnTracks (track, ids::solo, ! (bool) track[ids::solo], true, "Solo"); };
        addButton.onClick = [this] { session.showRoutingMenu (track, &addButton); };
        outputButton.onClick = [this] { session.showRoutingMenu (track, &outputButton); };
        addAndMakeVisible (addButton);
        addAndMakeVisible (outputButton);
        setSize (380, 400);
        refresh (true);
        startTimerHz (30);
    }
    ~ChannelPanel() override { if (dragging) { session.setMixDragging (false); session.setSendDragging (false); session.setDriveDragging (false); } }
    void paint (juce::Graphics& g) override
    {
        g.fillAll (palette::bg);
        g.setColour (palette::text);
        g.setFont (uiFont (14.0f, true));
        g.drawText (track[ids::name].toString(), 12, 6, getWidth() - 24, 22, juce::Justification::centredLeft, true);
        g.setFont (uiFont (10.5f, true));
        for (auto& sec : sectionLabels)
        {
            g.setColour (palette::textDim);
            g.drawText (sec.text, 12, sec.y, getWidth() - 24, 16, juce::Justification::centredLeft);
            g.setColour (palette::outline);
            g.drawHorizontalLine (sec.y + 16, 12.0f, (float) getWidth() - 12.0f);
        }
        g.setFont (uiFont (11.5f));
        g.setColour (palette::text);
        for (auto& l : rowLabels) g.drawText (l.text, 12, l.y, 52, 24, juce::Justification::centredLeft);
        if (nSends == 0) { g.setColour (palette::textDim); g.drawText ("No sends yet.", 12, noSendsY, 200, 22, juce::Justification::centredLeft); }
        if (nInserts == 0) { g.setColour (palette::textDim); g.drawText ("No plugins.", 12, noInsertsY, 200, 22, juce::Justification::centredLeft); }
    }
    void resized() override { layout(); }
private:
    struct Text { juce::String text; int y; };
    static void setupSlider (juce::Slider& sl, double lo, double hi, double step, const juce::String& suffix, double reset)
    {
        sl.setSliderStyle (juce::Slider::LinearHorizontal);
        sl.setTextBoxStyle (juce::Slider::TextBoxRight, false, 60, 20);
        sl.setRange (lo, hi, step);
        sl.setDoubleClickReturnValue (true, reset);
        sl.setTextValueSuffix (suffix);
    }
    /** One insert (lamp + name; click opens the plugin) and one send (name, level, pre-fader, remove). */
    struct InsertRow : juce::Component
    {
        InsertRow (ChannelPanel& o, int slot) : owner (o), index (slot)
        {
            open.setButtonText (rig::insertNode (owner.track, slot)[rig::ids::name].toString());
            open.onClick = [this] { owner.session.openInsert (owner.track, index); };
            lamp.onClick = [this] { owner.session.toggleInsertBypass (owner.track, index); update(); };
            lamp.setColour (juce::TextButton::buttonOnColourId, palette::good);
            lamp.setTooltip ("Plugin on / off");
            remove.setTooltip ("Remove this plugin");
            remove.onClick = [this] {
                auto t = owner.track; const int i = index;
                juce::MessageManager::callAsync ([panel = juce::Component::SafePointer<ChannelPanel> (&owner), t, i]() mutable {
                    if (panel == nullptr) return;
                    panel->doc.undo().beginNewTransaction ("Remove plugin");
                    rig::removeInsert (t, i, &panel->doc.undo());
                    panel->refresh (true);
                });
            };
            update();
            addAndMakeVisible (open);
            addAndMakeVisible (lamp);
            addAndMakeVisible (remove);
        }
        void update() { lamp.setToggleState (! (bool) rig::insertNode (owner.track, index)[rig::ids::bypass], juce::dontSendNotification); }
        void resized() override
        {
            auto r = getLocalBounds();
            remove.setBounds (r.removeFromRight (26).reduced (1));
            lamp.setBounds (r.removeFromRight (40).reduced (1));
            open.setBounds (r.reduced (1));
        }
        ChannelPanel& owner;
        int index;
        juce::TextButton open, lamp { "on" }, remove { "x" };
    };
    struct SendRow : juce::Component
    {
        SendRow (ChannelPanel& o, juce::ValueTree s) : owner (o), send (s)
        {
            setupSlider (level, -60.0, 6.0, 0.1, " dB", -6.0);
            level.setValue ((double) send[ids::level], juce::dontSendNotification);
            level.onDragStart = [this] { owner.doc.undo().beginNewTransaction ("Send level"); owner.dragging = true; owner.session.setSendDragging (true); };
            level.onValueChange = [this] {
                send.setProperty (ids::level, level.getValue(), &owner.doc.undo());
                owner.session.pushLiveSend (owner.track, send, level.getValue());
            };
            level.onDragEnd = [this] { owner.dragging = false; owner.session.setSendDragging (false); };
            addAndMakeVisible (level);
            pre.setClickingTogglesState (true);
            pre.setToggleState ((bool) send[ids::pre], juce::dontSendNotification);
            pre.setTooltip ("P = pre-fader: the send level ignores this track's fader (lit = pre-fader, off = post-fader)");
            pre.onClick = [this] { owner.doc.undo().beginNewTransaction ("Send pre/post"); send.setProperty (ids::pre, pre.getToggleState(), &owner.doc.undo()); };
            addAndMakeVisible (pre);
            remove.setTooltip ("Remove this send");
            remove.onClick = [this] {
                auto* panel = &owner;
                auto t = owner.track; auto sd = send;
                owner.doc.undo().beginNewTransaction ("Remove send");
                juce::MessageManager::callAsync ([panel = juce::Component::SafePointer<ChannelPanel> (panel), t, sd]() mutable { auto tr = t; tr.removeChild (sd, &panel->doc.undo()); panel->rebuild(); });
            };
            addAndMakeVisible (remove);
            const auto id = send[ids::target].toString();
            const auto dest = findTrack (owner.doc.tracks(), id);
            name = timeline::isHardwareRoute (id) ? owner.session.routeName (id) : dest.isValid() ? dest[ids::name].toString() : juce::String ("?");
        }
        void paint (juce::Graphics& g) override
        {
            g.setColour (palette::text);
            g.setFont (uiFont (11.5f, true));
            g.drawText (name, 0, 0, 78, getHeight(), juce::Justification::centredLeft, true);
        }
        void resized() override
        {
            auto r = getLocalBounds();
            r.removeFromLeft (80);
            remove.setBounds (r.removeFromRight (22).reduced (1));
            pre.setBounds (r.removeFromRight (26).reduced (1));
            level.setBounds (r);
        }
        ChannelPanel& owner;
        juce::ValueTree send;
        juce::String name;
        juce::Slider level;
        juce::TextButton pre { "P" }, remove { "x" };
    };
    void refresh (bool force)
    {
        if (dragging) return;
        const juce::ScopedValueSetter<bool> u (updating, true);
        volume.setValue (juce::jmax (-60.0, (double) track[ids::gainDb]), juce::dontSendNotification);
        pan.setValue ((double) track[ids::pan], juce::dontSendNotification);
        drive.setValue ((double) track[ids::drive], juce::dontSendNotification);
        phase.setToggleState ((bool) track[ids::phase], juce::dontSendNotification);
        mute.setToggleState ((bool) track[ids::mute], juce::dontSendNotification);
        solo.setToggleState ((bool) track[ids::solo], juce::dontSendNotification);
        outputButton.setButtonText ("Output:  " + session.outputName (track));
        int ni = rig::numInserts (track), ns = 0;
        for (auto c : track) ns += c.hasType (ids::SEND) ? 1 : 0;
        if (force || ni != nInserts || ns != nSends) rebuild();
        else for (auto* r : inserts) r->update();
    }
    void timerCallback() override
    {
        meterView.tick();
        if (++frame % 6 != 0) return;
        if (! track.getParent().isValid())   // the track was deleted or the project closed: the window goes too
        {
            stopTimer();
            if (auto* w = findParentComponentOfClass<juce::DocumentWindow>())
                juce::MessageManager::callAsync ([sp = juce::Component::SafePointer<juce::DocumentWindow> (w)] { delete sp.getComponent(); });
            return;
        }
        refresh (false);
    }
    void rebuild()
    {
        inserts.clear();
        sends.clear();
        nInserts = rig::numInserts (track);
        for (int i = 0; i < nInserts; ++i) addAndMakeVisible (inserts.add (new InsertRow (*this, i)));
        nSends = 0;
        for (auto c : track)
            if (c.hasType (ids::SEND)) { addAndMakeVisible (sends.add (new SendRow (*this, c))); ++nSends; }
        layout();
        repaint();
    }
    void layout()
    {
        sectionLabels.clear();
        rowLabels.clear();
        int y = 34;
        auto section = [&] (const juce::String& t) { sectionLabels.push_back ({ t, y }); y += 22; };
        auto row = [&] (juce::Component& c, const juce::String& label) { rowLabels.push_back ({ label, y }); c.setBounds (64, y, getWidth() - 76, 24); y += 28; };
        section ("CHANNEL");
        row (volume, "Volume");
        row (pan, "Pan");
        row (drive, "Drive");
        row (meterView, "Level");
        meterView.setBounds (meterView.getBounds().withSizeKeepingCentre (meterView.getWidth(), 12));
        {
            auto r = juce::Rectangle<int> (12, y, getWidth() - 24, 24);
            const int w = r.getWidth() / 3;
            phase.setBounds (r.removeFromLeft (w).reduced (2, 0));
            mute.setBounds (r.removeFromLeft (w).reduced (2, 0));
            solo.setBounds (r.reduced (2, 0));
            y += 32;
        }
        section ("INSERTS");
        noInsertsY = y;
        if (nInserts == 0) y += 26;
        for (auto* r : inserts) { r->setBounds (12, y, getWidth() - 24, 24); y += 26; }
        addPluginButton.setBounds (12, y + 2, 170, 24);
        y += 36;
        section ("SENDS");
        noSendsY = y;
        if (nSends == 0) y += 26;
        for (auto* r : sends) { r->setBounds (12, y, getWidth() - 24, 28); y += 28; }
        addButton.setBounds (12, y + 2, 170, 24);
        y += 36;
        section ("OUTPUT");
        outputButton.setBounds (12, y, getWidth() - 24, 24);
        y += 34;
        if (getHeight() != y) setSize (getWidth(), y);
    }
    SessionController& session;
    ProjectDocument& doc;
    juce::ValueTree track;
    juce::Slider volume, pan, drive;
    juce::TextButton phase { juce::String (juce::CharPointer_UTF8 ("\xc3\x98 Phase")) }, mute { "Mute" }, solo { "Solo" };
    juce::TextButton addButton { "Add send..." }, outputButton;
    juce::OwnedArray<InsertRow> inserts;
    juce::OwnedArray<SendRow> sends;
    std::vector<Text> sectionLabels, rowLabels;
    juce::TooltipWindow tooltips { this, 400 };   // hovering the P, x and on buttons explains them
    LevelBar meterView;
    juce::TextButton addPluginButton { "+ Plugin" };
    int frame = 0;
    int nInserts = -1, nSends = -1, noSendsY = 0, noInsertsY = 0;
    bool dragging = false, updating = false;
};

/** The floating window around a ChannelPanel: one per track, brought to the front if it is already open. */
class ChannelWindow final : public juce::DocumentWindow
{
public:
    static void show (SessionController& s, ProjectDocument& d, juce::ValueTree t, LevelMeter& lm)
    {
        static std::map<juce::String, juce::Component::SafePointer<ChannelWindow>> open;
        auto& slot = open[t[ids::id].toString()];
        if (slot != nullptr) { slot->toFront (true); return; }
        slot = new ChannelWindow (s, d, t, lm);
    }
private:
    ChannelWindow (SessionController& s, ProjectDocument& d, juce::ValueTree t, LevelMeter& lm)
        : juce::DocumentWindow ("Channel settings  -  " + t[ids::name].toString(), palette::panel, juce::DocumentWindow::closeButton)
    {
        setUsingNativeTitleBar (true);
        setContentOwned (new ChannelPanel (s, d, t, lm), true);
        setResizable (false, false);
        setAlwaysOnTop (true);
        centreAroundComponent (nullptr, getWidth(), getHeight());
        setVisible (true);
    }
    void closeButtonPressed() override { delete this; }
};
}

ChannelStrip::ChannelStrip (ProjectDocument& d, EngineHost& h, SessionController& sc, juce::ValueTree t, int s)
    : doc (d), host (h), session (sc), track (t), slot (s)
{
    setupFader (fader);
    fader.onDragStart = [this] { doc.undo().beginNewTransaction ("Track volume"); faderPrev = fader.getValue(); session.setMixDragging (true); };
    fader.onValueChange = [this] {
        if (updating) return;
        const double now = fader.getValue(), delta = now - faderPrev;
        faderPrev = now;
        session.moveTrackVolume (track, now, delta);   // grouped / multi-selection; shifts volume automation
        for (auto other : session.linkedTracks (track)) session.pushLiveMix (other);
    };
    fader.onDragEnd = [this] { session.setMixDragging (false); };
    fader.setTooltip ("Volume. With volume automation the fader follows it, and moving the fader raises or lowers the whole automation.");
    addAndMakeVisible (fader);

    pan.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    pan.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    pan.setRange (-1.0, 1.0, 0.01);
    pan.getProperties().set ("pan", true);
    pan.textFromValueFunction = [] (double v) { return std::abs (v) < 0.005 ? juce::String ("C") : juce::String (juce::roundToInt (std::abs (v) * 100)) + (v < 0 ? " L" : " R"); };
    pan.setDoubleClickReturnValue (true, 0.0);
    pan.setPopupDisplayEnabled (true, true, nullptr);
    pan.onDragStart = [this] { doc.undo().beginNewTransaction ("Track pan"); session.setMixDragging (true); };
    pan.onValueChange = [this] {
        if (updating) return;
        const double delta = pan.getValue() - (double) track[ids::pan];
        doc.set (track, ids::pan, pan.getValue());
        for (auto other : session.linkedTracks (track))
            if (other != track)
                doc.set (other, ids::pan, juce::jlimit (-1.0, 1.0, (double) other[ids::pan] + delta));
        for (auto other : session.linkedTracks (track)) session.pushLiveMix (other);
    };
    pan.onDragEnd = [this] { session.setMixDragging (false); };
    addAndMakeVisible (pan);

    drive.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    drive.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    drive.setRange (0.0, 1.0, 0.01);
    drive.textFromValueFunction = [] (double v) { return juce::String (juce::roundToInt (v * 100)) + " %"; };
    drive.setDoubleClickReturnValue (true, 0.0);
    drive.setPopupDisplayEnabled (true, true, nullptr);
    drive.setTooltip ("Drive: tape-style saturation on this strip (after its plugins, before its sends and fader). The meter above shows how hard it is working.");
    drive.onDragStart = [this] { doc.undo().beginNewTransaction ("Track drive"); session.setDriveDragging (true); };
    drive.onDragEnd = [this] { session.setDriveDragging (false); };
    drive.onValueChange = [this] {
        if (updating) return;
        host.engine.driveLive[(size_t) juce::jlimit (0, maxTracks - 1, slot)].store ((float) drive.getValue() + 1.0f, std::memory_order_relaxed);
        doc.set (track, ids::drive, drive.getValue());
    };
    drive.addMouseListener (this, false);   // right-click: the oversampling menu
    addChildComponent (drive);
    vuMode.setTooltip ("What the dial shows: DRV = how hard the Drive is working, TRK = the level of the whole track");
    vuMode.onClick = [this] { track.setProperty (ids::vuTrack, ! (bool) track[ids::vuTrack], nullptr); vuMode.setButtonText ((bool) track[ids::vuTrack] ? "TRK" : "DRV"); repaint(); };
    addChildComponent (vuMode);

    auto setup = [this] (juce::TextButton& b, juce::Colour c, const juce::Identifier& id) {
        b.setColour (juce::TextButton::buttonOnColourId, c);
        b.setWantsKeyboardFocus (false);
        b.onClick = [this, &id] { session.setOnTracks (track, id, ! (bool) track[id], false); };
        addAndMakeVisible (b);
    };
    setup (mute, palette::accent, ids::mute);
    setup (solo, palette::warn, ids::solo);
    setup (arm, palette::bad, ids::armed);
    mon.onClick = [this] { session.setOnTracks (track, ids::monitor, ! (bool) track[ids::monitor], false); };
    addAndMakeVisible (mon);

    ampButton.setColour (juce::TextButton::buttonOnColourId, palette::accent);
    ampButton.setWantsKeyboardFocus (false);
    ampButton.setTooltip ("Neural Amp Modeler amp on this track: click to add / open it");
    ampButton.onClick = [this] {
        if (! isInstrumentTrack (track)) { session.addTrackRig (track); return; }
        if (track.getChildWithName (midiclip::INSTRUMENT)[rig::ids::desc].toString().isEmpty())
            session.showInstrumentContextMenu (track, &ampButton);
        else session.openInstrument (track);
    };
    ampButton.onRightClick = [this] {
        if (isInstrumentTrack (track)) session.showInstrumentContextMenu (track, &ampButton);   // open / change / remove
    };
    addAndMakeVisible (ampButton);
    ampPower.setTooltip ("Switch the NAM amp on / off");
    ampPower.onClick = [this] {
        auto r = rig::find (track);
        if (! r.isValid()) return;
        doc.undo().beginNewTransaction ("NAM amp on / off");
        r.setProperty (rig::ids::bypass, ! (bool) r[rig::ids::bypass], &doc.undo());
    };
    addChildComponent (ampPower);

    nameLabel.setJustificationType (juce::Justification::centred);
    nameLabel.setFont (uiFont (12.5f, true));
    nameLabel.setColour (juce::Label::textColourId, palette::text);
    nameLabel.setInterceptsMouseClicks (false, false);   // clicks select the strip; double-click renames
    nameLabel.setTooltip ("Double-click to rename");
    nameLabel.onTextChange = [this] {
        const auto n = nameLabel.getText().trim();
        if (n.isEmpty() || n == track[ids::name].toString()) { refresh(); return; }
        doc.undo().beginNewTransaction ("Rename track");
        doc.set (track, ids::name, n);
    };
    addAndMakeVisible (nameLabel);
    presetButton.setWantsKeyboardFocus (false);
    presetButton.setTooltip ("Track presets: save this track's plugins, amp and mix settings, or load one");
    presetButton.onClick = [this] {
        juce::PopupMenu m;
        session.addTrackPresetItems (m, track, 1100);
        juce::Component::SafePointer<ChannelStrip> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&presetButton), [safe] (int r) {
            if (safe != nullptr && r != 0) safe->session.handleTrackPresetMenu (r, safe->track, 1100);
        });
    };
    addPluginButton.setWantsKeyboardFocus (false);
    addPluginButton.setTooltip ("Add a plugin to this track");
    addPluginButton.onClick = [this] { session.showAddInsertMenu (track, &addPluginButton); };
    addChildComponent (addPluginButton);
    addChildComponent (presetButton);   // the pop-up mixer's strips; the Mixer page has a + Preset row in its racks
    fxButton.setColour (juce::TextButton::buttonOnColourId, palette::good);   // green while the track has a send
    fxButton.setColour (juce::TextButton::textColourOnId, juce::Colours::white);
    fxButton.setWantsKeyboardFocus (false);
    fxButton.setTooltip ("Channel settings: volume, pan, phase, inserts, sends and output of this track");
    fxButton.onClick = [this] {
        ChannelWindow::show (session, doc, track, host.engine.trackMeters[(size_t) juce::jlimit (0, maxTracks - 1, slot)]);
    };
    addAndMakeVisible (fxButton);
    addAndMakeVisible (insertGrip);
    routeList.setTooltip ("Sends (drag a send up / down for its level, click for options) and where this track plays into "
                          "(click to route it to a bus, or add sends)");
    addAndMakeVisible (routeList);
    routeList.part = RouteList::Part::output;   // every strip: the output on its own, the sends in their own list
    sendList.part = RouteList::Part::sends;
    sendList.setTooltip ("Sends (drag up / down for the level, click for options)");
    sendView.setViewedComponent (&sendList, false);
    sendView.setScrollBarsShown (true, false);
    sendView.setScrollBarThickness (8);
    sendView.getVerticalScrollBar().setColour (juce::ScrollBar::thumbColourId, palette::textDim.withAlpha (0.85f));
    sendView.getVerticalScrollBar().setColour (juce::ScrollBar::trackColourId, palette::well);
    sendView.setInterceptsMouseClicks (false, true);
    addAndMakeVisible (sendView);
    insertView.setViewedComponent (&insertList, false);
    insertView.setInterceptsMouseClicks (false, true);   // the empty part of the view belongs to the strip
    insertView.setVisible (false);   // the rack above the strip shows the plugins
    insertView.setScrollBarsShown (true, false);
    insertView.setScrollBarThickness (8);
    insertView.getVerticalScrollBar().setLookAndFeel (&slimScrollbars);
    insertView.getVerticalScrollBar().setColour (juce::ScrollBar::thumbColourId, palette::textDim.withAlpha (0.85f));   // clearly visible against the plugin rows
    insertView.getVerticalScrollBar().setColour (juce::ScrollBar::trackColourId, palette::well);
    session.rigs().statusChanged.addChangeListener (this);
    track.addListener (this);
    addMouseListener (&selectOnTouch, true);
    addAndMakeVisible (modifierSelect);
    for (auto* b : { &mute, &solo, &arm, &presetButton, &addPluginButton, &fxButton }) b->addMouseListener (&dragForward, false);
    refresh();
}

ChannelStrip::~ChannelStrip()
{
    session.rigs().statusChanged.removeChangeListener (this);
    track.removeListener (this);
}

int InsertList::ampRows() const { return session.trackHasRig (track) ? 1 : 0; }

int InsertList::rowsWanted() const
{
    const int n = rig::numInserts (track);
    return ampRows() + n + (showAddRow && n < rig::maxInserts && session.plugins != nullptr ? 1 : 0);
}

void InsertList::paint (juce::Graphics& g)
{
    const int n = rig::numInserts (track), amp = ampRows();
    if (amp > 0)   // the NAM amp: always the first plugin
    {
        auto r = juce::Rectangle<int> (0, 0, getWidth(), rowHeight - 2).toFloat();
        const bool bypassed = session.ampBypassed (track);
        g.setColour (palette::accent.withAlpha (bypassed ? 0.08f : 0.25f));
        g.fillRoundedRectangle (r, 3.0f);
        auto lamp = r.removeFromRight (18.0f).withSizeKeepingCentre (10.0f, 10.0f);
        g.setColour (bypassed ? palette::well : palette::good);
        g.fillEllipse (lamp);
        g.setColour (bypassed ? palette::textDim : palette::good.brighter (0.3f));
        g.drawEllipse (lamp, 1.0f);
        g.setColour (bypassed ? palette::textDim : palette::text);
        g.setFont (uiFont (11.0f, ! bypassed));
        g.drawText ("NAM Amp", r.reduced (5.0f, 0.0f), juce::Justification::centredLeft, true);
    }
    for (int row = amp; row < rowsWanted(); ++row)
    {
        const int i = row - amp;
        auto r = juce::Rectangle<int> (0, row * rowHeight, getWidth(), rowHeight - 2).toFloat();
        if (i < n)
        {
            const auto node = rig::insertNode (track, i);
            const auto st = session.rigs().insertStatus (track, i);
            const bool bypassed = (bool) node[rig::ids::bypass];
            g.setColour (st.error.isNotEmpty() ? palette::bad.withAlpha (0.25f) : palette::info.withAlpha (bypassed ? 0.08f : 0.22f));
            g.fillRoundedRectangle (r, 3.0f);
            // on / off button
            auto lamp = r.removeFromRight (18.0f).withSizeKeepingCentre (10.0f, 10.0f);
            g.setColour (bypassed ? palette::well : palette::good);
            g.fillEllipse (lamp);
            g.setColour (bypassed ? palette::textDim : palette::good.brighter (0.3f));
            g.drawEllipse (lamp, 1.0f);
            g.setColour (bypassed ? palette::textDim : palette::text);
            g.setFont (uiFont (11.0f, ! bypassed));
            g.drawText ((st.loading ? "... " : juce::String()) + node[rig::ids::name].toString(), r.reduced (5.0f, 0.0f), juce::Justification::centredLeft, true);
        }
        else
        {
            g.setColour (palette::outline);
            g.drawRoundedRectangle (r.reduced (0.5f), 3.0f, 1.0f);
            g.setColour (palette::textDim);
            g.setFont (uiFont (11.0f));
            g.drawText ("+ Plugin", r, juce::Justification::centred);
        }
    }
    if (dropRow >= 0)
    {
        g.setColour (palette::accent);
        g.fillRect (0, juce::jmax (0, (dropRow + amp) * rowHeight - 2), getWidth(), 2);
    }
}

// below the last row the list is empty space: clicks and drags there belong to the strip (select it, drag it with its neighbours)
static ChannelStrip* stripForBlankSpace (InsertList& l, const juce::MouseEvent& e, int rows, int rowHeight)
{
    return e.getMouseDownY() >= rows * rowHeight ? l.findParentComponentOfClass<ChannelStrip>() : nullptr;
}

void InsertList::mouseDown (const juce::MouseEvent& e)
{
    dragging = false;
    if (auto* s = stripForBlankSpace (*this, e, rowsWanted(), rowHeight)) s->mouseDown (e.getEventRelativeTo (s));
}

void InsertList::mouseDrag (const juce::MouseEvent& e)
{
    if (auto* s = stripForBlankSpace (*this, e, rowsWanted(), rowHeight)) { s->mouseDrag (e.getEventRelativeTo (s)); return; }
    const int row = e.getMouseDownY() / rowHeight - ampRows();
    const bool ampRow = row < 0 && ampRows() > 0 && e.getMouseDownY() >= 0;   // the NAM amp: drag it onto another track to copy it
    if (dragging || (row < 0 && ! ampRow) || row >= rig::numInserts (track) || e.getDistanceFromDragStart() < 5) return;
    if (auto* c = juce::DragAndDropContainer::findParentDragContainerFor (this))
    {
        dragging = true;
        const auto rowArea = juce::Rectangle<int> (0, (row + ampRows()) * rowHeight, getWidth(), rowHeight - 2);
        const juce::Point<int> offset (-e.getMouseDownX(), -(e.getMouseDownY() - rowArea.getY()));
        c->startDragging ((ampRow ? "ffamp|" + track[ids::id].toString() : "ffinsert|" + track[ids::id].toString() + "|" + juce::String (row)), this,
                          juce::ScaledImage (createComponentSnapshot (rowArea, true, 2.0f), 2.0), false, &offset);
    }
}

void InsertList::mouseUp (const juce::MouseEvent& e)
{
    if (auto* s = stripForBlankSpace (*this, e, rowsWanted(), rowHeight)) { s->mouseUp (e.getEventRelativeTo (s)); return; }
    if (dragging || ! e.mouseWasClicked()) return;
    const int amp = ampRows(), row = e.y / rowHeight - amp, n = rig::numInserts (track);
    if (row < 0)
    {
        if (e.mods.isPopupMenu()) session.showAmpMenu (track, this);
        else if (onBypassButton (e.x)) session.toggleAmpBypass (track);
        else if (session.onOpenRig) session.onOpenRig (track);
        return;
    }
    if (row < n)
    {
        if (e.mods.isPopupMenu()) session.showInsertMenu (track, row, this);
        else if (onBypassButton (e.x)) session.toggleInsertBypass (track, row);
        else session.openInsert (track, row);
    }
    else if (row + amp < rowsWanted()) session.showAddInsertMenu (track, this);
}

bool InsertList::isInterestedInDragSource (const SourceDetails& d)
{
    return d.description.toString().startsWith ("ffinsert|") || d.description.toString().startsWith ("ffamp|");
}

void InsertList::itemDropped (const SourceDetails& d)
{
    const auto parts = juce::StringArray::fromTokens (d.description.toString(), "|", "");
    if (parts[0] == "ffamp")
    {
        dropRow = -1;
        repaint();
        session.dropAmp (parts[1], track, juce::ModifierKeys::currentModifiers.isShiftDown());   // Shift: move instead of copy
        return;
    }
    const int to = dropRow < 0 ? rig::numInserts (track) : dropRow;
    dropRow = -1;
    repaint();
    if (parts.size() < 3) return;
    session.dropInsert (parts[1], parts[2].getIntValue(), track, to);
}

// ------------------------------------------------------------------ rack

RackView::RackView (SessionController& s, juce::ValueTree t) : session (s), track (t)
{
    for (int i = 0; i < rig::numInserts (track); ++i)   // the module that was open when the project was saved
        if ((int) rig::insertNode (track, i).getProperty (timeline::ids::rackOpen, 0) == 1) { expandedNode = rig::insertNode (track, i); break; }
    vp.setViewedComponent (&content, false);
    vp.setScrollBarsShown (true, false);
    vp.setScrollBarThickness (5);
    addAndMakeVisible (vp);
    addButton.setTooltip ("Add a plugin to this track");
    addButton.setWantsKeyboardFocus (false);
    addButton.onClick = [this] { session.showAddInsertMenu (track, &addButton); };
    presetButton.setTooltip ("Track presets: save this track's plugins, amp and mix settings, or load one");
    presetButton.setWantsKeyboardFocus (false);
    presetButton.onClick = [this] {
        juce::PopupMenu m;
        session.addTrackPresetItems (m, track, 1100);
        auto tr = track;
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&presetButton), [this, tr] (int r) { if (r != 0) session.handleTrackPresetMenu (r, tr, 1100); });
    };
    addAndMakeVisible (addButton);
    addAndMakeVisible (presetButton);
    for (int i = 0, n = rig::numInserts (track); i < n; ++i) knownInserts.push_back (rig::insertNode (track, i));
    knownReady = true;
    signature = makeSignature();
    track.addListener (this);
    session.rigs().statusChanged.addChangeListener (this);
}

RackView::~RackView() { cancelPendingUpdate(); track.removeListener (this); session.rigs().statusChanged.removeChangeListener (this); vp.setViewedComponent (nullptr, false); panel.reset(); }

bool RackView::isBuiltIn (int index) const
{
    return ff::fx::builtin::hasRackPanelForDescription (rig::insertNode (track, index)[rig::ids::desc].toString());
}

bool RackView::hasPanel (int index) const
{
    if (isBuiltIn (index)) return true;
    if (! genericPanels) return false;
    const auto p = session.rigs().insertPlugin (track, index);
    return p != nullptr && ! p->getParameters().isEmpty();
}

juce::String RackView::makeSignature() const
{
    juce::String sig (session.trackHasRig (track) ? "A" + juce::String (session.ampBypassed (track) ? 1 : 0) : "-");
    sig << "|" << vp.getHeight() << "|" << expanded << "|" << (session.plugins != nullptr ? 1 : 0) << (genericPanels ? "g" : "");
    for (int i = 0, n = rig::numInserts (track); i < n; ++i)
    {
        const auto node = rig::insertNode (track, i);
        const auto st = session.rigs().insertStatus (track, i);
        sig << "|" << node[rig::ids::name].toString() << ((bool) node[rig::ids::bypass] ? 1 : 0) << (st.loaded ? 1 : 0) << (st.loading ? 1 : 0)
            << (st.error.isNotEmpty() ? 1 : 0) << (isBuiltIn (i) ? 1 : 0) << (hasPanel (i) ? 1 : 0);
    }
    return sig;
}

void RackView::tick()
{
    {   // a built-in that appeared on this track (added, pasted, dropped here) expands
        const int n = rig::numInserts (track);
        std::vector<juce::ValueTree> now;
        juce::ValueTree fresh;
        for (int i = 0; i < n; ++i)
        {
            const auto node = rig::insertNode (track, i);
            now.push_back (node);
            if (std::find (knownInserts.begin(), knownInserts.end(), node) == knownInserts.end() && isBuiltIn (i)) fresh = node;
        }
        const bool first = ! knownReady;
        knownReady = true;
        knownInserts = std::move (now);
        if (fresh.isValid() && ! first) { expandedNode = fresh; signature = {}; }
    }
    const auto sig = makeSignature();
    const auto plugin = (expanded >= 0 && expanded < rig::numInserts (track)) ? session.rigs().insertPlugin (track, expanded) : nullptr;
    if (sig != signature || (expanded >= 0 && plugin != panelPlugin)) { signature = sig; rebuild(); }
    else if (panel != nullptr) { /* the panel's own components animate themselves */ }
    content.repaint();
}

void RackView::resized()
{
    auto r = getLocalBounds().reduced (2, 2);
    auto head = r.removeFromTop (headerH);
    addButton.setBounds (head.removeFromLeft (head.getWidth() / 2).reduced (1, 0));
    presetButton.setBounds (head.reduced (1, 0));
    vp.setBounds (r);
    rebuild();
}

void RackView::rebuild()
{
    const int n = rig::numInserts (track);
    expanded = -1;
    for (int i = 0; i < n && expandedNode.isValid(); ++i)
        if (rig::insertNode (track, i) == expandedNode) expanded = i;
    if (expanded < 0 || ! hasPanel (expanded)) { expanded = -1; expandedNode = {}; }
    if (expanded >= 0 && ! session.rigs().insertStatus (track, expanded).loaded) { /* keep: it opens once loaded */ }
    for (int i = 0; i < n; ++i)   // saved with the project, so it comes back open
        if (auto node = rig::insertNode (track, i); node.isValid() && (int) node.getProperty (timeline::ids::rackOpen, 0) != (i == expanded ? 1 : 0))
            session.projectDoc().setUiProperty (node, timeline::ids::rackOpen, i == expanded ? 1 : 0);
    // the panel for the expanded slot
    std::shared_ptr<juce::AudioPluginInstance> plugin = expanded >= 0 ? session.rigs().insertPlugin (track, expanded) : nullptr;
    if (plugin != panelPlugin || expanded < 0)
    {
        if (panel != nullptr) { content.removeChildComponent (panel.get()); panel.reset(); }
        panelPlugin = plugin;
        if (plugin != nullptr)
        {
            const auto weak = std::weak_ptr<juce::AudioPluginInstance> (plugin);
            panel = ff::fx::builtin::createRackPanel (*plugin, [this, weak] (const juce::MemoryBlock& before, const juce::MemoryBlock& after) {
                if (auto p = weak.lock()) session.recordPluginEdit (track, expanded, p, before, after);
            });
            if (panel == nullptr && genericPanels)
                panel = std::make_unique<ff::GenericPluginPanel> (*plugin, [this, weak] (const juce::MemoryBlock& before, const juce::MemoryBlock& after) {
                    if (auto p = weak.lock()) session.recordPluginEdit (track, expanded, p, before, after);
                });
            if (panel != nullptr) content.addAndMakeVisible (*panel);
        }
    }
    rows.clear();
    int y = 0;
    if (session.trackHasRig (track)) { rows.push_back ({ 0, -1, y }); y += slotH; }
    const int collapsed = (int) rows.size() + n;
    const int ph = juce::jmax (220, vp.getHeight() - collapsed * slotH - 4);   // the panel fills the rack
    int panelY = -1;
    for (int i = 0; i < n; ++i)
    {
        rows.push_back ({ 1, i, y });
        y += slotH;
        if (i == expanded && panel != nullptr) { panelY = y; y += ph + 4; }
    }
    const bool scrolls = y > vp.getHeight();
    const int w = vp.getWidth() - (scrolls ? vp.getScrollBarThickness() + 1 : 0);
    content.setSize (w, juce::jmax (y, vp.getHeight()));
    if (panel != nullptr && panelY >= 0)
    {
        panelArea = { 0, panelY, w, ph };
        panel->setBounds (panelArea.reduced (0, 1));
    }
    else panelArea = {};
    content.repaint();
}

void RackView::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (palette::well);
    g.fillRoundedRectangle (r, 4.0f);
    g.setColour (palette::outline);
    g.drawRoundedRectangle (r.reduced (0.5f), 4.0f, 1.0f);
}

const RackView::Row* RackView::rowAt (int y) const
{
    for (auto& r : rows) if (y >= r.y && y < r.y + slotH - 2) return &r;
    return nullptr;
}

void RackView::drawRowHeader (juce::Graphics& g, const Row& row, int w)
{
    auto r = juce::Rectangle<int> (0, row.y, w, slotH - 2).toFloat();
    if (row.kind == 2 || row.kind == 3)
    {
        g.setColour (palette::outline);
        g.drawRoundedRectangle (r.reduced (0.5f), 3.0f, 1.0f);
        g.setColour (palette::textDim);
        g.setFont (uiFont (11.0f));
        g.drawText (row.kind == 3 ? "+ Preset" : "+ Add plugin", r, juce::Justification::centred);
        return;
    }
    bool bypassed, builtIn = false, hasPanelRow = false, isOpen = false, failed = false, loading = false, loaded = true;
    juce::String name;
    if (row.kind == 0)
    {
        bypassed = session.ampBypassed (track);
        name = "NAM Amp";
    }
    else
    {
        const auto node = rig::insertNode (track, row.index);
        const auto st = session.rigs().insertStatus (track, row.index);
        bypassed = (bool) node[rig::ids::bypass];
        name = node[rig::ids::name].toString();
        builtIn = isBuiltIn (row.index);
        hasPanelRow = hasPanel (row.index);
        isOpen = row.index == expanded;
        failed = st.error.isNotEmpty();
        loading = st.loading;
        loaded = st.loaded;
    }
    const auto base = row.kind == 0 ? palette::accent : (builtIn ? palette::info : palette::panelHi);
    g.setColour (failed ? palette::bad.withAlpha (0.25f) : base.withAlpha (isOpen ? 0.38f : (bypassed ? 0.08f : 0.22f)));
    g.fillRoundedRectangle (r, 3.0f);
    auto lamp = r.removeFromRight (20.0f).withSizeKeepingCentre (10.0f, 10.0f);
    g.setColour (bypassed ? palette::well : palette::good);
    g.fillEllipse (lamp);
    g.setColour (bypassed ? palette::textDim : palette::good.brighter (0.3f));
    g.drawEllipse (lamp, 1.0f);
    if (row.kind == 1)   // open the plugin's own window
    {
        auto a = r.removeFromRight (26.0f).withSizeKeepingCentre (20.0f, 16.0f);   // "open the plugin window" button
        g.setColour (juce::Colours::white.withAlpha (0.14f));
        g.fillRoundedRectangle (a, 3.0f);
        g.setColour (juce::Colours::white.withAlpha (0.65f));
        g.drawRoundedRectangle (a, 3.0f, 1.0f);
        auto win = a.reduced (4.5f, 4.0f);   // a window with an arrow leaving it
        g.drawRect (win.withTrimmedRight (2.0f).withTrimmedTop (2.0f), 1.0f);
        g.setColour (juce::Colours::white);
        g.drawArrow (juce::Line<float> (win.getCentreX() - 1.0f, win.getCentreY() + 1.0f, win.getRight(), win.getY()), 1.6f, 4.5f, 4.5f);
    }
    auto left = r.reduced (4.0f, 0.0f);
    if (row.kind == 1 && ! builtIn)
    {
        auto tag = left.removeFromRight (30.0f).withSizeKeepingCentre (28.0f, 12.0f);
        g.setColour (palette::outline.brighter (0.2f));
        g.drawRoundedRectangle (tag, 3.0f, 1.0f);
        g.setColour (palette::textDim);
        g.setFont (uiFont (8.5f, true));
        g.drawText ("VST3", tag, juce::Justification::centred);
    }
    if (hasPanelRow)
    {
        auto c = left.removeFromLeft (14.0f).withSizeKeepingCentre (8.0f, 8.0f);
        juce::Path tri;
        if (isOpen) tri.addTriangle (c.getX(), c.getY() + 1.0f, c.getRight(), c.getY() + 1.0f, c.getCentreX(), c.getBottom());
        else tri.addTriangle (c.getX() + 1.0f, c.getY(), c.getX() + 1.0f, c.getBottom(), c.getRight(), c.getCentreY());
        g.setColour (palette::textDim);
        g.fillPath (tri);
    }
    g.setColour (bypassed ? palette::textDim : palette::text);
    g.setFont (uiFont (11.0f, ! bypassed));
    g.drawText ((loading ? "... " : juce::String()) + name + (loaded || loading || row.kind == 0 ? juce::String() : " (not loaded)"),
                left.reduced (3.0f, 0.0f), juce::Justification::centredLeft, true);
}

void RackView::paintContent (juce::Graphics& g)
{
    const int w = content.getWidth();
    for (auto& row : rows) drawRowHeader (g, row, w);
    if (dropRow >= 0)
    {
        int y = 0;
        for (auto& row : rows)
        {
            if (row.kind == 1 && row.index == dropRow) { y = row.y; break; }
            if (row.kind == 2 || (row.kind == 1 && row.index == dropRow - 1)) y = row.y + slotH;
        }
        g.setColour (palette::accent);
        g.fillRect (0, juce::jmax (0, y - 2), w, 2);
    }
    if (rig::numInserts (track) == 0 && ! session.trackHasRig (track))
    {
        g.setColour (palette::textDim.withAlpha (0.7f));
        g.setFont (uiFont (10.5f));
        g.drawFittedText ("Empty rack. Add a built-in or VST3 plugin.", juce::Rectangle<int> (6, slotH + 6, w - 12, 40), juce::Justification::centredTop, 2);
    }
}

void RackView::contentDrag (const juce::MouseEvent& e)
{
    if (dragging || e.mods.isPopupMenu() || e.getDistanceFromDragStart() < 5) return;
    const auto* row = rowAt (e.getMouseDownY());
    if (row == nullptr || row->kind >= 2) return;
    if (auto* c = juce::DragAndDropContainer::findParentDragContainerFor (this))
    {
        dragging = true;
        const auto area = juce::Rectangle<int> (0, row->y, content.getWidth(), slotH - 2);
        const juce::Point<int> offset (-e.getMouseDownX(), -(e.getMouseDownY() - area.getY()));
        c->startDragging (row->kind == 0 ? "ffamp|" + track[ids::id].toString()
                                         : "ffinsert|" + track[ids::id].toString() + "|" + juce::String (row->index),
                          this, juce::ScaledImage (content.createComponentSnapshot (area, true, 2.0f), 2.0), false, &offset);
    }
}

void RackView::contentUp (const juce::MouseEvent& e)
{
    if (dragging || ! e.mouseWasClicked()) return;
    const auto* row = rowAt (e.y);
    if (row == nullptr) return;
    const int w = content.getWidth();
    const bool onLed = e.x > w - 20, onOpen = e.x > w - 46 && e.x <= w - 20;
    if (row->kind == 2) { session.showAddInsertMenu (track, this); return; }
    if (row->kind == 3)
    {
        juce::PopupMenu m;
        session.addTrackPresetItems (m, track, 1100);
        auto t = track;
        const auto area = content.localAreaToGlobal (juce::Rectangle<int> (0, row->y, content.getWidth(), slotH - 2));
        m.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (area).withMinimumWidth (area.getWidth()), [this, t] (int r) { if (r != 0) session.handleTrackPresetMenu (r, t, 1100); });
        return;
    }
    if (row->kind == 0)
    {
        if (e.mods.isPopupMenu()) session.showAmpMenu (track, this);
        else if (onLed) session.toggleAmpBypass (track);
        else if (session.onOpenRig) session.onOpenRig (track);
        return;
    }
    const int i = row->index;
    if (e.mods.isPopupMenu()) { session.showInsertMenu (track, i, this); return; }
    if (onLed) { session.toggleInsertBypass (track, i); return; }
    if (onOpen || ! hasPanel (i)) { session.openInsert (track, i); return; }
    expanded = expanded == i ? -1 : i;   // a built-in expands in the rack (one at a time)
    expandedNode = expanded >= 0 ? rig::insertNode (track, i) : juce::ValueTree();
    signature = makeSignature();
    rebuild();
    if (expanded >= 0) vp.setViewPosition (0, juce::jmax (0, row->y - 4));
}

bool RackView::isInterestedInDragSource (const SourceDetails& d)
{
    return d.description.toString().startsWith ("ffinsert|") || d.description.toString().startsWith ("ffamp|");
}

void RackView::itemDragMove (const SourceDetails& d)
{
    if (d.description.toString().startsWith ("ffamp|")) return;
    const int y = d.localPosition.y - content.getY() - vp.getY() + vp.getViewPositionY();
    int to = rig::numInserts (track);
    for (auto& row : rows)
        if (row.kind == 1 && y < row.y + slotH / 2) { to = row.index; break; }
    dropRow = to;
    content.repaint();
}

void RackView::itemDropped (const SourceDetails& d)
{
    const auto parts = juce::StringArray::fromTokens (d.description.toString(), "|", "");
    const int to = dropRow < 0 ? rig::numInserts (track) : dropRow;
    dropRow = -1;
    content.repaint();
    if (parts[0] == "ffamp") { session.dropAmp (parts[1], track, juce::ModifierKeys::currentModifiers.isShiftDown()); return; }
    if (parts.size() < 3) return;
    session.dropInsert (parts[1], parts[2].getIntValue(), track, to);
}

// ------------------------------------------------------------------ sends and output

juce::ValueTree RouteList::sendAt (int row) const
{
    int k = 0;
    for (auto c : track)
        if (c.hasType (ids::SEND) && k++ == row) return c;
    return {};
}

int RouteList::sendCount() const
{
    int n = 0;
    for (auto c : track) n += c.hasType (ids::SEND) ? 1 : 0;
    return n;
}

int RouteList::rowsWanted() const
{
    return part == Part::sends ? sendCount() : part == Part::output ? 1 : sendCount() + 1;
}

void RouteList::paint (juce::Graphics& g)
{
    const int n = rowsWanted();
    for (int i = 0; i < n; ++i)
    {
        auto r = juce::Rectangle<int> (0, i * rowHeight, getWidth(), rowHeight - 2).toFloat();
        if (isSendRow (i))
        {
            const auto s = sendAt (i);
            const auto dest = findTrack (doc.tracks(), s[ids::target].toString());
            g.setColour (palette::good.withAlpha (0.16f));
            g.fillRoundedRectangle (r, 3.0f);
            // level bar: -36..+6 dB
            const float x = juce::jlimit (0.0f, 1.0f, (float) (((double) s[ids::level] + 36.0) / 42.0));
            g.setColour (palette::good.withAlpha (0.35f));
            g.fillRoundedRectangle (r.withWidth (r.getWidth() * x), 3.0f);
            g.setColour (palette::text);
            g.setFont (uiFont (10.5f, true));
            g.drawText (timeline::isHardwareRoute (s[ids::target].toString()) ? session.routeName (s[ids::target].toString())
                                                                             : dest.isValid() ? dest[ids::name].toString() : juce::String ("?"),
                        r.reduced (4.0f, 0.0f), juce::Justification::centredLeft, true);
            g.setFont (uiFont (10.0f));
            g.drawText (juce::String ((double) s[ids::level], 1) + ((bool) s[ids::pre] ? "p" : ""), r.reduced (4.0f, 0.0f), juce::Justification::centredRight, false);
        }
        else
        {
            g.setColour (palette::outline);
            g.drawRoundedRectangle (r.reduced (0.5f), 3.0f, 1.0f);
            g.setColour (outputOf (track).isEmpty() ? palette::textDim : palette::warn);
            g.setFont (uiFont (10.5f));
            g.drawText ("> " + session.outputName (track), r.reduced (4.0f, 0.0f), juce::Justification::centred, true);
        }
    }
}

void RouteList::mouseDown (const juce::MouseEvent& e)
{
    dragged = false;
    dragSend = {};
    const int row = e.y / rowHeight;
    if (isSendRow (row) && ! e.mods.isPopupMenu())
    {
        dragSend = sendAt (row);
        dragStartLevel = (double) dragSend[ids::level];
    }
}

void RouteList::mouseDrag (const juce::MouseEvent& e)
{
    if (! dragSend.isValid() || e.getDistanceFromDragStart() < 3) return;
    if (! dragged) { doc.undo().beginNewTransaction ("Send level"); dragged = true; session.setSendDragging (true); }
    const double v = juce::jlimit (-60.0, 6.0, dragStartLevel - e.getDistanceFromDragStartY() * 0.25 + e.getDistanceFromDragStartX() * 0.25);
    dragSend.setProperty (ids::level, std::round (v * 10.0) / 10.0, &doc.undo());
    session.pushLiveSend (track, dragSend, std::round (v * 10.0) / 10.0);
    repaint();
}

void RouteList::mouseUp (const juce::MouseEvent& e)
{
    if (dragged) session.setSendDragging (false);
    if (dragged || ! e.mouseWasClicked()) return;
    const int row = e.y / rowHeight;
    if (isSendRow (row)) session.showSendMenu (track, sendAt (row), this);
    else if (part != Part::sends && row < rowsWanted()) session.showRoutingMenu (track, this);
}

void ChannelStrip::refresh()
{
    const juce::ScopedValueSetter<bool> svs (updating, true);
    fader.setValue (juce::jmax (-60.0, (double) automation::volumeAt (track, host.engine.getPositionSeconds())), juce::dontSendNotification);
    faderPrev = fader.getValue();
    pan.setValue ((double) track[ids::pan], juce::dontSendNotification);
    drive.setValue ((double) track[ids::drive], juce::dontSendNotification);
    vuMode.setButtonText ((bool) track[ids::vuTrack] ? "TRK" : "DRV");
    mute.setToggleState ((bool) track[ids::mute], juce::dontSendNotification);
    {
        bool hasSends = false;
        for (auto c : track) hasSends = hasSends || c.hasType (ids::SEND);
        fxButton.setToggleState (hasSends, juce::dontSendNotification);   // lit while the track sends somewhere
    }
    solo.setToggleState ((bool) track[ids::solo], juce::dontSendNotification);
    arm.setToggleState ((bool) track[ids::armed], juce::dontSendNotification);
    ampButton.setToggleState (session.trackHasRig (track), juce::dontSendNotification);
    arm.setVisible (isSourceTrack (track));
    mon.setVisible (isSourceTrack (track));
    mon.setToggleState ((bool) track[ids::monitor], juce::dontSendNotification);
    ampButton.setVisible (isInstrumentTrack (track));
    if (isInstrumentTrack (track))
    {
        ampButton.setButtonText (session.instrumentName (track));
        ampButton.setTooltip ("Instrument: click to open it, right-click to change or remove it");
    }
    ampPower.setVisible (false);
    ampPower.setToggleState (! (bool) rig::find (track)[rig::ids::bypass], juce::dontSendNotification);
    routeList.repaint();
    sendList.repaint();
    if (! nameLabel.isBeingEdited()) nameLabel.setText (track[ids::name].toString(), juce::dontSendNotification);
    repaint();
}

void ChannelStrip::tick()
{
    if (automation::hasVolumeAutomation (track) && ! fader.isMouseButtonDown())
    {
        const double v = juce::jmax (-60.0, (double) automation::volumeAt (track, host.engine.getPositionSeconds()));
        if (std::abs (v - fader.getValue()) > 0.01) { const juce::ScopedValueSetter<bool> s (updating, true); fader.setValue (v); faderPrev = v; }
    }
    auto& m = host.engine.trackMeters[(size_t) juce::jlimit (0, maxTracks - 1, slot)];
    m.uiTake();
    const float db = gainToDb (m.uiPeak);
    meterStep (db, level);
    if (db >= hold) { hold = db; holdTicks = 45; }
    else if (--holdTicks <= 0) hold = juce::jmax (-100.0f, hold - 0.5f);
    if (stereoMeter())
    {
        auto& ml = host.engine.trackMetersL[(size_t) juce::jlimit (0, maxTracks - 1, slot)];
        auto& mr = host.engine.trackMetersR[(size_t) juce::jlimit (0, maxTracks - 1, slot)];
        ml.uiTake(); mr.uiTake();
        const float dl = gainToDb (ml.uiPeak), dr = gainToDb (mr.uiPeak);
        meterStep (dl, levelL); meterStep (dr, levelR);
        if (dl >= holdL) { holdL = dl; holdTicksL = 45; } else if (--holdTicksL <= 0) holdL = juce::jmax (-100.0f, holdL - 0.5f);
        if (dr >= holdR) { holdR = dr; holdTicksR = 45; } else if (--holdTicksR <= 0) holdR = juce::jmax (-100.0f, holdR - 0.5f);
    }
    if (const auto c = m.clipCount.load(); c != clipSeen) { clipSeen = c; clipTicks = 90; }
    else if (clipTicks > 0) --clipTicks;
    if (showDrive)
    {
        const float db = host.engine.driveDb[(size_t) juce::jlimit (0, maxTracks - 1, slot)].load (std::memory_order_relaxed);
        // VU ballistics: the needle integrates over a few tenths of a second, so it glides instead of twitching with every block
        driveLevel += (juce::jmin (0.0f, db) - driveLevel) * 0.10f;
        const float lin = juce::Decibels::decibelsToGain (vuTrackLevel), target = juce::Decibels::decibelsToGain (juce::jmax (-60.0f, level));
        vuTrackLevel = juce::Decibels::gainToDecibels (lin + (target - lin) * 0.12f, -60.0f);
        repaint (driveMeterArea().expanded (2));
    }
    repaint (meterArea());
}

juce::Rectangle<int> ChannelStrip::meterArea() const
{
    // the meter runs exactly along the fader's travel, so its dB marks line up with the fader's
    const int top = fader.getY() + juce::roundToInt (fader.getPositionOfValue (6.0)) - 7;
    const int bottom = fader.getY() + juce::roundToInt (fader.getPositionOfValue (-60.0));
    return { getWidth() - 3 - 16, top, 10, juce::jmax (10, bottom - top) };
}

void ChannelStrip::showDriveMenu()
{
    juce::PopupMenu m;
    const bool pre = (bool) track.getProperty (ids::drivePre, false);
    m.addSectionHeader ("Drive position");
    m.addItem (5, "Post plugins (after the plugins)", true, ! pre);
    m.addItem (6, "Pre plugins (before the plugins)", true, pre);
    m.addSeparator();
    m.addSectionHeader ("Drive oversampling");
    const int cur = juce::jlimit (0, 2, (int) track.getProperty (ids::driveOs, 1));
    m.addItem (1, "Off (lightest)", true, cur == 0);
    m.addItem (2, "2x", true, cur == 1);
    m.addItem (3, "4x (cleanest, heaviest)", true, cur == 2);
    m.addSeparator();
    m.addItem (4, "Reset Drive");
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&drive), [this, safe = juce::Component::SafePointer<ChannelStrip> (this)] (int r) {
        if (safe == nullptr || r == 0) return;
        doc.undo().beginNewTransaction ("Track drive");
        if (r == 4) doc.set (track, ids::drive, 0.0);
        else if (r >= 5) doc.set (track, ids::drivePre, r == 6);
        else doc.set (track, ids::driveOs, r - 1);
    });
}

void ChannelStrip::mouseDown (const juce::MouseEvent& e)
{
    if (showDrive && e.eventComponent == &drive && e.mods.isPopupMenu()) { showDriveMenu(); return; }
    if (e.eventComponent == &drive) return;
    if (e.mods.isPopupMenu())
    {
        session.markMixerSelect();
        if (! session.isTrackSelected (track)) session.clickTrack (track, {});
        showMenu();
        return;
    }
    session.markMixerSelect();
    // a plain click on one of several selected strips keeps them all so they can be dragged as a block;
    // without a drag, the release narrows the selection to this strip
    pendingCollapse = ! e.mods.isShiftDown() && ! e.mods.isCommandDown() && ! e.mods.isCtrlDown()
                      && session.selectedTracks.size() > 1 && session.isTrackSelected (track);
    if (! pendingCollapse) session.clickTrack (track, e.mods); // click the strip (name area / background) to select; Shift/Ctrl extend
}

void ChannelStrip::mouseUp (const juce::MouseEvent&)
{
    if (pendingCollapse && ! trackDragging) session.clickTrack (track, {});
    pendingCollapse = false;
    trackDragging = false;
}

void ChannelStrip::mouseDrag (const juce::MouseEvent& e)
{
    if (e.eventComponent == &drive || trackDragging || e.mods.isPopupMenu() || e.getDistanceFromDragStart() < 6) return;
    if (auto* c = juce::DragAndDropContainer::findParentDragContainerFor (this))
    {
        trackDragging = true;
        session.markMixerSelect();
        if (! session.isTrackSelected (track)) session.clickTrack (track, {});
        c->startDragging ("fftrack|" + track[ids::id].toString(), this,
                          juce::ScaledImage (createComponentSnapshot (getLocalBounds(), true, 1.0f), 1.0), false);
    }
}

void ChannelStrip::itemDragMove (const SourceDetails& d)
{
    if (! d.description.toString().startsWith ("fftrack|")) return;
    const int side = d.localPosition.x < getWidth() / 2 ? -1 : 1;
    if (side != dropSide) { dropSide = side; repaint(); }
}

void ChannelStrip::itemDropped (const SourceDetails& d)
{
    const auto desc = d.description.toString();
    if (! desc.startsWith ("fftrack|")) { insertList.itemDropped (d); return; }
    const int side = d.localPosition.x < getWidth() / 2 ? -1 : 1;
    dropSide = 0;
    repaint();
    auto tracks = doc.tracks();
    juce::ValueTree dragged;
    for (auto t : tracks) if (t[ids::id].toString() == desc.fromFirstOccurrenceOf ("|", false, false)) dragged = t;
    if (! dragged.isValid() || dragged == track) return;
    session.moveTracks (session.linkedTracks (dragged), tracks.indexOf (track) + (side > 0 ? 1 : 0));
}

void ChannelStrip::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (e.y > getHeight() - 34) nameLabel.showEditor();
}

void ChannelStrip::showMenu()
{
    juce::PopupMenu m;
    m.addItem (1, "Rename...");
    session.addGroupMenu (m, track, 700);
    session.addTrackPresetMenu (m, track, 1100);
    m.addSeparator();
    if (! isAudioTrack (track)) {}
    else if (session.trackHasRig (track)) { m.addItem (10, "Open NAM amp..."); m.addItem (11, "Remove NAM amp"); }
    else m.addItem (10, "Add NAM amp...");
    m.addItem (12, "Add plugin...", session.plugins != nullptr && rig::numInserts (track) < rig::maxInserts);
    session.addRoutingMenu (m, track, 2000);
    if (isAudioTrack (track)) m.addItem (18, "Stereo track (records an input pair)", true, (bool) track[ids::inputStereo]);
    if (isInstrumentTrack (track))
    {
        const bool hasInstrument = track.getChildWithName (midiclip::INSTRUMENT)[rig::ids::desc].toString().isNotEmpty();
        m.addItem (14, hasInstrument ? "Change instrument  (now: " + session.instrumentName (track) + ")..." : juce::String ("Choose instrument..."));
        m.addItem (15, "Open instrument", hasInstrument);
        m.addItem (19, "Remove instrument", hasInstrument);
    }
    m.addSeparator();
    m.addItem (4, "Duplicate track");
    m.addItem (5, "Delete track");
    juce::Component::SafePointer<ChannelStrip> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withMousePosition(), [safe] (int r) {
        if (safe == nullptr || r == 0) return;
        auto t = safe->track;
        auto& sc = safe->session;
        if (sc.handleGroupMenu (r, t, 700) || sc.handleTrackPresetMenu (r, t, 1100) || sc.handleRoutingMenu (r, t, 2000, safe.getComponent())) return;
        if (r == 1) safe->nameLabel.showEditor();
        else if (r == 10) sc.addTrackRig (t);
        else if (r == 12) sc.showAddInsertMenu (t, safe.getComponent());
        else if (r == 14) sc.showInstrumentMenu (t, safe.getComponent());
        else if (r == 15) sc.openInstrument (t);
        else if (r == 18) sc.setTrackStereo (t, ! (bool) t[ids::inputStereo]);
        else if (r == 19) sc.removeInstrument (t);
        else if (r == 11) sc.removeTrackRig (t);
        else if (r == 4) sc.duplicateTrack (t);
        else if (r == 5) sc.deleteTrack (t);   // destroys this strip
    });
}

void ChannelStrip::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().reduced (3, 0);
    const bool selected = session.isTrackSelected (track);
    // bus strips get a blue-slate background so they stand apart from the track strips
    // bus and FX strips get a lighter grey background so they stand apart from the track strips
    const bool lighter = ! isAudioTrack (track) && kindOf (track) != TrackKind::instrument;
    g.setColour (lighter ? (selected ? juce::Colour (0xff35353a) : juce::Colour (0xff2c2c31))
                         : (selected ? palette::panelHi : palette::panel));
    g.fillRoundedRectangle (r.toFloat(), 5.0f);
    if (selected)
    {
        g.setColour (palette::accent.withAlpha (0.8f));
        g.drawRoundedRectangle (r.toFloat().reduced (0.5f), 5.0f, 1.0f);
    }
    if (dropSide != 0)
    {
        g.setColour (palette::accent);
        g.fillRect (dropSide < 0 ? 0 : getWidth() - 3, 0, 3, getHeight());
    }
    const auto colour = juce::Colour::fromString (track[ids::colour].toString());
    g.setColour (colour);
    g.fillRoundedRectangle (r.removeFromTop (6).toFloat(), 3.0f);

    if (stereoMeter())   // two bars, left and right
    {
        const auto m = meterArea();
        drawLevelMeter (g, m.withWidth (4), levelL, holdL, clipTicks > 0, true);
        drawLevelMeter (g, m.withTrimmedLeft (6), levelR, holdR, clipTicks > 0, true);
    }
    else drawLevelMeter (g, meterArea(), level, hold, clipTicks > 0, true);
    {   // dB lines and numbers beside the fader, at the fader's own positions
        const int cx = fader.getBounds().getCentreX(), numX = meterArea().getX() - 30;
        g.setFont (uiFont (9.5f));
        for (int db : { 6, 0, -6, -12, -18, -24, -36, -60 })
        {
            const int y = fader.getY() + juce::roundToInt (fader.getPositionOfValue ((double) db));
            g.setColour (db == 0 ? palette::text.withAlpha (0.8f) : palette::textDim.withAlpha (0.7f));
            g.fillRect (cx + 10, y, db == 0 ? 10 : 6, 1);
            g.drawText (db > 0 ? "+" + juce::String (db) : juce::String (db), numX, y - 6, 28, 12, juce::Justification::centredRight);
        }
    }
    g.setColour (palette::textDim);
    g.setFont (uiFont (10.0f));
    if (showDrive)
    {
        drawVuMeter (g, driveMeterArea(), (bool) track[ids::vuTrack] ? vuTrackLevel : driveLevel, (bool) track[ids::vuTrack]);
        g.drawText ("DRIVE", driveLabelArea, juce::Justification::centred);
        g.drawText ("PAN", panLabelArea, juce::Justification::centred);
    }
    else g.drawText ("PAN", getLocalBounds().withTrimmedTop (30).withHeight (14), juce::Justification::centred);
    if (const auto grp = track[ids::group].toString(); grp.isNotEmpty())
    {
        const auto gc = SessionController::groupColour (grp);
        g.setColour (gc);
        g.fillRect (getLocalBounds().reduced (3, 0).withTrimmedTop (8).removeFromLeft (3));
        g.setFont (uiFont (9.5f, true));
        g.drawText (grp, getLocalBounds().reduced (6, 0).withTrimmedTop (30).withHeight (14).removeFromRight (34),
                    juce::Justification::centredRight, true);
    }
    if (! isAudioTrack (track))
    {
        g.setColour (kindOf (track) == TrackKind::fx ? palette::good : palette::info);
        g.setFont (uiFont (9.5f, true));
        g.drawText (kindOf (track) == TrackKind::fx ? "FX" : "BUS", getLocalBounds().reduced (8, 0).withTrimmedTop (30).withHeight (14),
                    juce::Justification::centredLeft);
    }
}

bool ChannelStrip::stereoMeter() const
{
    return timeline::kindOf (track) != timeline::TrackKind::audio || (bool) track[ids::inputStereo];
}

void ChannelStrip::resized()
{
    modifierSelect.setBounds (getLocalBounds());
    modifierSelect.toFront (false);
    auto r = getLocalBounds().reduced (8, 0).withTrimmedTop (44);
    if (showDrive)   // the VU meter, then DRIVE and PAN side by side, each with its name over it
    {
        r.removeFromTop (driveHeight - 14);
        r.removeFromTop (14);
        auto row = r.removeFromTop (40);
        auto left = row.removeFromLeft (row.getWidth() / 2);
        drive.setBounds (left.withSizeKeepingCentre (40, 40));
        pan.setBounds (row.withSizeKeepingCentre (40, 40));
        vuMode.setBounds (driveMeterArea().getRight() - 30, driveMeterArea().getY() + 3, 26, 13);
        driveLabelArea = drive.getBounds().withY (drive.getY() - 14).withHeight (14).expanded (10, 0);
        panLabelArea = pan.getBounds().withY (pan.getY() - 14).withHeight (14).expanded (10, 0);
    }
    else pan.setBounds (r.removeFromTop (40).withSizeKeepingCentre (40, 40));
    r.removeFromTop (6);
    auto buttons = r.removeFromTop (24);
    const int w = buttons.getWidth() / (isSourceTrack (track) ? 4 : 2);
    if (isSourceTrack (track)) arm.setBounds (buttons.removeFromLeft (w).reduced (1));
    if (isSourceTrack (track)) mon.setBounds (buttons.removeFromLeft (w).reduced (1));
    mute.setBounds (buttons.removeFromLeft (w).reduced (1));
    solo.setBounds (buttons.reduced (1));
    if (isInstrumentTrack (track))   // the instrument (an audio track's NAM amp is in its plugin list)
    {
        auto row = r.removeFromTop (30).reduced (1, 4);
        ampButton.setBounds (row);
    }
    else r.removeFromTop (6);
    // plugins take the room left above the sends and the fader (which starts where the mixer's divider is); they scroll if
    // they do not fit
    // the plugin area is always the same height, so adding plugins never changes the fader (more plugins scroll)
    const int insRows = shownInsertRows(), insContent = juce::jmax (insRows, insertList.rowsWanted()) * InsertList::rowHeight;
    const int routesH = routeList.rowsWanted() * RouteList::rowHeight;
    const int gripH = insertGripHeight();
    // the plugin list at the top, then the bar to resize it, then the output / sends right above the fader
    const int sendRows = shownSendRows(), sendsH = sendRows * RouteList::rowHeight, sendsGap = showInserts ? 0 : (sendsH > 0 ? 4 : 0);
    const int naturalFaderTop = r.getY() + insRows * InsertList::rowHeight + (insRows > 0 ? 2 : 0) + gripH + sendsH + sendsGap + routesH + 6;
    // a strip that would be taller than the shared fader line (the list was dragged too far down) gives the room back: the fader keeps its length
    const int faderY = showInserts && alignTop > 0 ? alignTop : juce::jmax (naturalFaderTop, alignTop);
    const int routesY = showInserts ? faderY - 6 - routesH : -1;
    const int sendsY = routesY - sendsH, gripY = sendsY - gripH;
    const int insBottom = showInserts ? gripY - (insRows > 0 ? 2 : 0) : (alignTop > 0 ? alignTop : getHeight()) - 6 - routesH - (insRows > 0 ? 6 : 0);
    // on the editor mixer the list fills all the room down to the bar (so no gap shows under the plugins, they scroll past it)
    const int insRoom = juce::jmax (r.getY(), insBottom) - r.getY();
    const int insH = showInserts ? insRoom : juce::jmin (insRows * InsertList::rowHeight, insRoom);
    insertView.setBounds (r.removeFromTop (juce::jmax (0, insH)));
    const bool scrolls = insContent > insH;
    insertList.setSize (insertView.getWidth() - (scrolls ? insertView.getScrollBarThickness() + 1 : 0), insContent);
    const auto layoutSends = [&] {
        sendList.setSize (sendView.getWidth() - (sendList.rowsWanted() > sendRows ? sendView.getScrollBarThickness() + 1 : 0), sendList.rowsWanted() * RouteList::rowHeight);
    };
    r.removeFromTop (insRows > 0 ? (showInserts ? 2 : 6) : 0);
    if (showInserts)
    {
        routeList.setBounds (r.withY (routesY).withHeight (routesH));
        insertGrip.setBounds (getLocalBounds().withY (gripY).withHeight (gripH));
        sendView.setBounds (insertView.getX(), sendsY, getLocalBounds().reduced (8, 0).getWidth(), sendsH);
        layoutSends();   // edge to edge: strips side by side make one bar
        r.setTop (juce::jmax (r.getY(), routesY + routesH + 6));
    }
    else
    {
        sendView.setBounds (r.removeFromTop (sendsH));
        layoutSends();
        r.removeFromTop (sendsGap);
        routeList.setBounds (r.removeFromTop (routesH));
        r.removeFromTop (6);
        insertGrip.setBounds ({});
    }
    {   // + and the preset arrow side by side, centred over the strip
        auto top = getLocalBounds().withTrimmedTop (9).withHeight (22).withSizeKeepingCentre (64, 22);
        addPluginButton.setBounds (top.removeFromLeft (30));
        presetButton.setBounds (top.removeFromRight (30));
    }
    nameLabel.setBounds (getLocalBounds().reduced (5, 0).removeFromBottom (24).translated (0, -4));
    r.removeFromBottom (30);   // the name sits under the fader
    r.setTop (juce::jmax (r.getY(), alignTop));   // every strip's fader starts at the same height
    fader.setBounds (r.withTrimmedRight (16));
    insertGrip.setVisible (showInserts);
    presetButton.setVisible (showInserts);
    addPluginButton.setVisible (showInserts);
    fxButton.setBounds (fader.getX(), fader.getBottom() - fader.getTextBoxHeight() - 30, 30, 20);   // beside the fader, at its bottom left
    fxButton.toFront (false);
}

int MixerPage::autoFaderTop() const
{
    ChannelStrip::tallestSends = 0;
    for (auto* st : strips) ChannelStrip::tallestSends = juce::jmax (ChannelStrip::tallestSends, st->ownSendRows());
    int top = 0;
    for (auto* st : strips) top = juce::jmax (top, st->wantedFaderTop());
    return top;
}

void MixerPage::WidthGrip::mouseDrag (const juce::MouseEvent& e)
{
    track.setProperty (ids::mixW, juce::jlimit (ChannelStrip::width, 520, startW + e.getDistanceFromDragStartX()), nullptr);
    page.resized();
}

void MixerPage::WidthGrip::mouseDoubleClick (const juce::MouseEvent&)
{
    track.removeProperty (ids::mixW, nullptr);
    page.resized();
}

int MixerPage::widthOf (const juce::ValueTree& t)
{
    return juce::jlimit (ChannelStrip::width, 520, (int) t.getProperty (ids::mixW, ChannelStrip::width));
}

void MixerPage::setRackHeight (int h)
{
    settings.setValue ("mixerRackH", juce::jmax (60, h));
    resized();
}

void MixerPage::RackDivider::paint (juce::Graphics& g)
{
    const bool hot = isMouseOverOrDragging();
    auto r = getLocalBounds().toFloat().reduced (0.0f, 3.0f);
    g.setColour ((hot ? palette::accent : palette::outline.brighter (0.3f)).withAlpha (hot ? 0.9f : 0.7f));
    g.fillRoundedRectangle (r, 2.0f);
    g.setColour (palette::bg);
    for (auto* st : page.strips)   // a grip under every rack
        for (int k = -1; k <= 1; ++k)
            g.fillEllipse ((float) st->getBounds().getCentreX() + (float) k * 6.0f, r.getCentreY() - 1.0f, 2.0f, 2.0f);
}

void ChannelStrip::InsertGrip::paint (juce::Graphics& g)
{
    const bool hot = isMouseOverOrDragging();
    g.setColour ((hot ? palette::accent : palette::outline.brighter (0.3f)).withAlpha (hot ? 0.95f : 0.7f));
    g.fillRect (getLocalBounds().reduced (0, 1));
}

void ChannelStrip::InsertGrip::mouseDown (const juce::MouseEvent& e)
{
    // rows on screen now: this strip's own plus the empty room that lines its fader up with the tallest strip
    const int gap = juce::jmax (0, owner.alignTop - owner.wantedFaderTop());
    startRows = owner.shownInsertRows() + gap / InsertList::rowHeight;
    startY = e.getScreenY();
}

void ChannelStrip::InsertGrip::mouseDrag (const juce::MouseEvent& e)
{
    const int dRows = juce::roundToInt ((float) (e.getScreenY() - startY) / (float) InsertList::rowHeight);
    const int maxRows = juce::jmax (2, (owner.getHeight() - minFaderRoom - owner.minFaderTop() - 6) / InsertList::rowHeight);
    const int rows = juce::jlimit (2, juce::jmax (2, juce::jmin (16, maxRows)), startRows + dRows);   // free to move whatever the strips hold
    if (rows == manualInsertRows) return;
    manualInsertRows = rows;
    if (sharedSettings != nullptr) sharedSettings->setValue ("insertRows", rows);
}

void ChannelStrip::InsertGrip::mouseDoubleClick (const juce::MouseEvent&)
{
    manualInsertRows = -1;
    if (sharedSettings != nullptr) sharedSettings->setValue ("insertRows", -1);
}

int ChannelStrip::shownInsertRows() const
{
    // as tall as the plugin list (+ Plugin row included): it grows with every plugin added, and scrolls past maxRows
    if (! showInserts) return 0;
    // at least two rows once a list is longer than that: with one the scroll bar would cover nearly all of it
    if (manualInsertRows > 0) return juce::jmax (2, manualInsertRows);
    return autoInsertRows();
}

int ChannelStrip::wantedFaderTop() const
{
    const int ins = shownInsertRows(), routes = routeList.rowsWanted();
    return 44 + (showDrive ? driveHeight : 0) + 40 + 6 + 24 + (isInstrumentTrack (track) ? 30 : 6) + ins * InsertList::rowHeight + (ins > 0 ? (showInserts ? 2 : 6) : 0)
           + routes * RouteList::rowHeight + 6 + insertGripHeight() + shownSendRows() * RouteList::rowHeight + (! showInserts && shownSendRows() > 0 ? 4 : 0);
}

// ------------------------------------------------------------------ pop-up mixer

namespace
{
/** The master / main out's output pair: a button that lists the interface's outputs; the choice is remembered (settings) and
    applied to the engine at once. */
void setupMasterOutButton (juce::TextButton& b, EngineHost& host, SessionController& session, juce::PropertiesFile& settings)
{
    const auto label = [&settings] {
        const int ch = settings.getIntValue ("masterOutHw", -1);
        return "Out: " + (ch < 0 ? juce::String ("1+2") : timeline::hardwareRouteName (ch).fromFirstOccurrenceOf ("Out ", false, false));
    };
    host.engine.masterHw.store (settings.getIntValue ("masterOutHw", -1));
    b.setButtonText (label());
    b.setTooltip ("Which interface outputs the main out plays on (tracks can still be routed to others)");
    b.onClick = [&b, &host, &session, &settings, label] {
        juce::PopupMenu m;
        const int cur = settings.getIntValue ("masterOutHw", -1);
        m.addSectionHeader ("Main out plays on");
        const auto pairs = session.interfaceOutputPairs (0);
        if (pairs.isEmpty()) m.addItem (1, "Out 1+2", true, cur < 0);
        for (int k = 0; k < pairs.size(); ++k)
            m.addItem (100 + k, pairs[k].second, true, (cur < 0 ? 0 : cur) == pairs[k].first);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&b), [&b, &host, &settings, pairs, label] (int r) {
            if (r == 0) return;
            const int ch = r >= 100 && r - 100 < pairs.size() ? pairs[r - 100].first : -1;
            const int v = ch == 0 ? -1 : ch;   // pair 1+2 is the default
            settings.setValue ("masterOutHw", v);
            host.engine.masterHw.store (v);
            b.setButtonText (label());
        });
    };
}
}

MiniMixer::MiniMixer (ProjectDocument& d, EngineHost& h, SessionController& sc, juce::PropertiesFile& st)
    : doc (d), host (h), session (sc), settings (st), mainMeterL (h.engine.outputMeterL), mainMeterR (h.engine.outputMeterR)
{
    ChannelStrip::sharedSettings = &settings;
    ChannelStrip::manualInsertRows = settings.getIntValue ("insertRows", -1);
    view.setViewedComponent (&holder, false);
    view.setScrollBarsShown (false, true);
    addAndMakeVisible (view);
    setupFader (mainFader);
    mainFader.setValue (settings.getDoubleValue ("mainOutDb", 0.0), juce::dontSendNotification);
    mainFader.onValueChange = [this] {
        const double db = mainFader.getValue();
        host.engine.masterGain = db <= -59.95 ? 0.0f : juce::Decibels::decibelsToGain ((float) db);
        settings.setValue ("mainOutDb", db);
    };
    mainFader.setTooltip ("Main output level (monitoring level; not part of exports)");
    addAndMakeVisible (mainFader);
    setupMasterOutButton (mainOutButton, host, session, settings);
    addAndMakeVisible (mainOutButton);
    addAndMakeVisible (mainMeterL);
    addAndMakeVisible (mainMeterR);
    mainInserts = std::make_unique<InsertList> (session, project::masterNode (doc.tree()));
    mainInserts->setTooltip ("Plugins on the main output (they process the whole mix, and are in exports)");
    mainInsertView.setViewedComponent (mainInserts.get(), false);
    mainInsertView.setScrollBarsShown (true, false);
    mainInsertView.setScrollBarThickness (6);
    addAndMakeVisible (mainInsertView);
    doc.tree().addListener (this);
    session.selectionChanged.addChangeListener (this);
    rebuild();
    startTimerHz (30);
}

void MiniMixer::changeListenerCallback (juce::ChangeBroadcaster*)
{
    const bool scroll = ! session.selectionCameFromMixer();   // only a selection made in the editor moves the mixer
    for (auto* s : strips)
    {
        s->repaint();
        if (scroll && session.isTrackSelected (s->getTrack()))
        {
            // bring it into view by the shortest move (nearest edge), never centre it
            const int x = view.getViewPositionX();
            int nx = x;
            if (s->getX() < x) nx = s->getX();
            else if (s->getRight() > x + view.getWidth()) nx = s->getRight() - view.getWidth();
            if (nx != x) view.setViewPosition (juce::jlimit (0, juce::jmax (0, holder.getWidth() - view.getWidth()), nx), 0);
        }
    }
}

MiniMixer::~MiniMixer()
{
    session.selectionChanged.removeChangeListener (this);
    doc.tree().removeListener (this);
    stopTimer();
    strips.clear();
    mainInsertView.setViewedComponent (nullptr, false);
}

void MiniMixer::paint (juce::Graphics& g)
{
    g.fillAll (palette::bg);
    auto r = getLocalBounds().removeFromRight (mainW).reduced (3, 0);
    g.setColour (palette::panel);
    g.fillRoundedRectangle (r.toFloat(), 4.0f);
    g.setColour (palette::outline);
    g.drawRoundedRectangle (r.toFloat().reduced (0.5f), 4.0f, 1.0f);
    g.setColour (palette::text);
    g.setFont (uiFont (12.0f, true));
    g.drawText ("MAIN OUT", r.removeFromTop (28), juce::Justification::centred);
}

void MiniMixer::rebuild()
{
    rebuildPending = false;
    strips.clear();
    int i = 0;
    for (auto t : doc.tracks())
    {
        if (! t.hasType (ids::TRACK) || i >= maxTracks) continue;
        const int slot = i++;
        if (isFolder (t)) continue;
        auto* s = strips.add (new ChannelStrip (doc, host, session, t, slot));
        s->setShowInserts (true);
        holder.addAndMakeVisible (s);
    }
    resized();
}

void MiniMixer::resized()
{
    auto all = getLocalBounds();
    auto mainArea = all.removeFromRight (mainW).reduced (3, 0);
    view.setBounds (all);
    const int h = juce::jmax (120, view.getMaximumVisibleHeight());
    const int sw = 104;
    int x = 0;
    ChannelStrip::tallestList = 0; ChannelStrip::tallestSends = 0;
    for (auto* s : strips) { ChannelStrip::tallestList = juce::jmax (ChannelStrip::tallestList, s->autoInsertRows()); ChannelStrip::tallestSends = juce::jmax (ChannelStrip::tallestSends, s->ownSendRows()); }
    int faderTop = 0;
    for (auto* s : strips) faderTop = juce::jmax (faderTop, s->wantedFaderTop());
    lastAutoTop = faderTop;
    int lowest = 0;
    for (auto* s : strips) lowest = juce::jmax (lowest, s->minFaderTop());
    faderTop = juce::jmax (lowest, juce::jmin (faderTop, h - ChannelStrip::minFaderRoom));   // never so far down that the fader is squashed
    for (auto* s : strips) { s->alignTop = faderTop; s->setBounds (x, 0, sw, h); s->resized(); x += sw; }
    holder.setSize (juce::jmax (x, view.getWidth()), h);

    auto s = mainArea.withTrimmedTop (28).reduced (8, 4).withTrimmedBottom (6);
    mainOutButton.setBounds (s.removeFromTop (20));
    s.removeFromTop (6);
    {
        const int rows = mainInserts->rowsWanted();
        const int want = rows * InsertList::rowHeight, room = juce::jmax (InsertList::rowHeight, s.getHeight() - 150);
        mainInsertView.setBounds (s.removeFromTop (juce::jmin (InsertList::visibleRows * InsertList::rowHeight, room)));   // fixed height: plugins never move the fader
        mainInserts->setSize (mainInsertView.getWidth() - (want > mainInsertView.getHeight() ? mainInsertView.getScrollBarThickness() + 1 : 0), juce::jmax (want, mainInsertView.getHeight()));
        s.removeFromTop (6);
    }
    auto meters = s.removeFromRight (34);
    s.removeFromRight (4);
    mainFader.setBounds (s);
    const int mTop = mainFader.getY() + juce::roundToInt (mainFader.getPositionOfValue (6.0)) - 7;
    const int mBottom = mainFader.getY() + juce::roundToInt (mainFader.getPositionOfValue (-60.0));
    mainMeterL.setBounds (meters.getX(), mTop, 15, mBottom - mTop);
    mainMeterR.setBounds (meters.getX() + 19, mTop, 15, mBottom - mTop);
}

void MiniMixer::timerCallback()
{
    if (rebuildPending) { rebuild(); return; }
    for (auto* s : strips) s->tick();
    mainMeterL.tick();
    mainMeterR.tick();
    if ((++syncTick & 15) == 0 && ! mainFader.isMouseButtonDown())   // the Mixer page may have moved it (twice a second is enough)
    {
        const double db = settings.getDoubleValue ("mainOutDb", 0.0);
        if (std::abs (db - mainFader.getValue()) > 0.01) mainFader.setValue (db, juce::dontSendNotification);
    }
    {
        int top = 0;
        ChannelStrip::tallestList = 0; ChannelStrip::tallestSends = 0;
        for (auto* st : strips) { ChannelStrip::tallestList = juce::jmax (ChannelStrip::tallestList, st->autoInsertRows()); ChannelStrip::tallestSends = juce::jmax (ChannelStrip::tallestSends, st->ownSendRows()); }
        for (auto* st : strips) top = juce::jmax (top, st->wantedFaderTop());
        if (top != lastAutoTop) resized();   // a strip gained or lost a plugin / send row
    }
    if (mainInserts->rowsWanted() != lastMainRows) { lastMainRows = mainInserts->rowsWanted(); resized(); }
    mainInserts->repaint();
}

// ------------------------------------------------------------------ page

MixerPage::MixerPage (EngineHost& h, ProjectDocument& d, SessionController& sc, juce::PropertiesFile& s)
    : host (h), doc (d), session (sc), settings (s), meterL (h.engine.outputMeterL), meterR (h.engine.outputMeterR)
{
    RackView::genericPanels = settings.getBoolValue ("genericPluginPanels", true);
    GenericPanelStyle::store() = &settings;
    GenericPanelStyle::live().load (settings);
    setupFader (fader);
    fader.onValueChange = [this] {
        const double db = fader.getValue();
        host.engine.masterGain = db <= -59.95 ? 0.0f : juce::Decibels::decibelsToGain ((float) db);
        settings.setValue ("mainOutDb", db);
    };
    fader.setTooltip ("Main output level (monitoring level; not part of exports)");
    fader.setValue (settings.getDoubleValue ("mainOutDb", 0.0), juce::sendNotificationSync);
    addAndMakeVisible (fader);
    setupMasterOutButton (masterOutButton, host, session, settings);
    addAndMakeVisible (masterOutButton);
    addAndMakeVisible (meterL);
    addAndMakeVisible (meterR);

    viewport.setViewedComponent (&stripHolder, false);
    viewport.setScrollBarsShown (false, true);
    addAndMakeVisible (viewport);

    emptyLabel.setText ("No tracks yet. Click \"+ Track\" (or add tracks in the Editor) and they appear here as channel strips.", juce::dontSendNotification);
    // the + Track button lives in the main window's top bar, next to the logo
    styleLabel (emptyLabel, 14.0f);
    emptyLabel.setJustificationType (juce::Justification::centred);
    addChildComponent (emptyLabel);
    session.selectionChanged.addChangeListener (this);
    session.onBuiltInInsertAdded = [this] (juce::ValueTree t, int slot) {
        if (! isShowing()) return false;   // another page added it: the plugin opens in its own window
        for (auto* rk : racks)
            if (rk->getTrack() == t) { rk->expand (slot); return true; }
        return false;
    };
    session.onPluginLoadedExpand = [this] (juce::ValueTree t, int slot) {
        if (! isShowing()) return false;
        for (auto* rk : racks)
            if (rk->getTrack() == t) return rk->expandIfPanel (slot);   // a third-party plugin opens as its knob panel
        return false;
    };
    rebind();
}

MixerPage::~MixerPage()
{
    session.onPluginLoadedExpand = nullptr;
    session.onBuiltInInsertAdded = nullptr;
    session.selectionChanged.removeChangeListener (this);
    tracksNode.removeListener (this);
}

void MixerPage::rebind()
{
    tracksNode.removeListener (this);
    tracksNode = doc.tracks();
    tracksNode.addListener (this);
    masterInserts = std::make_unique<InsertList> (session, project::masterNode (doc.tree()));
    masterInserts->setTooltip ("Plugins on the master bus (they process the whole mix, and are in exports). "
                               "Click a plugin to open it, right-click for more.");
    masterInsertView.setViewedComponent (masterInserts.get(), false);
    masterInsertView.setScrollBarsShown (true, false);
    masterInsertView.setScrollBarThickness (6);
    addAndMakeVisible (masterInsertView);
    rebuild();
}

void MixerPage::rebuild()
{
    std::vector<std::pair<juce::ValueTree, juce::ValueTree>> open;   // track -> its expanded plugin, kept over the rebuild
    for (auto* r : racks) if (r->getExpandedNode().isValid()) open.emplace_back (r->getTrack(), r->getExpandedNode());
    grips.clear();
    racks.clear();
    strips.clear();
    int i = 0;
    for (auto t : tracksNode)
    {
        if (! t.hasType (ids::TRACK) || i >= maxTracks) continue;
        const int slot = i++;
        if (isFolder (t)) continue;   // folders only organise the arrange view
        auto* s = strips.add (new ChannelStrip (doc, host, session, t, slot));
        s->setShowDrive (true);
        stripHolder.addAndMakeVisible (s);
        auto* rk = racks.add (new RackView (session, t));
        for (auto& o : open) if (o.first == t) rk->restoreExpanded (o.second);
        stripHolder.addAndMakeVisible (rk);
        stripHolder.addAndMakeVisible (grips.add (new WidthGrip (*this, t)));
    }
    stripHolder.addChildComponent (rackDivider);
    for (auto* g : grips) g->toFront (false);
    emptyLabel.setVisible (strips.isEmpty());
    resized();
}

void MixerPage::timerCallback()
{
    meterL.tick();
    meterR.tick();
    if ((++syncTick & 15) == 0 && ! fader.isMouseButtonDown())   // the editor's pop-up mixer may have moved it (twice a second)
    {
        const double db = settings.getDoubleValue ("mainOutDb", 0.0);
        if (std::abs (db - fader.getValue()) > 0.01) fader.setValue (db, juce::dontSendNotification);
    }
    {
        const int top = autoFaderTop();
        if (top != lastAutoTop) { lastAutoTop = top; resized(); }   // a strip gained or lost a plugin / send row
    }
    if (masterInserts != nullptr)
    {
        if (masterInserts->rowsWanted() != masterRows) resized();
        masterInserts->repaint();
    }
    for (auto* s : strips)
        s->tick();
    for (auto* r : racks)
        r->tick();
}

void MixerPage::paint (juce::Graphics& g)
{
    g.fillAll (palette::bg);
    drawSectionPanel (g, masterBox, "Main out");
    g.setFont (uiFont (10.0f));
    for (int db : { 6, 0, -6, -12, -18, -24, -36, -60 })   // at the fader's own positions
    {
        const int y = fader.getY() + juce::roundToInt (fader.getPositionOfValue ((double) db));
        g.setColour (db == 0 ? palette::text : palette::textDim);
        g.drawText (db > 0 ? "+" + juce::String (db) : juce::String (db), scale.getX(), y - 6, scale.getWidth(), 12, juce::Justification::centredRight);
    }
}

void MixerPage::resized()
{
    auto r = getLocalBounds().reduced (16);
    masterBox = r.removeFromRight (150);
    r.removeFromRight (12);
    viewport.setBounds (r);
    emptyLabel.setBounds (r);
    int totalW = 0;
    for (auto* st : strips) totalW += widthOf (st->getTrack());
    stripHolder.setSize (juce::jmax (r.getWidth(), totalW), r.getHeight() - viewport.getScrollBarThickness());
    // the racks take the top of the strip area (their height is draggable); the strips below keep room for a fader
    rackH = juce::jlimit (60, juce::jmax (60, stripHolder.getHeight() - rackBarH - 360), settings.getIntValue ("mixerRackH", 588));
    const int stripH = stripHolder.getHeight() - stripTop();
    faderTop = juce::jmax (150, autoFaderTop());
    faderTop = juce::jmin (faderTop, juce::jmax (150, stripH - 140));   // a fader is always at least ~140 px long
    for (auto* st : strips) st->alignTop = faderTop;
    int x = 0;
    for (int i = 0; i < strips.size(); ++i)
    {
        const int w = widthOf (strips[i]->getTrack());
        strips[i]->setBounds (x, stripTop(), w, stripH);
        strips[i]->resized();
        if (i < racks.size()) racks[i]->setBounds (x + 4, 0, w - 8, rackH);
        if (i < grips.size()) grips[i]->setBounds (x + w - 5, 0, 6, stripHolder.getHeight());
        x += w;
    }
    rackDivider.setBounds (0, rackH, x, rackBarH);
    rackDivider.setVisible (! strips.isEmpty());
    for (auto* g : grips) g->toFront (false);

    auto s = masterBox.reduced (12).withTrimmedTop (24).withTrimmedBottom (8);
    masterOutButton.setBounds (s.removeFromTop (20));
    s.removeFromTop (6);
    if (masterInserts != nullptr)
    {
        masterRows = masterInserts->rowsWanted();
        const int want = masterRows * InsertList::rowHeight, room = juce::jmax (InsertList::rowHeight, s.getHeight() - 220);
        masterInsertView.setBounds (s.removeFromTop (juce::jmin (InsertList::visibleRows * InsertList::rowHeight, room)));   // fixed height: plugins never move the fader
        masterInserts->setSize (masterInsertView.getWidth() - (want > masterInsertView.getHeight() ? masterInsertView.getScrollBarThickness() + 1 : 0), juce::jmax (want, masterInsertView.getHeight()));
        s.removeFromTop (8);
    }
    auto meters = s.removeFromRight (34);
    scale = s.removeFromRight (28);
    fader.setBounds (s);
    // meters along the fader's travel (+6 at the top, -60 at the bottom), 7 px above for the clip LED
    const int mTop = fader.getY() + juce::roundToInt (fader.getPositionOfValue (6.0)) - 7;
    const int mBottom = fader.getY() + juce::roundToInt (fader.getPositionOfValue (-60.0));
    meterL.setBounds (meters.getX(), mTop, 15, mBottom - mTop);
    meterR.setBounds (meters.getX() + 19, mTop, 15, mBottom - mTop);
}
} // namespace ff
