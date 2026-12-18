#include "PluginProcessor.h"
#include "PluginEditor.h"

const juce::StringArray SpatialDelayProcessor::patternNames { "Orbit", "Spiral", "Ping-Pong", "Swarm", "Fade Away", "Overhead", "Random" };
const juce::StringArray SpatialDelayProcessor::divisionNames { "1/32", "1/16T", "1/16", "1/16D", "1/8T", "1/8", "1/8D",
                                                               "1/4T", "1/4", "1/4D", "1/2", "1/1" };
const juce::StringArray SpatialDelayProcessor::loopLenNames { "4 steps", "8 steps", "16 steps", "32 steps" };
static const int loopLenSteps[] { 4, 8, 16, 32 };
static const float divisionBeats[] { 0.125f, 1.0f / 6.0f, 0.25f, 0.375f, 1.0f / 3.0f, 0.5f, 0.75f,
                                     2.0f / 3.0f, 1.0f, 1.5f, 2.0f, 4.0f };

namespace
{
struct Preset { const char* name; float time, taps, decay, mix, radius, speed, height, tone, pattern, glide = 1.0f; };
const Preset presets[] {
    { "Basic Orbit",    320,  6, 0.72f, 0.65f, 2.5f, 0.20f, 0.8f,  7000, sd::Orbit },
    { "Rising Spiral",  220, 10, 0.80f, 0.70f, 2.0f, 0.35f, 2.0f,  9000, sd::Spiral },
    { "Ping-Pong",      380,  6, 0.70f, 0.60f, 2.2f, 0.08f, 0.2f,  6000, sd::PingPong },
    { "Firefly Swarm",  140, 12, 0.86f, 0.60f, 3.0f, 0.50f, 1.6f, 11000, sd::Swarm },
    { "Valley Echo",    520,  7, 0.82f, 0.70f, 1.5f, 0.05f, 0.4f,  4500, sd::Away },
    { "Over the Head",  260,  8, 0.78f, 0.65f, 2.4f, 0.15f, 2.2f,  8000, sd::Overhead },
    { "Random Scatter", 240,  8, 0.80f, 0.65f, 2.8f, 0.00f, 1.8f,  9000, sd::Random, 0.0f },
    { "Random Drift",   420,  6, 0.78f, 0.65f, 2.5f, 0.00f, 1.2f,  7000, sd::Random, 1.0f },
    { "Warp Orbit",     300,  8, 0.78f, 0.65f, 2.5f, 0.45f, 0.6f,  8000, sd::Orbit,  0.0f },
};
} // namespace

const juce::StringArray SpatialDelayProcessor::presetNames = []
{
    juce::StringArray s;
    for (auto& p : presets) s.add (p.name);
    return s;
}();

SpatialDelayProcessor::SpatialDelayProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMS", createLayout())
{
    readSlotsFile();
    startTimerHz (10);   // watches for newly fixed loops, even while the editor is closed
}

//==============================================================================
void SpatialDelayProcessor::timerCallback()
{
    if (++fileCheckTicks >= 10)   // once a second: pick up slots saved by another instance
    {
        fileCheckTicks = 0;
        const auto f = slotsFile();
        if (f.existsAsFile() && f.getLastModificationTime() != slotsFileTime)
            readSlotsFile();
    }
    const int f = dsp.freshCaptures.load (std::memory_order_acquire), r = dsp.resizeCaptures.load (std::memory_order_acquire);
    if (f == seenFresh && r == seenResize)
        return;
    const bool fresh = f != seenFresh;
    seenFresh = f; seenResize = r;
    auto data = dsp.exportLoop();
    if (! data.empty())
        addHistory (std::move (data), fresh);
}

//==============================================================================
juce::File SpatialDelayProcessor::slotsFile()
{
    auto dir = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory);
   #if JUCE_MAC
    dir = dir.getChildFile ("Application Support");
   #endif
    return dir.getChildFile ("3D Delay").getChildFile ("slots.xml");
}

void SpatialDelayProcessor::readSlotsFile()
{
    const auto f = slotsFile();
    std::array<Slot, kSlots> loaded;
    if (auto xml = juce::XmlDocument::parse (f))
    {
        const auto root = juce::ValueTree::fromXml (*xml);
        for (auto s : root)
        {
            const int i = s.getProperty ("index", -1);
            if (! juce::isPositiveAndBelow (i, kSlots)) continue;
            Slot& slot = loaded[(size_t) i];
            slot.used = true;
            slot.name = s.getProperty ("name").toString();
            slot.time = s.getProperty ("time").toString();
            slot.locked = s.getProperty ("locked", false);
            const auto params = s.getChildWithName ("PARAMS");
            for (int k = 0; k < params.getNumProperties(); ++k)
            {
                const auto id = params.getPropertyName (k);
                slot.params.set (id, params.getProperty (id));
            }
            juce::MemoryBlock mb;
            if (mb.fromBase64Encoding (s.getProperty ("loop").toString()) && mb.getSize() >= sizeof (float))
            {
                slot.loop.resize (mb.getSize() / sizeof (float));
                std::memcpy (slot.loop.data(), mb.getData(), slot.loop.size() * sizeof (float));
            }
        }
    }
    {
        const juce::ScopedLock sl (slotLock);
        slots = std::move (loaded);
    }
    slotsFileTime = f.existsAsFile() ? f.getLastModificationTime() : juce::Time();
    ++slotsVersion;
}

void SpatialDelayProcessor::writeSlotsFile()
{
    juce::ValueTree root ("SLOTS");
    {
        const juce::ScopedLock sl (slotLock);
        for (int i = 0; i < kSlots; ++i)
        {
            const Slot& slot = slots[(size_t) i];
            if (! slot.used) continue;
            juce::ValueTree s ("SLOT"), params ("PARAMS");
            s.setProperty ("index", i, nullptr);
            s.setProperty ("name", slot.name, nullptr);
            s.setProperty ("time", slot.time, nullptr);
            s.setProperty ("locked", slot.locked, nullptr);
            for (const auto& nv : slot.params) params.setProperty (nv.name, nv.value, nullptr);
            s.appendChild (params, nullptr);
            if (! slot.loop.empty())
                s.setProperty ("loop", juce::MemoryBlock (slot.loop.data(), slot.loop.size() * sizeof (float)).toBase64Encoding(), nullptr);
            root.appendChild (s, nullptr);
        }
    }
    const auto f = slotsFile();
    f.getParentDirectory().createDirectory();
    if (auto xml = root.createXml())
        xml->writeTo (f);
    slotsFileTime = f.getLastModificationTime();
    ++slotsVersion;
}

std::vector<SpatialDelayProcessor::SlotView> SpatialDelayProcessor::getSlots() const
{
    const juce::ScopedLock sl (slotLock);
    std::vector<SlotView> v;
    for (const auto& s : slots) v.push_back ({ s.used, s.name, s.time, s.locked });
    return v;
}

juce::String SpatialDelayProcessor::autoSlotName() const
{
    auto get = [this] (const char* id) { return apvts.getRawParameterValue (id)->load(); };
    const int pattern = juce::jlimit (0, patternNames.size() - 1, (int) get ("pattern"));
    const bool sync = get ("sync") > 0.5f;
    const juce::String time = sync ? divisionNames[juce::jlimit (0, divisionNames.size() - 1, (int) get ("division"))]
                                   : juce::String (juce::roundToInt (get ("time"))) + " ms";
    return patternNames[pattern] + " / " + time + " / x" + juce::String ((int) get ("taps"))
         + (pattern == sd::Random && get ("loop") > 0.5f ? " / loop" : "");
}

void SpatialDelayProcessor::saveSlot (int index, const juce::String& name)
{
    if (! juce::isPositiveAndBelow (index, kSlots)) return;
    {
        const juce::ScopedLock sl (slotLock);
        if (slots[(size_t) index].locked) return;   // locked: never overwritten
    }
    Slot slot;
    slot.used = true;
    slot.name = name.trim().isNotEmpty() ? name.trim().substring (0, 60) : autoSlotName();
    slot.time = juce::Time::getCurrentTime().formatted ("%m/%d %H:%M");
    for (auto* p : getParameters())
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (p))
            slot.params.set (rp->getParameterID(), rp->convertFrom0to1 (rp->getValue()));
    if ((int) apvts.getRawParameterValue ("pattern")->load() == sd::Random && apvts.getRawParameterValue ("loop")->load() > 0.5f)
        slot.loop = dsp.exportLoop();   // the looped flight is part of the setting
    {
        const juce::ScopedLock sl (slotLock);
        slots[(size_t) index] = std::move (slot);
    }
    currentSlot = index;
    writeSlotsFile();
}

void SpatialDelayProcessor::loadSlot (int index)
{
    Slot slot;
    {
        const juce::ScopedLock sl (slotLock);
        if (! juce::isPositiveAndBelow (index, kSlots) || ! slots[(size_t) index].used) return;
        slot = slots[(size_t) index];
    }
    if (! slot.loop.empty())
        dsp.importLoop (slot.loop);   // adopted by the audio thread once Loop and Loop Steps match
    for (auto* id : { "echoesOnly", "flyOriginal" })   // slots saved before these switches existed: off
        if (! slot.params.contains (id))
            if (auto* prm = apvts.getParameter (id)) prm->setValueNotifyingHost (0.0f);
    for (const auto& nv : slot.params)
        if (auto* prm = apvts.getParameter (nv.name.toString()))
            prm->setValueNotifyingHost (prm->convertTo0to1 ((float) nv.value));
    currentSlot = index;
    ++slotsVersion;
}

void SpatialDelayProcessor::toggleLockSlot (int index)
{
    if (! juce::isPositiveAndBelow (index, kSlots)) return;
    {
        const juce::ScopedLock sl (slotLock);
        if (! slots[(size_t) index].used) return;
        slots[(size_t) index].locked = ! slots[(size_t) index].locked;
    }
    writeSlotsFile();
}

int SpatialDelayProcessor::clearAllSlots (bool includeLocked)
{
    int n = 0;
    {
        const juce::ScopedLock sl (slotLock);
        for (auto& s : slots)
            if (s.used && (includeLocked || ! s.locked)) { s = Slot(); ++n; }
        if (juce::isPositiveAndBelow (currentSlot.load(), kSlots) && ! slots[(size_t) currentSlot.load()].used) currentSlot = -1;
    }
    writeSlotsFile();
    return n;
}

void SpatialDelayProcessor::clearSlot (int index)
{
    if (! juce::isPositiveAndBelow (index, kSlots)) return;
    {
        const juce::ScopedLock sl (slotLock);
        if (slots[(size_t) index].locked) return;   // locked: never cleared
        slots[(size_t) index] = Slot();
    }
    if (currentSlot == index) currentSlot = -1;
    writeSlotsFile();
}

void SpatialDelayProcessor::addHistory (std::vector<float> data, bool fresh)
{
    const juce::ScopedLock sl (historyLock);
    HistoryItem item;
    item.id = juce::Time::currentTimeMillis();
    item.steps = (int) data[0];
    item.time = juce::Time::getCurrentTime().formatted ("%m/%d %H:%M");
    item.data = std::move (data);
    if (! fresh && ! history.empty() && history.front().id == currentHistoryId && ! history.front().kept)
    {
        item.id = history.front().id;   // a Loop Steps change: update the newest entry (never a kept one)
        item.name = history.front().name;
        history.front() = std::move (item);
    }
    else
    {
        history.insert (history.begin(), std::move (item));
        // over 10: the oldest entry that is not kept makes room; if all are kept, skip the new loop
        while ((int) history.size() > kHistoryMax)
        {
            int k = -1;
            for (int j = (int) history.size() - 1; j > 0; --j)
                if (! history[(size_t) j].kept) { k = j; break; }
            if (k < 0)
            {
                history.erase (history.begin());
                allKeptSkipped = true;
                ++historyVersion;
                return;
            }
            history.erase (history.begin() + k);
        }
    }
    allKeptSkipped = false;
    currentHistoryId = history.front().id;
    ++historyVersion;
}

SpatialDelayProcessor::HistoryView SpatialDelayProcessor::getHistory() const
{
    const juce::ScopedLock sl (historyLock);
    HistoryView v;
    v.currentId = currentHistoryId;
    v.allKeptSkipped = allKeptSkipped;
    for (auto& h : history) v.items.push_back ({ h.id, h.steps, h.time, {}, h.kept, h.name });
    return v;
}

void SpatialDelayProcessor::recallHistory (int index)
{
    HistoryItem item;
    {
        const juce::ScopedLock sl (historyLock);
        if (! juce::isPositiveAndBelow (index, (int) history.size())) return;
        item = history[(size_t) index];
        currentHistoryId = item.id;
    }
    dsp.importLoop (item.data);   // the audio thread adopts it without re-capturing
    auto set = [this] (const char* id, float value)
    {
        if (auto* prm = apvts.getParameter (id))
            prm->setValueNotifyingHost (prm->convertTo0to1 (value));
    };
    const int lenIndex = item.steps >= 32 ? 3 : item.steps >= 16 ? 2 : item.steps >= 8 ? 1 : 0;
    set ("pattern", (float) sd::Random);
    set ("loopLen", (float) lenIndex);
    set ("loop", 1.0f);
    ++historyVersion;
}

void SpatialDelayProcessor::toggleKeepHistory (int index)
{
    const juce::ScopedLock sl (historyLock);
    if (! juce::isPositiveAndBelow (index, (int) history.size())) return;
    history[(size_t) index].kept = ! history[(size_t) index].kept;
    allKeptSkipped = false;
    ++historyVersion;
}

int SpatialDelayProcessor::deleteAllHistory (bool includeKept)
{
    const juce::ScopedLock sl (historyLock);
    const auto before = history.size();
    history.erase (std::remove_if (history.begin(), history.end(), [includeKept] (const HistoryItem& h) { return includeKept || ! h.kept; }), history.end());
    allKeptSkipped = false;
    ++historyVersion;
    return (int) (before - history.size());
}

bool SpatialDelayProcessor::clearHistory (int index)
{
    const juce::ScopedLock sl (historyLock);
    if (! juce::isPositiveAndBelow (index, (int) history.size()) || history[(size_t) index].kept) return false;
    history.erase (history.begin() + index);
    allKeptSkipped = false;
    ++historyVersion;
    return true;
}

juce::String SpatialDelayProcessor::autoHistoryName() const
{
    return "Loop " + juce::Time::getCurrentTime().formatted ("%H:%M");
}

bool SpatialDelayProcessor::saveHistory (const juce::String& name)
{
    if (apvts.getRawParameterValue ("loop")->load() < 0.5f || (int) apvts.getRawParameterValue ("pattern")->load() != sd::Random)
        return false;
    auto data = dsp.exportLoop();
    if (data.empty() || data[0] < 1.0f) return false;
    const auto nm = name.trim().isEmpty() ? autoHistoryName() : name.trim().substring (0, 40);
    {
        const juce::ScopedLock sl (historyLock);
        for (auto& h : history)
            if (h.id == currentHistoryId && ! h.kept)
            {
                h.name = nm; h.data = std::move (data); h.steps = (int) h.data[0];
                h.time = juce::Time::getCurrentTime().formatted ("%m/%d %H:%M");
                ++historyVersion;
                return true;
            }
    }
    addHistory (std::move (data), true);   // a locked or missing entry: save as a new one at the top
    const juce::ScopedLock sl (historyLock);
    if (! history.empty() && history.front().id == currentHistoryId) history.front().name = nm;
    ++historyVersion;
    return true;
}

void SpatialDelayProcessor::deleteHistory (int index)
{
    const juce::ScopedLock sl (historyLock);
    if (! juce::isPositiveAndBelow (index, (int) history.size())) return;
    history.erase (history.begin() + index);
    ++historyVersion;
}

juce::AudioProcessorValueTreeState::ParameterLayout SpatialDelayProcessor::createLayout()
{
    using namespace juce;
    std::vector<std::unique_ptr<RangedAudioParameter>> v;

    auto addFloat = [&] (const char* id, const char* name, float lo, float hi, float def, float centre, const char* unit)
    {
        NormalisableRange<float> r (lo, hi);
        if (centre > 0) r.setSkewForCentre (centre);
        v.push_back (std::make_unique<AudioParameterFloat> (ParameterID { id, 1 }, name, r, def,
                                                            AudioParameterFloatAttributes().withLabel (unit)));
    };

    addFloat ("time",   "Time",     20.0f, 4000.0f, 320.0f, 500.0f, "ms");
    v.push_back (std::make_unique<AudioParameterBool> (ParameterID { "sync", 1 }, "Tempo Sync", false));
    v.push_back (std::make_unique<AudioParameterChoice> (ParameterID { "division", 1 }, "Division", divisionNames, 5));
    v.push_back (std::make_unique<AudioParameterInt> (ParameterID { "taps", 1 }, "Repeats", 2, sd::kMaxTaps, 6));
    addFloat ("decay",  "Decay",    0.30f, 0.95f, 0.72f, -1, "");
    addFloat ("mix",    "Mix",      0.0f,  1.0f,  0.65f, -1, "");
    addFloat ("radius", "Spread",   0.5f,  6.0f,  2.5f,  -1, "m");
    addFloat ("speed",  "Rotation", -1.0f, 1.0f,  0.2f,  -1, "rev/s");
    addFloat ("height", "Height",   0.0f,  2.5f,  0.8f,  -1, "m");
    addFloat ("tone",   "Tone",     800.0f, 16000.0f, 7000.0f, 4000.0f, "Hz");
    v.push_back (std::make_unique<AudioParameterChoice> (ParameterID { "pattern", 1 }, "Pattern", patternNames, 0));
    addFloat ("glide",  "Glide",    0.0f,  1.0f,  1.0f,  -1, "");
    v.push_back (std::make_unique<AudioParameterBool> (ParameterID { "loop", 1 }, "Loop Random", false));
    v.push_back (std::make_unique<AudioParameterBool> (ParameterID { "echoesOnly", 1 }, "Echoes Only", false));
    v.push_back (std::make_unique<AudioParameterBool> (ParameterID { "flyOriginal", 1 }, "Fly Original", false));
    v.push_back (std::make_unique<AudioParameterChoice> (ParameterID { "loopLen", 1 }, "Loop Steps", loopLenNames, 1));

    return { v.begin(), v.end() };
}

sd::Params SpatialDelayProcessor::readParams()
{
    auto get = [this] (const char* id) { return apvts.getRawParameterValue (id)->load(); };
    sd::Params p;
    if (get ("sync") > 0.5f)
    {
        const int idx = juce::jlimit (0, divisionNames.size() - 1, (int) get ("division"));
        p.timeMs = (float) (60000.0 / bpm) * divisionBeats[idx];
    }
    else
        p.timeMs = get ("time");
    p.taps    = (int) get ("taps");
    p.decay   = get ("decay");
    p.mix     = get ("mix");
    p.radius  = get ("radius");
    p.speed   = get ("speed");
    p.height  = get ("height");
    p.toneHz  = get ("tone");
    p.pattern = (int) get ("pattern");
    p.glide   = get ("glide");
    p.loop    = get ("loop") > 0.5f;
    p.echoesOnly  = get ("echoesOnly") > 0.5f;
    p.flyOriginal = get ("flyOriginal") > 0.5f;
    p.loopLen = loopLenSteps[juce::jlimit (0, 3, (int) get ("loopLen"))];
    return p;
}

void SpatialDelayProcessor::prepareToPlay (double sampleRate, int)
{
    dsp.setParams (readParams());
    dsp.prepare (sampleRate);
}

bool SpatialDelayProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;
    const auto in = layouts.getMainInputChannelSet();
    return in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo();
}

void SpatialDelayProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();

    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
            if (auto b = pos->getBpm())
                if (*b > 1.0)
                    bpm = *b;

    if (getTotalNumInputChannels() == 1)
        buffer.copyFrom (1, 0, buffer, 0, 0, n);

    dsp.setParams (readParams());
    dsp.process (buffer.getWritePointer (0), buffer.getWritePointer (1), n);
}

double SpatialDelayProcessor::getTailLengthSeconds() const { return dsp.tailSeconds(); }

int SpatialDelayProcessor::getNumPrograms() { return (int) std::size (presets); }

const juce::String SpatialDelayProcessor::getProgramName (int index)
{
    return juce::isPositiveAndBelow (index, getNumPrograms()) ? presets[index].name : "";
}

void SpatialDelayProcessor::setCurrentProgram (int index)
{
    if (! juce::isPositiveAndBelow (index, getNumPrograms()))
        return;
    currentProgram = index;
    const auto& p = presets[index];
    auto set = [this] (const char* id, float value)
    {
        if (auto* prm = apvts.getParameter (id))
            prm->setValueNotifyingHost (prm->convertTo0to1 (value));
    };
    set ("sync", 0.0f);
    set ("time", p.time);
    set ("taps", p.taps);
    set ("decay", p.decay);
    set ("mix", p.mix);
    set ("radius", p.radius);
    set ("speed", p.speed);
    set ("height", p.height);
    set ("tone", p.tone);
    set ("pattern", p.pattern);
    set ("glide", p.glide);
    set ("loop", 0.0f);
    set ("echoesOnly", 0.0f);
    set ("flyOriginal", 0.0f);
}

void SpatialDelayProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    state.setProperty ("program", currentProgram, nullptr);
    // the looped random flight is saved with the project, so it comes back exactly
    const auto loop = dsp.exportLoop();
    if (! loop.empty())
    {
        juce::MemoryBlock mb (loop.data(), loop.size() * sizeof (float));
        state.setProperty ("randomLoop", mb.toBase64Encoding(), nullptr);
    }
    {   // the loop history goes with the project too
        const juce::ScopedLock sl (historyLock);
        juce::ValueTree h ("HISTORY");
        h.setProperty ("current", juce::String (currentHistoryId), nullptr);
        for (auto& item : history)
        {
            juce::ValueTree e ("ENTRY");
            juce::MemoryBlock mb (item.data.data(), item.data.size() * sizeof (float));
            e.setProperty ("id", juce::String (item.id), nullptr);
            e.setProperty ("steps", item.steps, nullptr);
            e.setProperty ("time", item.time, nullptr);
            e.setProperty ("data", mb.toBase64Encoding(), nullptr);
            e.setProperty ("kept", item.kept, nullptr);
            if (item.name.isNotEmpty()) e.setProperty ("name", item.name, nullptr);
            h.appendChild (e, nullptr);
        }
        state.appendChild (h, nullptr);
    }
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void SpatialDelayProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
        {
            auto tree = juce::ValueTree::fromXml (*xml);
            currentProgram = tree.getProperty ("program", 0);
            juce::MemoryBlock mb;
            if (tree.hasProperty ("randomLoop") && mb.fromBase64Encoding (tree.getProperty ("randomLoop").toString()))
            {
                std::vector<float> loop (mb.getSize() / sizeof (float));
                std::memcpy (loop.data(), mb.getData(), loop.size() * sizeof (float));
                dsp.importLoop (loop);
                if (! tree.getChildWithName ("HISTORY").isValid() && ! loop.empty())
                {   // a project saved before the loop history existed: its loop becomes the first entry
                    const juce::ScopedLock sl (historyLock);
                    HistoryItem item;
                    item.id = juce::Time::currentTimeMillis();
                    item.steps = (int) loop[0];
                    item.time = "saved loop";
                    item.data = loop;
                    history.assign (1, std::move (item));
                    currentHistoryId = history.front().id;
                    ++historyVersion;
                }
            }
            tree.removeProperty ("randomLoop", nullptr);
            if (auto h = tree.getChildWithName ("HISTORY"); h.isValid())
            {
                const juce::ScopedLock sl (historyLock);
                history.clear();
                currentHistoryId = h.getProperty ("current").toString().getLargeIntValue();
                for (auto e : h)
                {
                    HistoryItem item;
                    item.id = e.getProperty ("id").toString().getLargeIntValue();
                    item.steps = e.getProperty ("steps", 0);
                    item.time = e.getProperty ("time").toString();
                    item.kept = e.getProperty ("kept", false);
                    item.name = e.getProperty ("name").toString();
                    juce::MemoryBlock emb;
                    if (! emb.fromBase64Encoding (e.getProperty ("data").toString())) continue;
                    item.data.resize (emb.getSize() / sizeof (float));
                    std::memcpy (item.data.data(), emb.getData(), item.data.size() * sizeof (float));
                    if (item.steps > 0 && (int) history.size() < kHistoryMax) history.push_back (std::move (item));
                }
                tree.removeChild (h, nullptr);
                ++historyVersion;
            }
            apvts.replaceState (tree);
        }
}

juce::AudioProcessorEditor* SpatialDelayProcessor::createEditor() { return new SpatialDelayEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new SpatialDelayProcessor(); }
