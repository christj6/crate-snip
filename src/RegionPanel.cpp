#include "RegionPanel.h"

namespace cratesnip
{
namespace
{

class WavFilenameFilter final : public juce::TextEditor::InputFilter
{
public:
    juce::String filterNewText (juce::TextEditor& editor, const juce::String& text) override
    {
        const auto cleaned = stripFilenameControls (text);
        // Only remove a pasted extension at the end of the name.
        return editor.getHighlightedRegion().getEnd() == editor.getTotalNumChars()
                 ? withoutWavExtension (cleaned) : cleaned;
    }
};

} // namespace

RegionPanel::RegionPanel()
{
    juce::Component* const components[] { &regionsTitle, &regionList, &filenameLabel, &filename, &filenameSuffix, &remove };
    for (auto* component : components)
        addAndMakeVisible (component);

    regionsTitle.setText ("Regions", juce::dontSendNotification);
    regionsTitle.setFont (juce::FontOptions (16.0f, juce::Font::bold));
    filenameLabel.setText ("WAV filename", juce::dontSendNotification);
    filename.setTitle ("WAV filename");
    filename.setSelectAllWhenFocused (true);
    filename.setInputFilter (new WavFilenameFilter(), true);
    filenameSuffix.setText (wavExtension, juce::dontSendNotification);
    filenameSuffix.setJustificationType (juce::Justification::centred);
    filenameSuffix.setColour (juce::Label::backgroundColourId, juce::Colour (0xff2c3744));
    filenameSuffix.setColour (juce::Label::textColourId, juce::Colour (0xffafbfce));
    filenameSuffix.setInterceptsMouseClicks (false, false);
    filenameSuffix.setAccessible (false);
    regionList.setTitle ("Regions");
    regionList.setModel (this);
    regionList.setRowHeight (49);
    regionList.setColour (juce::ListBox::backgroundColourId, juce::Colour (0xff161c24));
    filename.onTextChange = [this]
    {
        if (activeRegion >= 0)
        {
            regions[static_cast<size_t> (activeRegion)].name = filename.getText();
            regionList.repaintRow (activeRegion);
        }
    };
    filename.onFocusLost = [this]
    {
        const auto text = filename.getText();
        const auto stem = withoutWavExtension (text);
        if (activeRegion >= 0 && regions[static_cast<size_t> (activeRegion)].name == text && stem != text)
            filename.setText (stem, false);
    };
    filename.onReturnKey = filename.onFocusLost;
    remove.onClick = [this] { removeRegion(); };
    showSelection();
}

RegionPanel::~RegionPanel()
{
    regionList.setModel (nullptr);
}

void RegionPanel::resized()
{
    auto side = getLocalBounds();
    regionsTitle.setBounds (side.removeFromTop (26));
    auto nameControls = side.removeFromBottom (91);
    filenameLabel.setBounds (nameControls.removeFromTop (23));
    auto filenameRow = nameControls.removeFromTop (29);
    filenameSuffix.setBounds (filenameRow.removeFromRight (44));
    filename.setBounds (filenameRow);
    nameControls.removeFromTop (7);
    remove.setBounds (nameControls.removeFromLeft (116));
    regionList.setBounds (side);
}

int RegionPanel::getNumRows()
{
    return static_cast<int> (regions.size());
}

juce::String RegionPanel::getNameForRow (int row)
{
    if (juce::isPositiveAndBelow (row, getNumRows()))
        return regionFilename (regions[static_cast<size_t> (row)]);
    return {};
}

void RegionPanel::paintListBoxItem (int row, juce::Graphics& g, int width, int height, bool selected)
{
    if (! juce::isPositiveAndBelow (row, getNumRows()))
        return;

    const auto& region = regions[static_cast<size_t> (row)];
    g.fillAll (juce::Colour (selected ? 0xff274867 : 0xff161c24));
    g.setColour (juce::Colour (0xfff0f4f7));
    g.setFont (14.0f);
    g.drawText (regionFilename (region), 10, 5, width - 20, 20, juce::Justification::centredLeft);
    g.setColour (juce::Colour (0xffafbfce));
    g.setFont (12.0f);
    g.drawText (rangeText (region.frames, sampleRate), 10, 25, width - 20, 18, juce::Justification::centredLeft);
    g.setColour (juce::Colour (0xff2c3744));
    g.fillRect (0, height - 1, width, 1);
}

void RegionPanel::selectedRowsChanged (int row)
{
    selectRegion (row);
    if (onRevealRegion)
        onRevealRegion (row);
}

void RegionPanel::deleteKeyPressed (int row)
{
    if (row == activeRegion)
        removeRegion();
}

std::optional<FrameRange> RegionPanel::selectedFrames() const
{
    if (activeRegion < 0)
        return {};
    return regions[static_cast<size_t> (activeRegion)].frames;
}

void RegionPanel::addRegion (FrameRange range, const juce::String& name)
{
    regions.push_back ({ range, name, name });
    regionList.updateContent();
    selectRegion (getNumRows() - 1);
}

void RegionPanel::selectRegion (int index)
{
    const auto selected = juce::isPositiveAndBelow (index, getNumRows()) ? index : -1;
    if (activeRegion == selected)
    {
        if (selected >= 0)
            regionList.scrollToEnsureRowIsOnscreen (selected);
        return;
    }

    activeRegion = selected;
    showSelection();
}

void RegionPanel::showSelection()
{
    const auto hasSelection = activeRegion >= 0;
    juce::SparseSet<int> rows;
    if (hasSelection)
        rows.addRange ({ activeRegion, activeRegion + 1 });
    regionList.setSelectedRows (rows, juce::dontSendNotification);
    if (hasSelection)
        regionList.scrollToEnsureRowIsOnscreen (activeRegion);

    // setText alone keeps undo history when two cuts have the same name.
    filename.clear();
    if (hasSelection)
        filename.setText (withoutWavExtension (regions[static_cast<size_t> (activeRegion)].name), false);
    filename.setEnabled (hasSelection);
    filenameSuffix.setEnabled (hasSelection);
    remove.setEnabled (hasSelection);
    if (onSelectionChanged)
        onSelectionChanged (activeRegion);
}

void RegionPanel::resizeRegion (int index, FrameRange range)
{
    if (! juce::isPositiveAndBelow (index, getNumRows()))
        return;

    auto& region = regions[static_cast<size_t> (index)];
    if (region.frames == range)
        return;

    region.frames = range;
    regionList.repaintRow (index);
    if (index == activeRegion && onSelectionResized)
        onSelectionResized (range);
}

void RegionPanel::removeRegion()
{
    if (activeRegion < 0)
        return;

    // Avoid a second selection notification when updateContent removes the last row.
    regionList.setSelectedRows ({}, juce::dontSendNotification);
    regions.erase (regions.begin() + activeRegion);
    activeRegion = juce::jmin (activeRegion, getNumRows() - 1);
    regionList.updateContent();
    showSelection(); // A different cut can occupy the same row.
}

} // namespace cratesnip
