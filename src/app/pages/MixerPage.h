#pragma once
#include "../StudioLookAndFeel.h"
#include "engine/fx/ScrollSafeSlider.h"
#include "../EngineHost.h"
#include "../ProjectDocument.h"
#include "../SessionController.h"
#include "../Widgets.h"
#include "engine/fx/BuiltinPlugins.h"

namespace ff
{
/** A strip's insert plugins: one row per plugin (click: plugin window, right-click: bypass / move / replace / remove)
    and a "+ Plugin" row. */
class InsertList : public juce::Component, public juce::SettableTooltipClient, public juce::DragAndDropTarget
{
public:
    InsertList (SessionController& s, juce::ValueTree t) : session (s), track (t) {}
    int rowsWanted() const;
    bool showAddRow = true;   // the editor mixer has a + button on the strip's top instead
    static constexpr int rowHeight = 20;
    static constexpr int visibleRows = 4;
    static constexpr int maxRows = 8;   // a strip's plugin list grows with its plugins up to this many rows, then scrolls
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    // drag a plugin onto another track (copies it with its settings) or up / down in this list (moves it)
    bool isInterestedInDragSource (const SourceDetails&) override;
    void itemDragMove (const SourceDetails& d) override { if (d.description.toString().startsWith ("ffamp|")) return; dropRow = juce::jlimit (0, rig::numInserts (track), (d.localPosition.y + rowHeight / 2) / rowHeight - ampRows()); repaint(); }
    void itemDragExit (const SourceDetails&) override { dropRow = -1; repaint(); }
    void itemDropped (const SourceDetails&) override;
    juce::ValueTree getTrack() const { return track; }
private:
    SessionController& session;
    juce::ValueTree track;
    bool dragging = false;
    int dropRow = -1;
    bool onBypassButton (int x) const { return x > getWidth() - 18; }
    int ampRows() const;   // 1 when the track has a NAM amp (shown first)
};

/** The rack on top of a mixer strip: one slot per plugin on the track (plus its NAM amp). Slots are collapsed rows
    (name, bypass LED); a built-in plugin expands in place into its compact panel, one at a time, filling the rack.
    Other plugins open their own window (the arrow). The last row adds a plugin. */
class RackView : public juce::Component, public juce::DragAndDropTarget, private juce::ValueTree::Listener,
                 private juce::ChangeListener, private juce::AsyncUpdater
{
public:
    RackView (SessionController& s, juce::ValueTree t);
    ~RackView() override;
    static constexpr int slotH = 26;
    static inline bool genericPanels = true;   // third-party plugins expand into a knob panel built from their parameters (Settings)
    void resized() override;
    void paint (juce::Graphics&) override;
    void tick();   // the mixer's timer: follows plugins being added / removed / loading
    juce::ValueTree getTrack() const { return track; }
    juce::ValueTree getExpandedNode() const { return expandedNode; }
    void restoreExpanded (juce::ValueTree n) { expandedNode = n; signature = {}; }   // after the mixer rebuilds its strips
    bool expandIfPanel (int slot) { if (! hasPanel (slot)) return false; expand (slot); return true; }   // false: this plugin has nothing to show here
    void expand (int slot) { expandedNode = rig::insertNode (track, slot); signature = {}; tick(); }
    bool isInterestedInDragSource (const SourceDetails& d) override;
    void itemDragMove (const SourceDetails& d) override;
    void itemDragExit (const SourceDetails&) override { dropRow = -1; content.repaint(); }
    void itemDropped (const SourceDetails& d) override;

private:
    // refresh at once when this track's plugins change or finish loading (the mixer's timer is only a backstop)
    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override { triggerAsyncUpdate(); }
    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override { triggerAsyncUpdate(); }
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override { triggerAsyncUpdate(); }
    void valueTreeChildOrderChanged (juce::ValueTree&, int, int) override { triggerAsyncUpdate(); }
    void changeListenerCallback (juce::ChangeBroadcaster*) override { triggerAsyncUpdate(); }
    void handleAsyncUpdate() override { tick(); }
    struct Row { int kind, index, y; };   // kind: 0 NAM amp, 1 plugin, 2 "+ Add plugin"
    struct Content final : public juce::Component
    {
        explicit Content (RackView& o) : owner (o) {}
        void paint (juce::Graphics& g) override { owner.paintContent (g); }
        void mouseDown (const juce::MouseEvent& e) override { owner.dragging = false; (void) e; }
        void mouseDrag (const juce::MouseEvent& e) override { owner.contentDrag (e); }
        void mouseUp (const juce::MouseEvent& e) override { owner.contentUp (e); }
        RackView& owner;
    };
    SessionController& session;
    juce::ValueTree track;
    juce::TextButton addButton { "+" }, presetButton { juce::String (juce::CharPointer_UTF8 ("\xe2\x96\xbe")) };   // always on top of the rack: add a plugin, track presets
    static constexpr int headerH = 18;   // skinny: the buttons are always there
    juce::Viewport vp;
    Content content { *this };
    std::vector<Row> rows;
    juce::Rectangle<int> panelArea;
    std::shared_ptr<juce::AudioPluginInstance> panelPlugin;   // declared before the panel: outlives it
    std::unique_ptr<juce::Component> panel;
    int expanded = -1, dropRow = -1;   // expanded: index of expandedNode (the slot follows its plugin when slots move)
    juce::ValueTree expandedNode;
    bool knownReady = false;
    std::vector<juce::ValueTree> knownInserts;   // to spot newly added built-ins and expand them
    bool dragging = false;
    juce::String signature;
    void rebuild();
    juce::String makeSignature() const;
    bool isBuiltIn (int index) const;
    bool hasPanel (int index) const;   // a built-in's own panel, or the generic knob panel of a loaded third-party plugin
    const Row* rowAt (int y) const;
    void paintContent (juce::Graphics&);
    void contentDrag (const juce::MouseEvent&);
    void contentUp (const juce::MouseEvent&);
    void drawRowHeader (juce::Graphics&, const Row&, int w);
};

/** A strip's sends (drag up / down for the level, click for options) and its output (click to route). */
class RouteList : public juce::Component, public juce::SettableTooltipClient
{
public:
    RouteList (SessionController& s, ProjectDocument& d, juce::ValueTree t) : session (s), doc (d), track (t) {}
    int rowsWanted() const;
    /** all: the sends, then the output; sends: only the sends (the editor mixer lists them under the plugins, in the scrolling list); output: only the output. */
    enum class Part { all, sends, output };
    Part part = Part::all;
    int sendCount() const;
    bool isSendRow (int row) const { return part == Part::sends ? row < sendCount() : part == Part::output ? false : row < sendCount(); }
    static constexpr int rowHeight = 20;
    static constexpr int visibleRows = 4;   // the plugin area of a strip is this tall whatever the plugin count (more scroll)
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
private:
    SessionController& session;
    ProjectDocument& doc;
    juce::ValueTree track;
    juce::ValueTree dragSend;
    double dragStartLevel = 0.0;
    bool dragged = false;
    juce::ValueTree sendAt (int row) const;
};

/** One mixer channel strip bound to a TRACK node; meter reads the engine's track meter. */
class ChannelStrip : public juce::Component, private juce::ValueTree::Listener, private juce::ChangeListener,
                     public juce::DragAndDropTarget
{
public:
    bool isInterestedInDragSource (const SourceDetails& d) override
    {
        return d.description.toString().startsWith ("fftrack|") || insertList.isInterestedInDragSource (d);
    }
    void itemDropped (const SourceDetails& d) override;
    void itemDragMove (const SourceDetails& d) override;
    void itemDragExit (const SourceDetails&) override { if (dropSide != 0) { dropSide = 0; repaint(); } }
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    ChannelStrip (ProjectDocument&, EngineHost&, SessionController&, juce::ValueTree track, int slot);
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    ~ChannelStrip() override;
    void rename() { nameLabel.showEditor(); }
    juce::ValueTree getTrack() const { return track; }
    void paint (juce::Graphics&) override;
    void resized() override;
    void tick();
    static constexpr int minFaderRoom = 130;   // from the fader's top to the strip's bottom: the fader, its value box and the name
    static constexpr int width = 168;   // wide enough for a rack slot (rack 168 x 588 = 2:7)
    int wantedFaderTop() const;
    int shownInsertRows() const;
    /** Rows the plugin list would have without a manual size; the tallest of all strips is as far as the bar can go (more would only be empty space). */
    int autoInsertRows() const { return showInserts ? juce::jlimit (0, InsertList::maxRows, insertList.rowsWanted()) : 0; }
    static constexpr int maxSendRows = 2;   // the sends' own scrolling list under the plugins is at most this tall
    int ownSendRows() const { return juce::jmin (8, sendList.rowsWanted()); }
    /** Every strip reserves the room of the strip with the most sends, so the bars, outputs and faders line up. */
    static inline int tallestSends = 0;
    int shownSendRows() const { return 0; }   // the editor mixer has the FX button's window instead
    static constexpr int gripThickness = 4;   // the resize bars are as skinny as they can be and still be grabbed
    static inline int tallestList = 0;
    /** Where the fader would start with an empty plugin list. */
    int minFaderTop() const { return wantedFaderTop() - shownInsertRows() * InsertList::rowHeight - (shownInsertRows() > 0 ? 2 : 0); }
    int insertGripHeight() const { return showInserts ? gripThickness : 0; }
    /** The pop-up mixer shows the plugin list on the strip (the mixer page has the rack for that). */
    void setShowInserts (bool b) { showInserts = b; sendView.setVisible (false); insertList.showAddRow = ! b; if (b) addAndMakeVisible (insertView); else removeChildComponent (&insertView); resized(); }
    /** The Mixer page's strips have a Drive (saturation) knob with a meter above it; the pop-up mixer does not. */
    void setShowDrive (bool b) { showDrive = b; drive.setVisible (b); vuMode.setVisible (b); resized(); }
    static constexpr int driveHeight = 62;   // the VU meter (48) and the knobs' labels (14); the knobs follow
    int dropSide = 0;   // -1 / +1: a dragged track will land before / after this strip
    int alignTop = 0;   // set by the mixer: the lowest fader top of all strips
    /** Plugin rows every strip shows when the user has dragged the bar above the faders (-1: as many as the strip has plugins). */
    static inline int manualInsertRows = -1;
    static inline juce::PropertiesFile* sharedSettings = nullptr;

private:
    bool showInserts = false, showDrive = false;
    ProjectDocument& doc;
    EngineHost& host;
    SessionController& session;
    juce::ValueTree track;
    int slot;
    /** Touching anything on the strip (fader, pan, buttons...) selects its track, as clicking the background does. */
    struct SelectOnTouch : juce::MouseListener
    {
        SelectOnTouch (SessionController& s, juce::ValueTree t) : session (s), track (t) {}
        void mouseDown (const juce::MouseEvent& e) override { if (! e.mods.isPopupMenu() && ! session.isTrackSelected (track)) { session.markMixerSelect(); session.clickTrack (track, {}); } }
        SessionController& session;
        juce::ValueTree track;
    } selectOnTouch { session, track };
    /** Over the whole strip, but it only takes clicks while Shift / Ctrl / Cmd is held: those select the track (extend or toggle the
        selection) wherever on the strip you click, instead of reaching the fader, pan, buttons and lists underneath. */
    struct ModifierSelect : juce::Component
    {
        explicit ModifierSelect (ChannelStrip& o) : owner (o) { setInterceptsMouseClicks (true, false); }
        bool hitTest (int, int) override
        {
            const auto m = juce::ModifierKeys::getCurrentModifiersRealtime();
            return m.isShiftDown() || m.isCtrlDown() || m.isCommandDown();
        }
        void mouseDown (const juce::MouseEvent& e) override { owner.mouseDown (e.getEventRelativeTo (&owner)); }
        ChannelStrip& owner;
    } modifierSelect { *this };
    /** The fader only takes clicks near its track; the empty space beside it belongs to the strip (so a click there selects it). */
    struct StripFader : ScrollSafeSlider
    {
        bool hitTest (int x, int y) override { return std::abs (x - getWidth() / 2) <= 18 && ScrollSafeSlider::hitTest (x, y); }
    };
    StripFader fader;
    ScrollSafeSlider pan, drive;
    float driveLevel = 0.0f;   // how much the Drive changes the level (dB, 0 or negative), smoothed for the meter
    juce::Rectangle<int> driveMeterArea() const { return { 14, 44 + 2, getWidth() - 28, 44 }; }
    juce::Rectangle<int> driveLabelArea, panLabelArea;
    juce::TextButton vuMode { "DRV" };   // the dial shows the Drive's work (DRV) or the whole track's level (TRK)
    float vuTrackLevel = -60.0f;
    void showDriveMenu();
    juce::TextButton mute { "M" }, solo { "S" }, arm { "R" };
    ContextButton ampButton { "NAM AMP" };   // instrument tracks: the instrument (right-click: change / remove)
    MonitorButton mon;
    PowerButton ampPower;
    juce::Label nameLabel;
    juce::TextButton fxButton { "FX" };   // editor mixer: opens the window with this track's send levels
    juce::TextButton addPluginButton { "+" }, presetButton { juce::String (juce::CharPointer_UTF8 ("\xe2\x96\xbe")) };   // where the name used to be: add a plugin, track presets
    /** The bar above the fader: drag it to give the plugin list more or less room (all strips follow), double-click for automatic. */
    struct InsertGrip : juce::Component, juce::SettableTooltipClient
    {
        explicit InsertGrip (ChannelStrip& o) : owner (o) { setMouseCursor (juce::MouseCursor::UpDownResizeCursor); setTooltip ("Drag to resize the plugin list (double-click: automatic)"); }
        void paint (juce::Graphics& g) override;
        void mouseDown (const juce::MouseEvent& e) override;
        void mouseDrag (const juce::MouseEvent& e) override;
        void mouseDoubleClick (const juce::MouseEvent&) override;
        void mouseEnter (const juce::MouseEvent&) override { repaint(); }
        void mouseExit (const juce::MouseEvent&) override { repaint(); }
        ChannelStrip& owner;
        int startRows = 1, startY = 0;
    } insertGrip { *this };   // the plugin list's edge, above the sends
    InsertList insertList { session, track };
    /** The plugin list's scroll bar: JUCE draws no thumb when the bar is shorter than its minimum thumb size, which is what a list
        dragged up to two rows is, so this look has a small minimum. */
    struct SlimScrollbars final : StudioLookAndFeel { int getMinimumScrollbarThumbSize (juce::ScrollBar&) override { return 8; } } slimScrollbars;
    juce::Viewport insertView;   // the plugin list scrolls when there are more plugins than room
    RouteList routeList { session, doc, track };
    RouteList sendList { session, doc, track };   // the editor mixer: the sends, in their own scrolling list under the plugins
    juce::Viewport sendView;
    void showMenu();
    bool trackDragging = false;
    bool pendingCollapse = false;   // a plain click on one of several selected strips keeps them all, so they can be dragged together
    /** Dragging from a button moves the track (a button has nothing to drag), like dragging the strip's background. */
    struct DragForward : juce::MouseListener
    {
        explicit DragForward (ChannelStrip& o) : owner (o) {}
        void mouseDrag (const juce::MouseEvent& e) override { owner.mouseDrag (e.getEventRelativeTo (&owner)); }
        void mouseUp (const juce::MouseEvent& e) override { owner.mouseUp (e.getEventRelativeTo (&owner)); }
        ChannelStrip& owner;
    } dragForward { *this };
    float level = -100.0f, hold = -100.0f, levelL = -100.0f, holdL = -100.0f, levelR = -100.0f, holdR = -100.0f;
    int holdTicksL = 0, holdTicksR = 0;
    bool stereoMeter() const;
    int holdTicks = 0, clipTicks = 0;
    juce::uint32 clipSeen = 0;
    juce::Rectangle<int> meterArea() const;
    bool updating = false;
    double faderPrev = 0.0;
    void refresh();
    // clip edits do not concern the strip (a track can have hundreds of cuts moving at once)
    void valueTreePropertyChanged (juce::ValueTree& n, const juce::Identifier&) override { if (! timeline::isClipData (n)) { refresh(); resized(); } }
    void valueTreeChildAdded (juce::ValueTree& p, juce::ValueTree& c) override { if (! timeline::isClipData (c) && ! timeline::isClipData (p)) { refresh(); resized(); } }
    void valueTreeChildRemoved (juce::ValueTree& p, juce::ValueTree& c, int) override { if (! timeline::isClipData (c) && ! timeline::isClipData (p)) { refresh(); resized(); } }
    void changeListenerCallback (juce::ChangeBroadcaster*) override { insertList.repaint(); }
};

/** The pop-up mixer on the editor page: a channel strip per track with its fader, pan, mute / solo and plugin list
    (no rack), scrolling sideways. */
class MiniMixer : public juce::Component, public juce::DragAndDropContainer, private juce::Timer, private juce::ValueTree::Listener,
                  private juce::ChangeListener
{
public:
    MiniMixer (ProjectDocument&, EngineHost&, SessionController&, juce::PropertiesFile&);
    ~MiniMixer() override;
    void resized() override;
    void paint (juce::Graphics& g) override;
private:
    ProjectDocument& doc;
    EngineHost& host;
    SessionController& session;
    juce::PropertiesFile& settings;
    juce::Viewport view;
    juce::Component holder;
    juce::OwnedArray<ChannelStrip> strips;
    // the main output: fixed at the right, it does not scroll with the strips
    ScrollSafeSlider mainFader;
    juce::TextButton mainOutButton;   // which interface outputs the main out plays on
    MeterView mainMeterL, mainMeterR;
    std::unique_ptr<InsertList> mainInserts;
    juce::Viewport mainInsertView;
    static constexpr int mainW = 118;
    int lastMainRows = -1, syncTick = 0, lastAutoTop = -1;
    bool rebuildPending = false;
    void rebuild();
    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;   // a track was selected in the editor
    void valueTreeChildAdded (juce::ValueTree& p, juce::ValueTree& c) override { if (c.hasType (timeline::ids::TRACK) || p.hasType (timeline::ids::TRACK)) rebuildPending = true; }
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree& c, int) override { if (c.hasType (timeline::ids::TRACK)) rebuildPending = true; }
    void valueTreeChildOrderChanged (juce::ValueTree&, int, int) override { rebuildPending = true; }
};

/** Mixer: a channel strip per track plus the main output. */
class MixerPage : public juce::Component, public juce::DragAndDropContainer, private juce::Timer, private juce::ValueTree::Listener, private juce::ChangeListener
{
public:
    MixerPage (EngineHost&, ProjectDocument&, SessionController&, juce::PropertiesFile&);
    ~MixerPage() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    void rebind();

private:
    EngineHost& host;
    ProjectDocument& doc;
    SessionController& session;
    juce::PropertiesFile& settings;
    juce::ValueTree tracksNode;
    void changeListenerCallback (juce::ChangeBroadcaster*) override { for (auto* s : strips) s->repaint(); }
    juce::Viewport viewport;
    juce::Component stripHolder;
    juce::OwnedArray<ChannelStrip> strips;
    juce::OwnedArray<RackView> racks;   // one on top of each strip
    int rackH = 588;
    static constexpr int rackBarH = 12;
    int stripTop() const { return rackH + rackBarH; }
    /** The bar under all the racks: drag it to make every rack shorter or taller. Double-click: default height. */
    struct RackDivider final : public juce::Component
    {
        explicit RackDivider (MixerPage& p) : page (p) { setMouseCursor (juce::MouseCursor::UpDownResizeCursor); setRepaintsOnMouseActivity (true); }
        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override { startH = page.rackH; }
        void mouseDrag (const juce::MouseEvent& e) override { page.setRackHeight (startH + e.getDistanceFromDragStartY()); }
        void mouseDoubleClick (const juce::MouseEvent&) override { page.setRackHeight (588); }
        MixerPage& page;
        int startH = 0;
    } rackDivider { *this };
    void setRackHeight (int h);
    ScrollSafeSlider fader;
    juce::TextButton masterOutButton;   // which interface outputs the master plays on
    MeterView meterL, meterR;
    int syncTick = 0;
    juce::Rectangle<int> masterBox, scale;
    juce::Label emptyLabel;
    std::unique_ptr<InsertList> masterInserts;   // plugins on the master bus
    int masterRows = 0;
    int faderTop = 0, lastAutoTop = -1;
    static int widthOf (const juce::ValueTree& t);   // a strip's own width (drag its right edge)
    /** The handle on a strip's right edge: drag to widen or narrow that one strip; double-click for the standard width. */
    struct WidthGrip final : public juce::Component
    {
        WidthGrip (MixerPage& p, juce::ValueTree t) : page (p), track (t) { setMouseCursor (juce::MouseCursor::LeftRightResizeCursor); setRepaintsOnMouseActivity (true); }
        void paint (juce::Graphics& g) override { if (isMouseOverOrDragging()) { g.setColour (palette::accent.withAlpha (0.55f)); g.fillRoundedRectangle (getLocalBounds().toFloat().reduced (1.5f, 0.0f), 1.5f); } }
        void mouseDown (const juce::MouseEvent&) override { startW = MixerPage::widthOf (track); }
        void mouseDrag (const juce::MouseEvent& e) override;
        void mouseDoubleClick (const juce::MouseEvent&) override;
        MixerPage& page;
        juce::ValueTree track;
        int startW = 0;
    };
    juce::OwnedArray<WidthGrip> grips;
    juce::Viewport masterInsertView;

    int autoFaderTop() const;

    void rebuild();
    void timerCallback() override;
    void visibilityChanged() override { if (isShowing()) startTimerHz (30); else stopTimer(); }
    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree& c) override { if (c.hasType ("TRACK")) rebuild(); }
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree& c, int) override { if (c.hasType ("TRACK")) rebuild(); }
    void valueTreeChildOrderChanged (juce::ValueTree& p, int, int) override { if (p == tracksNode) rebuild(); }
};
} // namespace ff
