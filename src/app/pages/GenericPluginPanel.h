#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include "engine/fx/BuiltinPlugins.h"
#include <functional>
#include <memory>
#include <vector>

namespace ff
{
struct LevelMeter;

/** How the generic knob panels look (Settings): the faceplate colour and texture, the knobs, their indicator and the text. */
struct GenericPanelStyle
{
    juce::Colour plate { 0xff2b2d31 }, knob { 0xff3a3a3a }, ink { 0xffe6e8ec }, text { 0xffb8bcc4 };
    int texture = 0;   // 0 brushed metal, 1 fine grain, 2 flat
    struct Preset { const char* name; juce::uint32 plate, knob, ink, text; };
    static const std::vector<Preset>& presets();
    static GenericPanelStyle& live();   // what the panels draw with
    static juce::PropertiesFile*& store() { static juce::PropertiesFile* f = nullptr; return f; }   // where the pinned parameters are kept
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
    /** `trackMeter` (optional) is the track's output level, shown as the panel's "Out" meter. */
    GenericPluginPanel (juce::AudioPluginInstance& plugin, EditCallback onEdit, const LevelMeter* trackMeter = nullptr);
    ~GenericPluginPanel() override;
    void resized() override;
    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;

private:
    struct Cell;
    struct FileRow;
    struct MeterBar;
    struct Grid final : juce::Component { void resized() override {} };
    void rebuild();
    void layoutCells();
    void timerCallback() override;
    void applyStyle();
    void chooseFile (int kind);
    void setFile (int kind, const juce::File&);
    std::shared_ptr<juce::FileChooser> chooser;
    std::vector<juce::AudioProcessorParameter*> visibleParams() const;
    void beginEdit();
    void endEdit();
    bool isPinned (const juce::AudioProcessorParameter&) const;
    void togglePin (juce::AudioProcessorParameter&);
    juce::String pinKey() const;
    int meterAreaH() const;

    juce::AudioPluginInstance& plugin;
    EditCallback onEdit;
    std::vector<std::unique_ptr<MeterBar>> meters;   // the track's output level, and any meter the plugin itself publishes
    std::vector<std::unique_ptr<FileRow>> fileRows;   // a NAM Amp's capture and cabinet
    juce::TextEditor search;
    juce::TextButton showAll;   // "+n": also show the parameters nobody would turn
    std::vector<juce::AudioProcessorParameter*> everything;
    int hiddenCount = 0;
    juce::Viewport view;
    Grid grid;
    std::vector<juce::AudioProcessorParameter*> params;   // everything the plugin offers that is worth a control
    std::vector<std::unique_ptr<Cell>> cells;
    juce::String note;
    struct KnobLook;
    std::unique_ptr<KnobLook> knobLook;   // the cells' knobs draw with it, so the destructor clears the cells first
    int styleSeen = -1;
    juce::StringArray pins;   // parameter indices the user starred: they come first
    juce::MemoryBlock editBefore;
    bool editing = false;
};
} // namespace ff
