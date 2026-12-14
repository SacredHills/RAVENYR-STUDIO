#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <memory>
#include <vector>

namespace ff
{
/** How the generic knob panels look (Settings): the faceplate colour and texture, the knobs, their indicator and the text. */
struct GenericPanelStyle
{
    juce::Colour plate { 0xff2b2d31 }, knob { 0xff3a3a3a }, ink { 0xffe6e8ec }, text { 0xffb8bcc4 };
    int texture = 0;   // 0 brushed metal, 1 fine grain, 2 flat
    struct Preset { const char* name; juce::uint32 plate, knob, ink, text; };
    static const std::vector<Preset>& presets();
    static GenericPanelStyle& live();   // what the panels draw with
    static int& version() { static int v = 0; return v; }   // bumped on every change, so open panels repaint
    void load (juce::PropertiesFile&);
    void save (juce::PropertiesFile&) const;
    void apply (const Preset&);
};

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
    void paintOverChildren (juce::Graphics&) override;

private:
    struct Cell;
    struct Grid final : juce::Component { void resized() override {} };
    void rebuild();
    void layoutCells();
    void timerCallback() override;
    void applyStyle();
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
    struct KnobLook;
    std::unique_ptr<KnobLook> knobLook;   // the cells' knobs draw with it, so the destructor clears the cells first
    int styleSeen = -1;
    juce::MemoryBlock editBefore;
    bool editing = false;
};
} // namespace ff
