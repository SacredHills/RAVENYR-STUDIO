#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include "../EngineHost.h"
#include "../ProjectDocument.h"
#include "../Widgets.h"
#include "GenericPluginPanel.h"

namespace ff
{
/** Audio/MIDI device configuration and application preferences. */
class SettingsPage : public juce::Component
{
public:
    SettingsPage (EngineHost&, ProjectDocument&, juce::PropertiesFile&);
    void paint (juce::Graphics&) override;
    void resized() override;
    void setWelcomeVisible (bool shouldShow) { welcome = shouldShow; resized(); repaint(); }
    /** The Plugins part of the settings (folders to scan, the plugin list), from the plugin manager. */
    void setPluginPanel (std::unique_ptr<juce::Component>);
    void showTab (int tab);   // 0: audio & projects, 1: plugins
    /** The "AI assistant" switch: called with the new state, returns the line to show under it (the address to connect to, or why it could not start). */
    std::function<juce::String (bool)> onMcpToggled;
    void setMcpStatus (const juce::String& text) { mcpStatus.setText (text, juce::dontSendNotification); }

private:
    EngineHost& host;
    ProjectDocument& doc;
    juce::PropertiesFile& settings;
    juce::AudioDeviceSelectorComponent selector;
    juce::Viewport selectorViewport;
    juce::Label autosaveLabel, backupsLabel, logLabel;
    juce::ComboBox autosaveCombo;
    juce::Slider backupsSlider;
    juce::TextButton revealLogs { "Show log folder" };
    juce::ToggleButton mcpToggle { "Let an AI assistant use this project (MCP server)" };
    juce::ToggleButton genericPanelToggle { "Knob panels for third-party plugins in the mixer racks (built from the plugin's own parameters)" };
    juce::Label mcpStatus;
    // how the knob panels look
    juce::Label looksLabel, presetLabel, textureLabel;
    juce::ComboBox presetCombo, textureCombo;
    juce::TextButton plateButton { "Panel" }, knobButton { "Knobs" }, inkButton { "Indicator" }, textButton { "Text" }, resetLooks { "Reset" };
    juce::Rectangle<int> looksBox;
    void styleChanged();
    void pickColour (juce::TextButton&, juce::Colour& target);
    juce::Rectangle<int> audioBox, appBox, welcomeBox;
    bool welcome = false;
    juce::TextButton generalTab { "Audio & Projects" }, pluginsTab { "Plugins" };
    std::unique_ptr<juce::Component> pluginPanel;
    int tab = 0;
};
} // namespace ff
