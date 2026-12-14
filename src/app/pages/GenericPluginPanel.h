#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <memory>
#include <vector>

namespace ff
{
/** A knob panel built from a plugin's own parameter list, for the mixer racks: continuous parameters become knobs, on/off ones
    buttons and stepped ones drop-downs, each showing the plugin's own text for its value. It has a search box, since some plugins
    expose hundreds of parameters. Changes are reported (state before / after) so the host can make them undoable. */
class GenericPluginPanel final : public juce::Component, private juce::Timer
{
public:
    using EditCallback = std::function<void (const juce::MemoryBlock& before, const juce::MemoryBlock& after)>;
    GenericPluginPanel (juce::AudioPluginInstance& plugin, EditCallback onEdit);
    ~GenericPluginPanel() override;
    void resized() override;
    void paint (juce::Graphics&) override;

private:
    struct Cell;
    struct Grid final : juce::Component { void resized() override {} };
    void rebuild();
    void layoutCells();
    void timerCallback() override;
    void beginEdit();
    void endEdit();

    juce::AudioPluginInstance& plugin;
    EditCallback onEdit;
    juce::TextEditor search;
    juce::Viewport view;
    Grid grid;
    std::vector<juce::AudioProcessorParameter*> params;   // everything the plugin offers that is worth a control
    std::vector<std::unique_ptr<Cell>> cells;
    juce::String note;
    juce::MemoryBlock editBefore;
    bool editing = false;
};
} // namespace ff
