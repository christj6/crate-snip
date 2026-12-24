#pragma once

#include "Region.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <optional>
#include <vector>

namespace cratesnip
{

/** Owns the cuts displayed on the waveform and the editing state of the selected row. */
class RegionPanel final : public juce::Component,
                          private juce::ListBoxModel
{
public:
    RegionPanel();
    ~RegionPanel() override;

    void setSampleRate (double rate) { sampleRate = rate; }
    const std::vector<Region>& getRegions() const { return regions; }
    std::optional<FrameRange> selectedFrames() const;

    void addRegion (FrameRange, const juce::String& suggestedName);
    void selectRegion (int index);
    void resizeRegion (int index, FrameRange);

    std::function<void (int)> onSelectionChanged;
    std::function<void (FrameRange)> onSelectionResized;
    std::function<void (int)> onRevealRegion;

private:
    void resized() override;
    int getNumRows() override;
    juce::String getNameForRow (int) override;
    void paintListBoxItem (int, juce::Graphics&, int, int, bool) override;
    void selectedRowsChanged (int) override;
    void deleteKeyPressed (int) override;

    void removeRegion();
    void showSelection();

    std::vector<Region> regions;
    int activeRegion = -1;
    double sampleRate = 0;
    juce::Label regionsTitle, filenameLabel, filenameSuffix;
    juce::ListBox regionList { "Regions" };
    juce::TextEditor filename;
    juce::TextButton remove { "Remove region" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RegionPanel)
};

} // namespace cratesnip
