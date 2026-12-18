#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "SpatialDelayDSP.h"

class SpatialDelayProcessor : public juce::AudioProcessor, private juce::Timer
{
public:
    SpatialDelayProcessor();
    ~SpatialDelayProcessor() override { stopTimer(); }

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override;

    int getNumPrograms() override;
    int getCurrentProgram() override { return currentProgram; }
    void setCurrentProgram (int index) override;
    const juce::String getProgramName (int index) override;
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    static const juce::StringArray patternNames, divisionNames, presetNames, loopLenNames;

    juce::AudioProcessorValueTreeState apvts;
    sd::SpatialDelay dsp;

    // Loop history: every loop fixed with "Loop this flight" is kept (newest first, up to 10)
    // and saved with the project. Changing Loop Steps while looping updates the newest entry.
    static constexpr int kHistoryMax = 10;
    struct HistoryItem { juce::int64 id = 0; int steps = 0; juce::String time; std::vector<float> data; bool kept = false; juce::String name; };   // kept = locked
    struct HistoryView { std::vector<HistoryItem> items; juce::int64 currentId = 0; bool allKeptSkipped = false; };   // items without data
    HistoryView getHistory() const;
    void recallHistory (int index);   // plays that loop again (switches to Random + Loop)
    void deleteHistory (int index);
    bool clearHistory (int index);   // like deleteHistory, but a locked entry stays (returns false)
    // Save: names the loop that is playing and keeps it in the history (its own entry if it has
    // one and it isn't locked, otherwise a new entry at the top). False if no loop is playing.
    bool saveHistory (const juce::String& name);
    juce::String autoHistoryName() const;
    void toggleKeepHistory (int index);   // kept entries are never pushed out by new loops
    int deleteAllHistory (bool includeKept = false);   // removes every entry (kept ones only if asked); returns how many
    std::atomic<int> historyVersion { 0 };   // bumps on every change, for the editor

    // My settings: 10 slots that keep the whole setting (every parameter, plus the looped
    // flight). They live in one file on this computer, so every project and every instance
    // of the plug-in shares the same 10 slots.
    static constexpr int kSlots = 10;
    struct SlotView { bool used = false; juce::String name, time; bool locked = false; };
    std::vector<SlotView> getSlots() const;
    int getCurrentSlot() const { return currentSlot.load(); }
    juce::String autoSlotName() const;
    void saveSlot (int index, const juce::String& name);
    void loadSlot (int index);
    void clearSlot (int index);
    void toggleLockSlot (int index);   // a locked slot can't be overwritten or cleared
    int clearAllSlots (bool includeLocked = false);   // clears every slot (locked ones only if asked); returns how many
    std::atomic<int> slotsVersion { 0 };

private:
    sd::Params readParams();
    void timerCallback() override;
    void addHistory (std::vector<float> data, bool fresh);
    std::vector<HistoryItem> history;
    juce::int64 currentHistoryId = 0;
    bool allKeptSkipped = false;   // the last loop was not recorded because all 10 are kept
    juce::CriticalSection historyLock;
    int seenFresh = 0, seenResize = 0;

    struct Slot { bool used = false; juce::String name, time; juce::NamedValueSet params; std::vector<float> loop; bool locked = false; };
    std::array<Slot, kSlots> slots;
    juce::CriticalSection slotLock;
    std::atomic<int> currentSlot { -1 };
    juce::Time slotsFileTime;
    int fileCheckTicks = 0;
    static juce::File slotsFile();
    void readSlotsFile();
    void writeSlotsFile();
    int currentProgram = 0;
    double bpm = 120.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SpatialDelayProcessor)
};
