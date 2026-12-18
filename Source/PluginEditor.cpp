#include "PluginEditor.h"
#include <tuple>
#include <array>
#include <utility>

namespace colours
{
const juce::Colour bg    { 0xff17120f };
const juce::Colour stage { 0xff120d0b };
const juce::Colour card  { 0xff211a16 };
const juce::Colour line  { 0xff3a2f29 };
const juce::Colour green { 0xff2a9d5c };   // accent: title bar, knob arcs, active buttons
const juce::Colour ink   { 0xfff3e9df };
const juce::Colour soft  { 0xffb3a397 };
const juce::Colour skin  { 0xffefe1d3 };
} // namespace colours

static juce::Colour tapColour (int i)
{
    return juce::Colour::fromHSV (std::fmod ((12.0f + (float) i * 26.0f) / 360.0f, 1.0f), 0.72f, 1.0f, 1.0f);
}

//==============================================================================
SpaceView::SpaceView (SpatialDelayProcessor& p) : proc (p)
{
    setMouseCursor (juce::MouseCursor::DraggingHandCursor);
    startTimerHz (30);
}

void SpaceView::timerCallback()
{
    n = juce::jlimit (2, sd::kMaxTaps, proc.dsp.activeTaps.load());
    float far = 1.5f;
    for (int i = 0; i < sd::kMaxTaps; ++i)
    {
        auto& v = proc.dsp.view[(size_t) i];
        if (i >= n) { trail[(size_t) i].clear(); level[(size_t) i] = 0; continue; }
        sd::Vec3 p { v.x.load(), v.y.load(), v.z.load() };
        pos[(size_t) i] = p;
        level[(size_t) i] = std::max (std::min (1.0f, v.level.load() * 4.0f), level[(size_t) i] * 0.85f);
        auto& t = trail[(size_t) i];
        t.push_back (p);
        while (t.size() > 22) t.pop_front();
        far = std::max (far, std::sqrt (p.x * p.x + p.y * p.y + p.z * p.z));
    }
    viewR += (far * 1.15f - viewR) * 0.08f;
    repaint();
}

SpaceView::P2 SpaceView::project (float x, float y, float z) const
{
    const float cy = std::cos (yaw), sy = std::sin (yaw);
    const float x1 = x * cy - z * sy, z1 = x * sy + z * cy;
    const float cp = std::cos (pitch), sp = std::sin (pitch);
    const float y2 = y * cp - z1 * sp, z2 = y * sp + z1 * cp;
    const float D = viewR * 3.2f;
    const float w = (float) getWidth(), h = (float) getHeight();
    const float k = std::min (w, h) * 0.36f / viewR * (D / (D + z2));
    return { w * 0.5f + x1 * k, h * 0.5f - y2 * k, k, z2 };
}

void SpaceView::paint (juce::Graphics& g)
{
    const auto b = getLocalBounds().toFloat();
    g.setColour (colours::stage);
    g.fillRoundedRectangle (b, 14.0f);

    // Floor rings (1 m apart)
    const int rings = (int) std::ceil (viewR);
    for (int r = 1; r <= rings; ++r)
    {
        juce::Path p;
        for (int a = 0; a <= 64; ++a)
        {
            const float ang = (float) a / 64.0f * juce::MathConstants<float>::twoPi;
            const auto q = project ((float) r * std::sin (ang), -1.2f, -(float) r * std::cos (ang));
            if (a == 0) p.startNewSubPath (q.x, q.y); else p.lineTo (q.x, q.y);
        }
        g.setColour (juce::Colour (0xffffd2b4).withAlpha (r == rings ? 0.18f : 0.08f));
        g.strokePath (p, juce::PathStrokeType (1.0f));
    }

    // Front marker
    const auto fa = project (0, -1.2f, -0.4f), fb = project (0, -1.2f, -viewR);
    g.setColour (juce::Colour (0xff8fd9a8).withAlpha (0.45f));
    const float dashes[] { 4.0f, 6.0f };
    g.drawDashedLine ({ fa.x, fa.y, fb.x, fb.y }, dashes, 2, 1.0f);
    g.setFont (13.0f);
    g.drawText ("Front", juce::Rectangle<float> (fb.x + 6, fb.y - 8, 60, 16), juce::Justification::centredLeft);

    // Depth-sorted drawing: far things first, head included.
    struct Item { int i; P2 q; };
    std::vector<Item> items;
    for (int i = 0; i < n; ++i)
        items.push_back ({ i, project (pos[(size_t) i].x, pos[(size_t) i].y, pos[(size_t) i].z) });
    items.push_back ({ -1, project (0, 0, 0) });
    std::sort (items.begin(), items.end(), [] (const Item& a, const Item& c) { return a.q.z > c.q.z; });

    for (const auto& it : items)
    {
        if (it.i < 0)
        {
            const auto q = it.q;
            const float r = 0.32f * q.k;
            g.setColour (colours::skin);
            g.fillEllipse (q.x - r, q.y - r, 2 * r, 2 * r);
            const auto nose = project (0, 0, -0.45f);
            g.fillEllipse (nose.x - r * 0.28f, nose.y - r * 0.28f, r * 0.56f, r * 0.56f);
            g.setColour (colours::green);
            for (float sx : { -1.0f, 1.0f })
            {
                const auto e = project (sx * 0.34f, 0, 0);
                g.fillEllipse (e.x - r * 0.22f, e.y - r * 0.22f, r * 0.44f, r * 0.44f);
            }
            continue;
        }

        const int i = it.i;
        const auto q = it.q;
        const auto c = tapColour (i);
        const float lv = level[(size_t) i];
        const auto& p = pos[(size_t) i];

        // Trail
        const auto& t = trail[(size_t) i];
        if (t.size() > 1)
        {
            juce::Path tp;
            bool first = true;
            for (const auto& s : t)
            {
                const auto r = project (s.x, s.y, s.z);
                if (first) { tp.startNewSubPath (r.x, r.y); first = false; } else tp.lineTo (r.x, r.y);
            }
            g.setColour (c.withAlpha (0.25f));
            g.strokePath (tp, juce::PathStrokeType (2.0f));
        }

        // Stem and floor shadow
        const auto fl = project (p.x, -1.2f, p.z);
        g.setColour (juce::Colours::white.withAlpha (0.12f));
        g.drawLine (q.x, q.y, fl.x, fl.y, 1.0f);
        g.setColour (juce::Colours::black.withAlpha (0.35f));
        g.fillEllipse (fl.x - 6, fl.y - 2.5f, 12, 5);

        // Glow + body
        const float rad = std::max (4.0f, (0.12f + lv * 0.25f) * q.k * 0.9f + 4.0f);
        juce::ColourGradient glow (c.withAlpha (0.25f + lv * 0.6f), q.x, q.y, c.withAlpha (0.0f), q.x + rad * 3, q.y, true);
        g.setGradientFill (glow);
        g.fillEllipse (q.x - rad * 3, q.y - rad * 3, rad * 6, rad * 6);
        g.setColour (c.withAlpha (std::max (0.35f, 1.0f - (float) i * 0.06f)));
        g.fillEllipse (q.x - rad, q.y - rad, rad * 2, rad * 2);
        if (rad > 7)
        {
            g.setColour (juce::Colour (0xff1a120e));
            g.setFont (juce::Font (juce::FontOptions().withHeight (11.0f).withStyle ("Bold")));
            g.drawText (juce::String (i + 1), juce::Rectangle<float> (q.x - rad, q.y - rad, rad * 2, rad * 2),
                        juce::Justification::centred);
        }
    }

    g.setColour (colours::soft);
    g.setFont (12.0f);
    g.drawText ("Drag to rotate view", b.reduced (12, 8), juce::Justification::bottomLeft);
}

void SpaceView::mouseDown (const juce::MouseEvent&)
{
    dragYaw = yaw;
    dragPitch = pitch;
}

void SpaceView::mouseDrag (const juce::MouseEvent& e)
{
    yaw = dragYaw + (float) e.getDistanceFromDragStartX() * 0.008f;
    pitch = juce::jlimit (0.05f, 1.45f, dragPitch + (float) e.getDistanceFromDragStartY() * 0.006f);
    repaint();
}

//==============================================================================
SpatialDelayEditor::SpatialDelayEditor (SpatialDelayProcessor& p)
    : AudioProcessorEditor (&p), proc (p), view (p)
{
    using namespace juce;
    lnf.setColour (Slider::rotarySliderFillColourId, colours::green);
    lnf.setColour (Slider::rotarySliderOutlineColourId, colours::line);
    lnf.setColour (Slider::thumbColourId, colours::ink);
    lnf.setColour (Slider::textBoxTextColourId, colours::ink);
    lnf.setColour (Slider::textBoxOutlineColourId, Colours::transparentBlack);
    lnf.setColour (ComboBox::backgroundColourId, colours::card);
    lnf.setColour (ComboBox::outlineColourId, colours::line);
    lnf.setColour (ComboBox::textColourId, colours::ink);
    lnf.setColour (ComboBox::arrowColourId, colours::ink);
    lnf.setColour (PopupMenu::backgroundColourId, colours::card);
    lnf.setColour (PopupMenu::textColourId, colours::ink);
    lnf.setColour (PopupMenu::highlightedBackgroundColourId, colours::green);
    lnf.setColour (ToggleButton::textColourId, colours::ink);
    lnf.setColour (ToggleButton::tickColourId, colours::green);
    lnf.setColour (ToggleButton::tickDisabledColourId, colours::soft);
    lnf.setColour (Label::textColourId, colours::soft);
    setLookAndFeel (&lnf);

    addAndMakeVisible (view);

    const char* ids[]    { "time", "taps", "decay", "mix", "radius", "speed", "height", "tone", "glide" };
    const char* labels[] { "Time", "Repeats", "Decay", "Mix", "Spread", "Rotation", "Height", "Tone", "Glide" };
    for (size_t i = 0; i < knobs.size(); ++i)
    {
        auto& k = knobs[i];
        k.slider.setTextBoxStyle (Slider::TextBoxBelow, false, 80, 18);
        k.label.setText (labels[i], dontSendNotification);
        k.label.setJustificationType (Justification::centred);
        addAndMakeVisible (k.slider);
        addAndMakeVisible (k.label);
        k.att = std::make_unique<SliderAtt> (proc.apvts, ids[i], k.slider);
    }
    knobs[2].slider.textFromValueFunction = [] (double v) { return String (roundToInt (v * 100)) + "%"; };
    knobs[3].slider.textFromValueFunction = [] (double v) { return String (roundToInt (v * 100)) + "%"; };
    knobs[0].slider.textFromValueFunction = [] (double v) { return String (roundToInt (v)) + " ms"; };
    knobs[7].slider.textFromValueFunction = [] (double v) { return String (v / 1000.0, 1) + " kHz"; };
    knobs[8].slider.textFromValueFunction = [] (double v) { return String (roundToInt (v * 100)) + "%"; };
    knobs[4].slider.textFromValueFunction = [] (double v) { return String (v, 1) + " m"; };
    knobs[6].slider.textFromValueFunction = [] (double v) { return String (v, 2) + " m"; };
    knobs[5].slider.textFromValueFunction = [] (double v) { return (v > 0 ? "+" : "") + String (v, 2); };
    // typing a value into the box under a knob: the units shown there are the units typed
    // (Mix 40 = 40 %, Tone 7.5 = 7.5 kHz or 7500 = Hz); out-of-range values are brought into range
    auto number = [] (const String& text)
    {
        String t;   // full-width digits and minus signs (Japanese input) count too
        for (auto c : text)
            t += (c >= 0xff10 && c <= 0xff19) ? (juce_wchar) ('0' + (c - 0xff10))
               : (c == 0xff0e) ? (juce_wchar) '.' : (c == 0x2212 || c == 0xff0d || c == 0x30fc) ? (juce_wchar) '-' : c;
        return t.retainCharacters ("0123456789.,-+eE").replaceCharacter (',', '.').getDoubleValue();
    };
    for (int i : { 2, 3, 8 })
        knobs[(size_t) i].slider.valueFromTextFunction = [number] (const String& t) { return number (t) / 100.0; };
    knobs[7].slider.valueFromTextFunction = [number] (const String& t) { const double v = number (t); return v < 100.0 ? v * 1000.0 : v; };
    for (int i : { 0, 1, 4, 5, 6 })
        knobs[(size_t) i].slider.valueFromTextFunction = [number] (const String& t) { return number (t); };
    for (auto& k : knobs)
    {
        k.slider.setTextBoxIsEditable (true);
        k.slider.setTooltip ("Drag, or click the number below to type a value");
        k.slider.updateText();
    }

    presetLabel.setText ("Preset", dontSendNotification);
    patternLabel.setText ("Pattern", dontSendNotification);
    addAndMakeVisible (presetLabel);
    addAndMakeVisible (patternLabel);

    preset.addItemList (SpatialDelayProcessor::presetNames, 1);
    preset.setSelectedItemIndex (proc.getCurrentProgram(), dontSendNotification);
    preset.onChange = [this] { proc.setCurrentProgram (preset.getSelectedItemIndex()); };
    addAndMakeVisible (preset);

    pattern.addItemList (SpatialDelayProcessor::patternNames, 1);
    addAndMakeVisible (pattern);
    patternAtt = std::make_unique<ComboAtt> (proc.apvts, "pattern", pattern);

    division.addItemList (SpatialDelayProcessor::divisionNames, 1);
    addAndMakeVisible (division);
    divisionAtt = std::make_unique<ComboAtt> (proc.apvts, "division", division);

    addAndMakeVisible (sync);
    syncAtt = std::make_unique<ButtonAtt> (proc.apvts, "sync", sync);

    // Loop: freezes the random flight just seen in the 3D view and repeats it
    loopButton.setClickingTogglesState (true);
    loopButton.setColour (TextButton::buttonColourId, colours::card);
    loopButton.setColour (TextButton::buttonOnColourId, colours::green);
    loopButton.setColour (TextButton::textColourOffId, colours::ink);
    loopButton.setColour (TextButton::textColourOnId, Colours::white);
    loopButton.setTooltip ("Random pattern: repeat the flight you just saw, instead of new random spots");
    addAndMakeVisible (loopButton);
    loopAtt = std::make_unique<ButtonAtt> (proc.apvts, "loop", loopButton);
    // dry options: echoes only (no original), or the original itself flies from the first spot at once
    for (auto* b : { &echoesOnlyButton, &flyOriginalButton })
    {
        b->setClickingTogglesState (true);
        b->setColour (TextButton::buttonColourId, colours::card);
        b->setColour (TextButton::buttonOnColourId, colours::green);
        b->setColour (TextButton::textColourOffId, colours::ink);
        b->setColour (TextButton::textColourOnId, Colours::white);
        addAndMakeVisible (*b);
    }
    echoesOnlyButton.setTooltip ("No original sound in the middle, whatever Mix says: only the echoes fly (after the delay time)");
    flyOriginalButton.setTooltip ("The original sound doesn't play in the middle: it flies from the first spot the moment you play, then the echoes follow");
    echoesOnlyAtt  = std::make_unique<ButtonAtt> (proc.apvts, "echoesOnly", echoesOnlyButton);
    flyOriginalAtt = std::make_unique<ButtonAtt> (proc.apvts, "flyOriginal", flyOriginalButton);
    for (auto* b : { &shiftBack, &shiftFwd, &startPrev, &startNext })
    {
        b->setColour (TextButton::buttonColourId, colours::card);
        b->setColour (TextButton::textColourOffId, colours::ink);
        addAndMakeVisible (*b);
    }
    for (auto* l : { &shiftLabel, &startLabel })
    {
        l->setJustificationType (Justification::centred);
        l->setFont (Font (FontOptions (12.5f)));
        addAndMakeVisible (*l);
    }
    // gauges: left = further back in time / an earlier first step
    for (auto* gauge : { &shiftGauge, &startGauge })
    {
        gauge->setColour (Slider::trackColourId, colours::green);
        gauge->setColour (Slider::backgroundColourId, colours::line);
        gauge->setColour (Slider::thumbColourId, colours::ink);
        addAndMakeVisible (*gauge);
    }
    shiftGauge.setRange (-24.0, 0.0, 1.0); shiftGauge.setValue (0.0, dontSendNotification);
    startGauge.setRange (1.0, 8.0, 1.0);   startGauge.setValue (1.0, dontSendNotification);
    // typing the head: click the text, type how many steps back (0 = at press) / which step first
    for (auto* l : { &shiftLabel, &startLabel })
    {
        l->setEditable (true, true, false);
        l->setColour (Label::textWhenEditingColourId, colours::ink);
        l->setColour (Label::backgroundWhenEditingColourId, colours::card);
        l->setColour (Label::outlineWhenEditingColourId, colours::green);
    }
    shiftLabel.setTooltip ("Click and type how many steps back the loop ends (0 = when Loop was pressed)");
    startLabel.setTooltip ("Click and type which step the loop starts from");
    auto typed = [] (const String& text)
    {
        String t;   // full-width digits count too
        for (auto c : text) t += (c >= 0xff10 && c <= 0xff19) ? (juce_wchar) ('0' + (c - 0xff10)) : c;
        t = t.retainCharacters ("0123456789.");
        return t.isEmpty() ? -1 : roundToInt (t.getDoubleValue());
    };
    shiftLabel.onTextChange = [this, typed]
    {
        const int n = typed (shiftLabel.getText());
        if (n >= 0 && proc.dsp.loopLive.load())
            proc.dsp.loopShiftReq.store (jlimit (0, proc.dsp.loopShiftMax.load(), n));
    };
    startLabel.onTextChange = [this, typed]
    {
        const int n = typed (startLabel.getText());
        const int steps = 4 << jlimit (0, 3, loopLen.getSelectedItemIndex());
        if (n >= 0) proc.dsp.loopStartReq.store (jlimit (1, steps, n) - 1);
    };
    // the box opens with just the number, selected
    shiftLabel.onEditorShow = [this]
    {
        if (auto* ed = shiftLabel.getCurrentTextEditor()) { ed->setText (String (proc.dsp.loopShiftNow.load()), false); ed->selectAll(); }
    };
    startLabel.onEditorShow = [this]
    {
        if (auto* ed = startLabel.getCurrentTextEditor()) { ed->setText (String (proc.dsp.loopStartNow.load() + 1), false); ed->selectAll(); }
    };
    shiftGauge.setTooltip ("Where the looped part ends: right = the moment Loop was pressed, left = further back");
    startGauge.setTooltip ("Which looped step plays first");
    shiftGauge.onValueChange = [this] { proc.dsp.loopShiftReq.store (- juce::roundToInt (shiftGauge.getValue())); };
    startGauge.onValueChange = [this] { proc.dsp.loopStartReq.store (juce::roundToInt (startGauge.getValue()) - 1); };
    shiftBack.setTooltip ("Loop a part that ends one step earlier");
    shiftFwd.setTooltip ("Loop a part that ends one step later (up to the moment Loop was pressed)");
    startPrev.setTooltip ("Start the loop one step earlier");
    startNext.setTooltip ("Start the loop one step later");
    shiftBack.onClick = [this] { proc.dsp.loopShiftReq.store (proc.dsp.loopShiftNow.load() + 1); };
    shiftFwd.onClick  = [this] { proc.dsp.loopShiftReq.store (std::max (0, proc.dsp.loopShiftNow.load() - 1)); };
    startPrev.onClick = [this] { proc.dsp.loopStartReq.store (proc.dsp.loopStartNow.load() - 1); };   // wraps round
    startNext.onClick = [this] { proc.dsp.loopStartReq.store (proc.dsp.loopStartNow.load() + 1); };
    loopLen.addItemList (SpatialDelayProcessor::loopLenNames, 1);
    addAndMakeVisible (loopLen);
    loopLenAtt = std::make_unique<ComboAtt> (proc.apvts, "loopLen", loopLen);

    historyBox.setTextWhenNothingSelected ("Loop history (fixed loops appear here)");
    historyBox.setTextWhenNoChoicesAvailable ("No loops yet");
    addAndMakeVisible (historyBox);
    for (auto* b : { &recallButton, &deleteButton, &saveHistButton })
    {
        b->setColour (TextButton::buttonColourId, colours::card);
        b->setColour (TextButton::textColourOffId, colours::ink);
        addAndMakeVisible (b);
    }
    recallButton.setColour (TextButton::buttonColourId, colours::ink);
    recallButton.setColour (TextButton::textColourOffId, colours::bg);
    keepButton.setColour (TextButton::buttonColourId, colours::card);
    keepButton.setColour (TextButton::textColourOffId, colours::ink);
    keepButton.setTooltip ("Lock this loop: it can't be cleared, and new loops never push it out of the history");
    saveHistButton.setTooltip ("Name the loop that is playing and keep it in the history");
    recallButton.setTooltip ("Play the chosen loop again");
    deleteButton.setTooltip ("Remove the chosen loop from the history");
    addAndMakeVisible (keepButton);
    keepButton.onClick = [this] { if (historyBox.getSelectedItemIndex() >= 0) proc.toggleKeepHistory (historyBox.getSelectedItemIndex()); };
    historyBox.onChange = [this]
    {
        const int id = historyBox.getSelectedId();
        if (id == kAllItemId || id == kAllKeptItemId) askDeleteAll (false, id == kAllKeptItemId); else updateKeepButton();
    };
    recallButton.onClick = [this] { if (historyBox.getSelectedItemIndex() >= 0) proc.recallHistory (historyBox.getSelectedItemIndex()); };
    deleteButton.onClick = [this] { askClearHistory (historyBox.getSelectedItemIndex()); };
    saveHistButton.onClick = [this] { askSaveHistory(); };

    slotBox.setTextWhenNothingSelected ("My settings (10 slots)");
    addAndMakeVisible (slotBox);
    for (auto* b : { &saveSlotButton, &loadSlotButton, &clearSlotButton })
    {
        b->setColour (TextButton::buttonColourId, colours::card);
        b->setColour (TextButton::textColourOffId, colours::ink);
        addAndMakeVisible (b);
    }
    loadSlotButton.setColour (TextButton::buttonColourId, colours::ink);
    loadSlotButton.setColour (TextButton::textColourOffId, colours::bg);
    lockSlotButton.setColour (TextButton::buttonColourId, colours::card);
    lockSlotButton.setColour (TextButton::textColourOffId, colours::ink);
    lockSlotButton.setTooltip ("Lock this slot so it can't be overwritten or cleared");
    addAndMakeVisible (lockSlotButton);
    lockSlotButton.onClick  = [this] { proc.toggleLockSlot (slotBox.getSelectedItemIndex()); };
    saveSlotButton.onClick  = [this] { askSaveSlot (slotBox.getSelectedItemIndex()); };
    loadSlotButton.onClick  = [this] { proc.loadSlot (slotBox.getSelectedItemIndex()); };
    clearSlotButton.onClick = [this] { askClearSlot (slotBox.getSelectedItemIndex()); };
    slotBox.onChange = [this]
    {
        if (slotBox.getSelectedId() == kAllItemId || slotBox.getSelectedId() == kAllKeptItemId) { askDeleteAll (true, slotBox.getSelectedId() == kAllKeptItemId); return; }
        const auto s = proc.getSlots();
        const int i = slotBox.getSelectedItemIndex();
        const bool used = juce::isPositiveAndBelow (i, (int) s.size()) && s[(size_t) i].used;
        const bool locked = used && s[(size_t) i].locked;
        loadSlotButton.setEnabled (used);
        clearSlotButton.setEnabled (used && ! locked);
        saveSlotButton.setEnabled (i >= 0 && ! locked);
        lockSlotButton.setEnabled (used);
        lockSlotButton.setButtonText (locked ? "Locked" : "Lock");
        lockSlotButton.setColour (TextButton::buttonColourId, locked ? colours::green : colours::card);
    };

    setSize (880, 816);
    timerCallback();
    startTimerHz (10);
}

SpatialDelayEditor::~SpatialDelayEditor()
{
    setLookAndFeel (nullptr);
}

void SpatialDelayEditor::refreshSlots()
{
    const auto s = proc.getSlots();
    int keep = slotBox.getSelectedItemIndex();
    if (keep < 0) keep = juce::jmax (0, proc.getCurrentSlot());
    slotBox.clear (juce::dontSendNotification);
    for (int i = 0; i < (int) s.size(); ++i)
        slotBox.addItem (juce::String (i + 1) + ".  " + (s[(size_t) i].used ? s[(size_t) i].name + "   (" + s[(size_t) i].time + ")" + (s[(size_t) i].locked ? "   [locked]" : "") : juce::String ("(empty)")), i + 1);
    int lockedCount = 0, usedCount = 0;
    for (auto& sv : s) { usedCount += sv.used ? 1 : 0; lockedCount += sv.locked ? 1 : 0; }
    if (usedCount > 0) slotBox.addSeparator();
    if (usedCount > lockedCount)
        slotBox.addItem (lockedCount > 0 ? "Clear all (locked slots stay)" : "Clear all", kAllItemId);
    if (lockedCount > 0)
        slotBox.addItem ("Clear all, including locked slots", kAllKeptItemId);
    slotBox.setSelectedItemIndex (juce::jmin (keep, (int) s.size() - 1), juce::dontSendNotification);
    slotBox.onChange();
}

void SpatialDelayEditor::askSaveSlot (int index)
{
    if (index < 0) return;
    const auto s = proc.getSlots();
    const bool used = s[(size_t) index].used;
    slotDialog = std::make_unique<juce::AlertWindow> (
        "Save to slot " + juce::String (index + 1),
        used ? "This replaces \"" + s[(size_t) index].name + "\"." : juce::String ("Name this setting:"),
        juce::MessageBoxIconType::NoIcon, this);
    slotDialog->addTextEditor ("name", used ? s[(size_t) index].name : proc.autoSlotName(), "Name");
    slotDialog->addButton (used ? "Replace" : "Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
    slotDialog->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    // the result arrives asynchronously, possibly after the editor was closed: SafePointer guards it
    slotDialog->enterModalState (true, juce::ModalCallbackFunction::create (
        [safe = juce::Component::SafePointer<SpatialDelayEditor> (this), index] (int result)
        {
            if (auto* ed = safe.getComponent())
            {
                if (result == 1 && ed->slotDialog != nullptr)
                    ed->proc.saveSlot (index, ed->slotDialog->getTextEditorContents ("name"));
                ed->slotDialog.reset();
            }
        }));
}

void SpatialDelayEditor::askDeleteAll (bool slotsNotHistory, bool includeKept)
{
    slotDialog = std::make_unique<juce::AlertWindow> (
        slotsNotHistory ? "Clear all slots" : "Clear all loops",
        slotsNotHistory ? (includeKept ? juce::String ("Every slot will be cleared in all projects, locked ones too. This can't be undone.")
                                       : juce::String ("Every slot that is not locked will be cleared, in all projects. Locked slots stay."))
                        : (includeKept ? juce::String ("Every loop in the history will be cleared, locked ones too. This can't be undone.")
                                       : juce::String ("Every loop in the history that is not locked will be cleared. Locked loops stay.")),
        juce::MessageBoxIconType::WarningIcon, this);
    slotDialog->addButton (includeKept ? "Clear everything" : "Clear all", 1);
    slotDialog->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    slotDialog->enterModalState (true, juce::ModalCallbackFunction::create (
        [safe = juce::Component::SafePointer<SpatialDelayEditor> (this), slotsNotHistory, includeKept] (int result)
        {
            if (auto* ed = safe.getComponent())
            {
                if (result == 1) { if (slotsNotHistory) ed->proc.clearAllSlots (includeKept); else ed->proc.deleteAllHistory (includeKept); }
                ed->shownHistoryVersion = -1;   // redraw both lists (also puts the selection back after Cancel)
                ed->shownSlotsVersion = -1;
                ed->slotDialog.reset();
            }
        }));
}

void SpatialDelayEditor::askClearSlot (int index)
{
    const auto s = proc.getSlots();
    if (index < 0 || ! s[(size_t) index].used) return;
    slotDialog = std::make_unique<juce::AlertWindow> (
        "Clear slot " + juce::String (index + 1), "\"" + s[(size_t) index].name + "\" will be removed from all projects.",
        juce::MessageBoxIconType::QuestionIcon, this);
    slotDialog->addButton ("Clear", 1, juce::KeyPress (juce::KeyPress::returnKey));
    slotDialog->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    slotDialog->enterModalState (true, juce::ModalCallbackFunction::create (
        [safe = juce::Component::SafePointer<SpatialDelayEditor> (this), index] (int result)
        {
            if (auto* ed = safe.getComponent())
            {
                if (result == 1) ed->proc.clearSlot (index);
                ed->slotDialog.reset();
            }
        }));
}

void SpatialDelayEditor::askSaveHistory()
{
    const auto h = proc.getHistory();
    juce::String current;
    bool currentLocked = false;
    for (auto& it : h.items) if (it.id == h.currentId) { current = it.name; currentLocked = it.kept; }
    slotDialog = std::make_unique<juce::AlertWindow> (
        "Save the playing loop",
        currentLocked ? juce::String ("Its entry is locked, so it is saved as a new loop. Name it:") : juce::String ("Name this loop:"),
        juce::MessageBoxIconType::NoIcon, this);
    slotDialog->addTextEditor ("name", current.isNotEmpty() && ! currentLocked ? current : proc.autoHistoryName(), "Name");
    slotDialog->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
    slotDialog->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    slotDialog->enterModalState (true, juce::ModalCallbackFunction::create (
        [safe = juce::Component::SafePointer<SpatialDelayEditor> (this)] (int result)
        {
            if (auto* ed = safe.getComponent())
            {
                if (result == 1 && ed->slotDialog != nullptr)
                    ed->proc.saveHistory (ed->slotDialog->getTextEditorContents ("name"));
                ed->slotDialog.reset();
            }
        }));
}

void SpatialDelayEditor::askClearHistory (int index)
{
    const auto h = proc.getHistory();
    if (! juce::isPositiveAndBelow (index, (int) h.items.size()) || h.items[(size_t) index].kept) return;
    const auto& it = h.items[(size_t) index];
    slotDialog = std::make_unique<juce::AlertWindow> (
        "Clear loop " + juce::String (index + 1),
        "\"" + (it.name.isNotEmpty() ? it.name : juce::String (it.steps) + " steps " + it.time) + "\" will be removed from the history.",
        juce::MessageBoxIconType::QuestionIcon, this);
    slotDialog->addButton ("Clear", 1, juce::KeyPress (juce::KeyPress::returnKey));
    slotDialog->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    slotDialog->enterModalState (true, juce::ModalCallbackFunction::create (
        [safe = juce::Component::SafePointer<SpatialDelayEditor> (this), index] (int result)
        {
            if (auto* ed = safe.getComponent())
            {
                if (result == 1) ed->proc.clearHistory (index);
                ed->slotDialog.reset();
            }
        }));
}

void SpatialDelayEditor::updateKeepButton()
{   // the history's Lock / Save / Load / Clear, like My settings
    const auto h = proc.getHistory();
    const int i = historyBox.getSelectedItemIndex();
    const bool has = juce::isPositiveAndBelow (i, (int) h.items.size());
    const bool locked = has && h.items[(size_t) i].kept;
    keepButton.setEnabled (has);
    keepButton.setButtonText (locked ? "Locked" : "Lock");
    keepButton.setColour (juce::TextButton::buttonColourId, locked ? colours::green : colours::card);
    recallButton.setEnabled (has);
    deleteButton.setEnabled (has && ! locked);
    saveHistButton.setEnabled (proc.apvts.getRawParameterValue ("loop")->load() > 0.5f
                               && (int) proc.apvts.getRawParameterValue ("pattern")->load() == sd::Random);
}

void SpatialDelayEditor::refreshHistory()
{
    const auto h = proc.getHistory();
    const int keep = historyBox.getSelectedItemIndex();
    historyBox.clear (juce::dontSendNotification);
    int current = -1;
    for (int i = 0; i < (int) h.items.size(); ++i)
    {
        const auto& it = h.items[(size_t) i];
        const bool playing = it.id == h.currentId && proc.apvts.getRawParameterValue ("loop")->load() > 0.5f;
        const juce::String what = it.name.isNotEmpty() ? it.name + "   (" + juce::String (it.steps) + " steps, " + it.time + ")"
                                                       : juce::String (it.steps) + " steps   " + it.time;
        historyBox.addItem (juce::String (i + 1) + ".  " + what + (it.kept ? "   [locked]" : "") + (playing ? "   (playing)" : ""), i + 1);
        if (it.id == h.currentId) current = i;
    }
    const int sel = current >= 0 ? current : juce::jmin (keep, (int) h.items.size() - 1);
    if (sel >= 0) historyBox.setSelectedItemIndex (sel, juce::dontSendNotification);
    int keptCount = 0;
    for (auto& it : h.items) keptCount += it.kept ? 1 : 0;
    if (! h.items.empty()) historyBox.addSeparator();
    if ((int) h.items.size() > keptCount)
        historyBox.addItem (keptCount > 0 ? "Clear all (locked loops stay)" : "Clear all", kAllItemId);
    if (keptCount > 0)
        historyBox.addItem ("Clear all, including locked loops", kAllKeptItemId);
    if (h.allKeptSkipped)   // a note at the end of the list
        historyBox.addSectionHeading ("All 10 locked: the last loop was not recorded");
    updateKeepButton();
}

void SpatialDelayEditor::timerCallback()
{
    const bool loopOn = proc.apvts.getRawParameterValue ("loop")->load() > 0.5f;
    const int v = proc.historyVersion.load() * 2 + (loopOn ? 1 : 0);
    if (v != shownHistoryVersion) { shownHistoryVersion = v; refreshHistory(); }
    if (proc.slotsVersion.load() != shownSlotsVersion) { shownSlotsVersion = proc.slotsVersion.load(); refreshSlots(); }

    const bool synced = sync.getToggleState();
    knobs[0].slider.setEnabled (! synced);
    division.setEnabled (synced);
    const bool random = pattern.getSelectedItemIndex() == sd::Random;
    knobs[5].slider.setEnabled (! random);
    loopButton.setEnabled (random);
    loopLen.setEnabled (random);
    loopButton.setButtonText (loopButton.getToggleState() ? "Looping (click to release)" : "Loop this flight");
    updateKeepButton();   // Save is only for a loop that is playing
    // loop head controls: only while a loop plays; the range only for a loop just taken from the flight
    const bool looping = random && loopButton.getToggleState();
    const int steps = 4 << juce::jlimit (0, 3, loopLen.getSelectedItemIndex());   // 4, 8, 16, 32
    const int sh = proc.dsp.loopShiftNow.load(), mx = proc.dsp.loopShiftMax.load();
    const bool live = proc.dsp.loopLive.load();
    shiftBack.setEnabled (looping && live && sh < mx);
    shiftFwd.setEnabled (looping && live && sh > 0);
    startPrev.setEnabled (looping);
    startNext.setEnabled (looping);
    if (! shiftLabel.isBeingEdited())
    shiftLabel.setText (! looping ? "Ends: -" : ! live ? "Ends: (recalled)" : sh == 0 ? "Ends: at press" : "Ends: " + juce::String (sh) + " earlier",
                        juce::dontSendNotification);
    if (! startLabel.isBeingEdited())
    startLabel.setText (looping ? "Start: " + juce::String (proc.dsp.loopStartNow.load() + 1) + " / " + juce::String (steps) : "Start: -", juce::dontSendNotification);
    // gauges follow the loop in use (unless being dragged)
    const int mxShown = looping && live ? mx : 0;
    if (shiftGauge.getMinimum() != -std::max (1, mxShown)) shiftGauge.setRange (-std::max (1, mxShown), 0.0, 1.0);
    if (startGauge.getMaximum() != steps) startGauge.setRange (1.0, steps, 1.0);
    if (! shiftGauge.isMouseButtonDown()) shiftGauge.setValue (-sh, juce::dontSendNotification);
    if (! startGauge.isMouseButtonDown()) startGauge.setValue (proc.dsp.loopStartNow.load() + 1, juce::dontSendNotification);
    shiftGauge.setEnabled (looping && live && mx > 0);
    if (shiftLabel.isEditable() != (looping && live && mx > 0)) shiftLabel.setEditable (looping && live && mx > 0, looping && live && mx > 0, false);
    if (startLabel.isEditable() != looping) startLabel.setEditable (looping, looping, false);
    startGauge.setEnabled (looping);
    for (auto* l : { &shiftLabel, &startLabel }) l->setColour (juce::Label::textColourId, looping ? colours::ink : colours::ink.withAlpha (0.4f));
}

void SpatialDelayEditor::paint (juce::Graphics& g)
{
    g.fillAll (colours::bg);
    auto top = getLocalBounds().removeFromTop (56);
    g.setColour (colours::green);
    g.fillRect (top);
    g.setColour (juce::Colour (0xfffff6ee));
    {   // fish mark, left of the title: an "@" body with a triangular tail
        static const juce::Path fish = []
        {
            juce::Path p;
            p.addEllipse (35.0f - 8.5f, 47.0f - 8.5f, 17.0f, 17.0f);
            p.addPath (juce::Drawable::parseSVGPath ("M44 38 V49 C44 56 53 57 57 49 A22 22 0 1 0 50 63 L84 12 L91 74 L66 57"));
            p.addPath (juce::Drawable::parseSVGPath ("M72 56 L83 37 L85 64 Z"));
            return p;
        }();
        const auto box = juce::Rectangle<float> (8.0f, 2.0f, 56.0f, 44.0f);
        const auto fit = juce::RectanglePlacement (juce::RectanglePlacement::centred)
                             .getTransformToFit (juce::Rectangle<float> (9.0f, 9.0f, 86.0f, 69.0f), box);
        auto drawn = fish;
        drawn.applyTransform (fit);
        g.strokePath (drawn, juce::PathStrokeType (2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
    g.setFont (juce::Font (juce::FontOptions().withHeight (30.0f).withStyle ("Bold")));
    g.drawText ("3D DELAY", top.withTrimmedLeft (80).withTrimmedRight (18), juce::Justification::centredLeft);
    g.setFont (13.0f);
    g.drawText ("Binaural repeats - use headphones", top.reduced (18, 0), juce::Justification::centredRight);

    g.setColour (colours::card);
    g.fillRoundedRectangle (juce::Rectangle<float> (500, 68, 368, 736), 14.0f);
}

void SpatialDelayEditor::resized()
{
    view.setBounds (12, 68, 476, 736);

    auto panel = juce::Rectangle<int> (500, 68, 368, 736).reduced (14);
    auto row = [&] (int h) { auto r = panel.removeFromTop (h); panel.removeFromTop (8); return r; };

    auto r1 = row (30);
    presetLabel.setBounds (r1.removeFromLeft (70));
    preset.setBounds (r1);
    auto r2 = row (30);
    patternLabel.setBounds (r2.removeFromLeft (70));
    pattern.setBounds (r2);
    auto r3 = row (30);
    sync.setBounds (r3.removeFromLeft (130));
    division.setBounds (r3);
    auto r3b = row (30);
    echoesOnlyButton.setBounds (r3b.removeFromLeft ((r3b.getWidth() - 8) / 2));
    r3b.removeFromLeft (8);
    flyOriginalButton.setBounds (r3b);
    auto r4 = row (30);
    loopButton.setBounds (r4.removeFromLeft (200));
    r4.removeFromLeft (8);
    loopLen.setBounds (r4);
    for (auto [label, back, gauge, fwd] : { std::tuple { &shiftLabel, &shiftBack, &shiftGauge, &shiftFwd },
                                            std::tuple { &startLabel, &startPrev, &startGauge, &startNext } })
    {
        auto r = row (30);
        label->setBounds (r.removeFromLeft (118));
        back->setBounds (r.removeFromLeft (28));
        fwd->setBounds (r.removeFromRight (28));
        gauge->setBounds (r.reduced (4, 0));
    }
    // loop history and My settings: the same list + Lock / Save / Load / Clear
    for (auto [box, buttons] : { std::pair { &historyBox, std::array<juce::Button*, 4> { &keepButton, &saveHistButton, &recallButton, &deleteButton } },
                                 std::pair { &slotBox,    std::array<juce::Button*, 4> { &lockSlotButton, &saveSlotButton, &loadSlotButton, &clearSlotButton } } })
    {
        box->setBounds (row (30));
        auto rb = row (30);
        const int bw = (rb.getWidth() - 18) / 4;
        for (auto* b : buttons)
        {
            b->setBounds (rb.removeFromLeft (bw));
            rb.removeFromLeft (6);
        }
    }
    panel.removeFromTop (6);

    const int cols = 3, cw = panel.getWidth() / cols, ch = panel.getHeight() / 3;
    for (int i = 0; i < (int) knobs.size(); ++i)
    {
        auto cell = juce::Rectangle<int> (panel.getX() + (i % cols) * cw, panel.getY() + (i / cols) * ch, cw, ch).reduced (4);
        knobs[(size_t) i].label.setBounds (cell.removeFromTop (18));
        knobs[(size_t) i].slider.setBounds (cell);
    }
}
