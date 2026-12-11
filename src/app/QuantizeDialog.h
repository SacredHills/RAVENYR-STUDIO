#pragma once
#include <atomic>
#include <juce_gui_extra/juce_gui_extra.h>
#include "ProjectDocument.h"
#include "Widgets.h"
#include "core/McpServer.h"

namespace ff
{
/** Line a recorded multitrack kit up to the grid. The same engine an AI assistant uses over MCP (the dialog just calls the `quantize_audio` tool):
    pick the tracks that move, the track(s) whose hits decide where, and the tracks that a cut must never go through; Analyze shows how much would
    change, Apply does it as one undo step. */
class QuantizeDialog : public juce::Component
{
public:
    QuantizeDialog (ProjectDocument&, McpServer&, juce::PropertiesFile&);
    ~QuantizeDialog() override;
    /** Re-reads the track list (call when the window is shown). */
    void refresh();
    /** Sets what the window works on. From the toolbar: nothing selected, the whole song. From a right-click (`fromMenu`): the tracks in `movers` move,
        and the edit is limited to the selected clips (`hasSelection`, spanning selStart..selEnd) or else to the loop range drawn on the ruler. */
    void setScope (bool fromMenu, bool hasSelection, double selStart, double selEnd, const juce::Array<juce::ValueTree>& movers);
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    struct Row : public juce::Component
    {
        Row (QuantizeDialog&, juce::String id, juce::String name);
        void resized() override;
        juce::String id, name;
        juce::Label label;
        juce::ToggleButton move, find, protect;
    };

    ProjectDocument& doc;
    McpServer& server;
    juce::PropertiesFile& settings;
    juce::Label headMove, headFind, headProtect, intro, result;
    juce::OwnedArray<Row> rows;
    juce::Component rowHolder;
    juce::Viewport viewport;
    juce::ComboBox grid, range;
    juce::Label rangeLabel;
    double rangeStart = 0.0, rangeEnd = 0.0, selStart = 0.0, selEnd = 0.0;
    juce::ToggleButton triplet { "Triplets" };
    struct Knob { juce::Label label; juce::Slider slider; };
    Knob tolerance, maxShift, strength, sensitivity, fade;
    juce::TextButton analyzeButton { "Analyze" }, applyButton { "Apply" };
    std::atomic<bool> busy { false };
    std::map<juce::String, std::array<bool, 3>> remembered;   // by track id: move, find, protect

    juce::var buildArgs (bool apply) const;
    void run (bool apply);
    void showResult (const juce::var&, bool applied);
    void setBusy (bool);
    void autoPick (Row&, bool anySnare);
    void saveChoices();
    void readLoopRange();
};
}
