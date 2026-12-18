#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "PluginProcessor.h"
#include <deque>

// 3D view of the listener and the repeats flying around them. Drag to rotate.
class SpaceView : public juce::Component, private juce::Timer
{
public:
    explicit SpaceView (SpatialDelayProcessor& p);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;

private:
    struct P2 { float x, y, k, z; };
    P2 project (float x, float y, float z) const;
    void timerCallback() override;

    SpatialDelayProcessor& proc;
    float yaw = 0.5f, pitch = 0.55f, viewR = 4.0f;
    float dragYaw = 0, dragPitch = 0;
    std::array<sd::Vec3, sd::kMaxTaps> pos {};
    std::array<float, sd::kMaxTaps> level {};
    std::array<std::deque<sd::Vec3>, sd::kMaxTaps> trail;
    int n = 6;
};

class SpatialDelayEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit SpatialDelayEditor (SpatialDelayProcessor&);
    ~SpatialDelayEditor() override;
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;

    using SliderAtt = juce::AudioProcessorValueTreeState::SliderAttachment;
    using ComboAtt  = juce::AudioProcessorValueTreeState::ComboBoxAttachment;
    using ButtonAtt = juce::AudioProcessorValueTreeState::ButtonAttachment;

    struct Knob
    {
        juce::Slider slider { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow };
        juce::Label label;
        std::unique_ptr<SliderAtt> att;
    };

    SpatialDelayProcessor& proc;
    juce::LookAndFeel_V4 lnf;
    SpaceView view;
    std::array<Knob, 9> knobs;
    juce::ComboBox preset, pattern, division;
    juce::Label presetLabel, patternLabel;
    juce::ToggleButton sync { "Tempo sync" };
    juce::TextButton echoesOnlyButton { "Echoes only" }, flyOriginalButton { "Fly from the start" };
    juce::TextButton loopButton { "Loop this flight" };
    // the loop's head: how far back the looped part ends, and which step plays first
    juce::TextButton shiftBack { "<" }, shiftFwd { ">" }, startPrev { "<" }, startNext { ">" };
    juce::Label shiftLabel, startLabel;
    juce::Slider shiftGauge { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox }, startGauge { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox };
    juce::ComboBox loopLen;
    juce::ComboBox historyBox;   // loop history: pick one, then Lock / Save / Load / Clear (same as My settings)
    juce::TextButton recallButton { "Load" }, deleteButton { "Clear" }, keepButton { "Lock" }, saveHistButton { "Save" };
    void askSaveHistory();
    void askClearHistory (int index);
    int shownHistoryVersion = -1;
    void refreshHistory();
    void updateKeepButton();

    // My settings: 10 slots shared by every project (Save asks for a name)
    juce::ComboBox slotBox;
    juce::TextButton saveSlotButton { "Save" }, loadSlotButton { "Load" }, clearSlotButton { "Clear" }, lockSlotButton { "Lock" };
    std::unique_ptr<juce::AlertWindow> slotDialog;
    int shownSlotsVersion = -1;
    void refreshSlots();
    void askSaveSlot (int index);
    void askClearSlot (int index);
    void askDeleteAll (bool slotsNotHistory, bool includeKept);   // "Delete all" (optionally also locked / kept)
    static constexpr int kAllItemId = 1000, kAllKeptItemId = 1001;
    std::unique_ptr<ComboAtt> patternAtt, divisionAtt;
    std::unique_ptr<ButtonAtt> syncAtt, loopAtt, echoesOnlyAtt, flyOriginalAtt;
    std::unique_ptr<ComboAtt> loopLenAtt;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SpatialDelayEditor)
};
