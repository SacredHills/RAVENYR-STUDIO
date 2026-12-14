#include "SettingsPage.h"
#include "MixerPage.h"

namespace ff
{
namespace
{
/** The colour chooser in a pop-up: reports every change as it is made. */
class ColourPopup final : public juce::ColourSelector, private juce::ChangeListener
{
public:
    ColourPopup (juce::Colour start, std::function<void (juce::Colour)> cb)
        : juce::ColourSelector (juce::ColourSelector::showColourAtTop | juce::ColourSelector::showSliders | juce::ColourSelector::showColourspace),
          onPick (std::move (cb))
    {
        setCurrentColour (start, juce::dontSendNotification);
        setSize (280, 320);
        addChangeListener (this);
    }
    ~ColourPopup() override { removeChangeListener (this); }
private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override { onPick (getCurrentColour()); }
    std::function<void (juce::Colour)> onPick;
};
} // namespace

void SettingsPage::pickColour (juce::TextButton& button, juce::Colour& target)
{
    auto popup = std::make_unique<ColourPopup> (target, [this, &target] (juce::Colour c) { target = c; styleChanged(); });
    juce::CallOutBox::launchAsynchronously (std::move (popup), button.getScreenBounds(), nullptr);
}

void SettingsPage::styleChanged()
{
    auto& st = GenericPanelStyle::live();
    ++GenericPanelStyle::version();
    st.save (settings);
    plateButton.setColour (juce::TextButton::buttonColourId, st.plate);
    knobButton.setColour (juce::TextButton::buttonColourId, st.knob);
    inkButton.setColour (juce::TextButton::buttonColourId, st.ink);
    textButton.setColour (juce::TextButton::buttonColourId, st.text);
    for (auto* b : { &plateButton, &knobButton, &inkButton, &textButton })
    {
        const auto c = b->findColour (juce::TextButton::buttonColourId);
        const auto fg = c.getPerceivedBrightness() > 0.5f ? juce::Colours::black : juce::Colours::white;
        b->setColour (juce::TextButton::textColourOffId, fg);
        b->setColour (juce::TextButton::textColourOnId, fg);
        b->repaint();
    }
}
SettingsPage::SettingsPage (EngineHost& h, ProjectDocument& d, juce::PropertiesFile& s)
    : host (h), doc (d), settings (s),
      selector (h.deviceManager, 0, 32, 0, 32, true, true, false, false)
{
    selector.setSize (560, 600);
    selectorViewport.setViewedComponent (&selector, false);
    selectorViewport.setScrollBarsShown (true, false);
    addAndMakeVisible (selectorViewport);

    autosaveLabel.setText ("Autosave", juce::dontSendNotification);
    backupsLabel.setText ("Backups kept per project", juce::dontSendNotification);
    logLabel.setText ("Logs: " + juce::FileLogger::getSystemLogFileFolder().getChildFile ("RAVENYR").getFullPathName(),
                      juce::dontSendNotification);
    for (auto* l : { &autosaveLabel, &backupsLabel, &logLabel })
    {
        styleLabel (*l, 13.0f);
        addAndMakeVisible (l);
    }

    const std::pair<int, const char*> opts[] = { { 0, "Off" }, { 30, "Every 30 seconds" }, { 60, "Every minute" },
                                                 { 120, "Every 2 minutes" }, { 300, "Every 5 minutes" }, { 600, "Every 10 minutes" } };
    for (auto& [secs, name] : opts)
        autosaveCombo.addItem (name, secs + 1);
    autosaveCombo.setSelectedId (doc.getAutosaveIntervalSeconds() + 1, juce::dontSendNotification);
    autosaveCombo.onChange = [this] { doc.setAutosaveIntervalSeconds (autosaveCombo.getSelectedId() - 1); };
    addAndMakeVisible (autosaveCombo);

    backupsSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    backupsSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 50, 22);
    backupsSlider.setRange (0, 50, 1);
    backupsSlider.setValue (settings.getIntValue ("backupsToKeep", 10), juce::dontSendNotification);
    backupsSlider.onValueChange = [this] { settings.setValue ("backupsToKeep", (int) backupsSlider.getValue()); };
    addAndMakeVisible (backupsSlider);

    revealLogs.onClick = [] {
        auto dir = juce::FileLogger::getSystemLogFileFolder().getChildFile ("RAVENYR");
        dir.createDirectory();
        dir.revealToUser();
    };
    addAndMakeVisible (revealLogs);

    genericPanelToggle.setToggleState (settings.getBoolValue ("genericPluginPanels", true), juce::dontSendNotification);
    genericPanelToggle.onClick = [this] {
        const bool on = genericPanelToggle.getToggleState();
        settings.setValue ("genericPluginPanels", on);
        RackView::genericPanels = on;   // the racks pick it up on their next refresh
    };
    addAndMakeVisible (genericPanelToggle);

    auto& st = GenericPanelStyle::live();
    st.load (settings);   // (this page may be built before the mixer page is)
    styleLabel (looksLabel, 12.0f);
    looksLabel.setText ("Look of those panels", juce::dontSendNotification);
    styleLabel (presetLabel, 12.0f);
    presetLabel.setText ("Preset", juce::dontSendNotification);
    styleLabel (textureLabel, 12.0f);
    textureLabel.setText ("Texture", juce::dontSendNotification);
    for (auto* l : { &looksLabel, &presetLabel, &textureLabel }) addAndMakeVisible (*l);
    presetCombo.setTextWhenNothingSelected ("Custom");
    int id = 1;
    for (auto& p : GenericPanelStyle::presets()) presetCombo.addItem (p.name, id++);
    presetCombo.onChange = [this] {
        const int i = presetCombo.getSelectedId() - 1;
        if (i < 0 || i >= (int) GenericPanelStyle::presets().size()) return;
        GenericPanelStyle::live().apply (GenericPanelStyle::presets()[(size_t) i]);
        styleChanged();
    };
    textureCombo.addItem ("Brushed metal", 1);
    textureCombo.addItem ("Fine grain", 2);
    textureCombo.addItem ("Flat", 3);
    textureCombo.setSelectedId (st.texture + 1, juce::dontSendNotification);
    textureCombo.onChange = [this] { GenericPanelStyle::live().texture = textureCombo.getSelectedId() - 1; styleChanged(); };
    plateButton.onClick = [this] { pickColour (plateButton, GenericPanelStyle::live().plate); };
    knobButton.onClick = [this] { pickColour (knobButton, GenericPanelStyle::live().knob); };
    inkButton.onClick = [this] { pickColour (inkButton, GenericPanelStyle::live().ink); };
    textButton.onClick = [this] { pickColour (textButton, GenericPanelStyle::live().text); };
    resetLooks.onClick = [this] {
        GenericPanelStyle::live() = GenericPanelStyle();
        textureCombo.setSelectedId (1, juce::dontSendNotification);
        presetCombo.setSelectedId (0, juce::dontSendNotification);
        styleChanged();
    };
    for (auto* c : { (juce::Component*) &presetCombo, (juce::Component*) &textureCombo, (juce::Component*) &plateButton, (juce::Component*) &knobButton,
                     (juce::Component*) &inkButton, (juce::Component*) &textButton, (juce::Component*) &resetLooks })
        addAndMakeVisible (*c);
    styleChanged();

    mcpToggle.setToggleState (settings.getBoolValue ("mcpEnabled", false), juce::dontSendNotification);
    mcpToggle.onClick = [this] {
        const bool on = mcpToggle.getToggleState();
        settings.setValue ("mcpEnabled", on);
        if (onMcpToggled) mcpStatus.setText (onMcpToggled (on), juce::dontSendNotification);
    };
    addAndMakeVisible (mcpToggle);
    styleLabel (mcpStatus, 12.0f);
    mcpStatus.setMinimumHorizontalScale (1.0f);
    addAndMakeVisible (mcpStatus);

    for (auto* b : { &generalTab, &pluginsTab })
    {
        b->setClickingTogglesState (false);
        b->setColour (juce::TextButton::buttonOnColourId, palette::accent);
        b->setColour (juce::TextButton::textColourOnId, palette::onAccent);
        addAndMakeVisible (b);
    }
    generalTab.onClick = [this] { showTab (0); };
    pluginsTab.onClick = [this] { showTab (1); };
    showTab (0);
}

void SettingsPage::setPluginPanel (std::unique_ptr<juce::Component> p)
{
    pluginPanel = std::move (p);
    if (pluginPanel != nullptr) addChildComponent (*pluginPanel);
    showTab (tab);
}

void SettingsPage::showTab (int t)
{
    tab = t;
    generalTab.setToggleState (tab == 0, juce::dontSendNotification);
    pluginsTab.setToggleState (tab == 1, juce::dontSendNotification);
    for (juce::Component* c : { (juce::Component*) &selectorViewport, (juce::Component*) &autosaveLabel, (juce::Component*) &backupsLabel,
                                (juce::Component*) &logLabel, (juce::Component*) &autosaveCombo, (juce::Component*) &backupsSlider,
                                (juce::Component*) &revealLogs, (juce::Component*) &genericPanelToggle, (juce::Component*) &looksLabel, (juce::Component*) &presetLabel, (juce::Component*) &textureLabel, (juce::Component*) &presetCombo, (juce::Component*) &textureCombo, (juce::Component*) &plateButton, (juce::Component*) &knobButton, (juce::Component*) &inkButton, (juce::Component*) &textButton, (juce::Component*) &resetLooks, (juce::Component*) &mcpToggle, (juce::Component*) &mcpStatus })
        c->setVisible (tab == 0);
    if (pluginPanel != nullptr) pluginPanel->setVisible (tab == 1);
    resized();
    repaint();
}

void SettingsPage::paint (juce::Graphics& g)
{
    g.fillAll (palette::bg);
    if (welcome)
    {
        g.setColour (palette::accentDim.withAlpha (0.35f));
        g.fillRoundedRectangle (welcomeBox.toFloat(), 6.0f);
        g.setColour (palette::accent);
        g.setFont (uiFont (16.0f, true));
        auto w = welcomeBox.reduced (16, 10);
        g.drawText ("Welcome to RAVENYR", w.removeFromTop (24), juce::Justification::centredLeft);
        g.setColour (palette::text);
        g.setFont (uiFont (13.5f));
        g.drawFittedText ("Pick your audio interface, enable the input your guitar is plugged into, and choose a buffer size "
                          "(128-256 samples is a good start). Then click the tuner display at the top and play a string: the input meter "
                          "and tuner confirm your signal is arriving.", w, juce::Justification::topLeft, 3);
    }
    if (tab == 0)
    {
        drawSectionPanel (g, audioBox, "Audio & MIDI devices");
        drawSectionPanel (g, appBox, "Projects");
        drawSectionPanel (g, looksBox, "Third-party plugin panels");
    }
    else if (pluginPanel != nullptr)
        drawSectionPanel (g, pluginPanel->getBounds().expanded (8).withTrimmedTop (-24), "Plugins: folders to scan, your plugins, disabled plugins");
}

void SettingsPage::resized()
{
    auto r = getLocalBounds().reduced (16);
    if (welcome)
    {
        welcomeBox = r.removeFromTop (84);
        r.removeFromTop (12);
    }
    auto tabs = r.removeFromTop (30);
    generalTab.setBounds (tabs.removeFromLeft (150));
    tabs.removeFromLeft (6);
    pluginsTab.setBounds (tabs.removeFromLeft (110));
    r.removeFromTop (12);
    if (pluginPanel != nullptr) pluginPanel->setBounds (r.reduced (8).withTrimmedTop (24));
    audioBox = r.removeFromLeft (juce::jmin (640, r.getWidth() * 3 / 5));
    r.removeFromLeft (16);
    appBox = r.removeFromTop (360);
    r.removeFromTop (12);
    looksBox = r.removeFromTop (190);

    auto a = audioBox.reduced (8).withTrimmedTop (24);
    selectorViewport.setBounds (a);
    selector.setSize (a.getWidth() - selectorViewport.getScrollBarThickness(), juce::jmax (a.getHeight(), 560));

    auto p = appBox.reduced (14).withTrimmedTop (22);
    autosaveLabel.setBounds (p.removeFromTop (20));
    autosaveCombo.setBounds (p.removeFromTop (28).withWidth (240));
    p.removeFromTop (10);
    backupsLabel.setBounds (p.removeFromTop (20));
    backupsSlider.setBounds (p.removeFromTop (28).withWidth (300));
    p.removeFromTop (10);
    logLabel.setBounds (p.removeFromTop (36));
    revealLogs.setBounds (p.removeFromTop (28).withWidth (160));
    p.removeFromTop (16);
    mcpToggle.setBounds (p.removeFromTop (26));
    mcpStatus.setBounds (p.removeFromTop (60));

    auto q = looksBox.reduced (14).withTrimmedTop (22);
    genericPanelToggle.setBounds (q.removeFromTop (26));
    q.removeFromTop (8);
    auto row1 = q.removeFromTop (28);
    presetLabel.setBounds (row1.removeFromLeft (50));
    presetCombo.setBounds (row1.removeFromLeft (160));
    row1.removeFromLeft (16);
    textureLabel.setBounds (row1.removeFromLeft (52));
    textureCombo.setBounds (row1.removeFromLeft (140));
    q.removeFromTop (8);
    looksLabel.setBounds (q.removeFromTop (18));
    auto row2 = q.removeFromTop (30);
    for (auto* b : { &plateButton, &knobButton, &inkButton, &textButton })
    {
        b->setBounds (row2.removeFromLeft (84));
        row2.removeFromLeft (6);
    }
    resetLooks.setBounds (row2.removeFromLeft (64).translated (10, 0));
}
} // namespace ff
