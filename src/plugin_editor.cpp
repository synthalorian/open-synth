#include "plugin_editor.h"
#include "plugin_processor.h"
#include "preset_library_full.h"
#include "preset_data.h"
#include "user_preset_manager.h"
#include "fx_engine.h"
#include "synth_engine.h"
#include "arpeggiator.h"
#include <algorithm>

namespace opensynth {

// Forward declaration — defined in preset_data.cpp
juce::File getSampleManifestPath(const char* id);

// ── SynthKnob ───────────────────────────────────────────────────────────────

SynthKnob::SynthKnob(const juce::String& name, juce::Colour accent)
    : juce::Slider(juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox),
      name_(name), accent_(accent)
{
    setRange(0.0, 1.0, 0.01);
    setPopupDisplayEnabled(true, true, nullptr);
}

void SynthKnob::paint(juce::Graphics& g)
{
    auto bounds = getLocalBounds().toFloat();
    const auto labelRow = bounds.removeFromBottom(14.0f);
    float size = juce::jmin(bounds.getWidth(), bounds.getHeight()) - 12.0f;
    float cx = bounds.getCentreX();
    float cy = bounds.getCentreY();
    float radius = size * 0.5f;

    // Glow effect behind knob
    juce::Path glow;
    glow.addCentredArc(cx, cy, radius + 6, radius + 6, 0.0f, 0.0f, 6.283f, true);
    g.setColour(accent_.withAlpha(0.08f));
    g.fillPath(glow);

    g.setColour(SynthColors::surface());
    g.fillEllipse(cx - radius, cy - radius, size, size);

    // Outer ring
    g.setColour(accent_.withAlpha(0.4f));
    g.drawEllipse(cx - radius, cy - radius, size, size, 1.5f);

    float value = (float)valueToProportionOfLength(getValue());
    float startAngle = 2.356f;
    float endAngle = startAngle + value * 4.712f;

    // Path arcs are measured from the top, the dot below from the x axis.
    const float quarter = juce::MathConstants<float>::halfPi;
    juce::Path arc;
    arc.addCentredArc(cx, cy, radius - 3, radius - 3, 0.0f, startAngle + quarter, endAngle + quarter, true);
    g.setColour(accent_);
    g.strokePath(arc, juce::PathStrokeType(4.0f));

    juce::Path arcDim;
    arcDim.addCentredArc(cx, cy, radius - 3, radius - 3, 0.0f, endAngle + quarter, startAngle + 4.712f + quarter, true);
    g.setColour(SynthColors::gridLine());
    g.strokePath(arcDim, juce::PathStrokeType(2.0f));

    // Value indicator dot
    float dotAngle = endAngle;
    float dotX = cx + (radius - 8) * std::cos(dotAngle);
    float dotY = cy + (radius - 8) * std::sin(dotAngle);
    g.setColour(accent_.brighter());
    g.fillEllipse(dotX - 3, dotY - 3, 6, 6);

    g.setColour(SynthColors::textDim());
    g.setFont(juce::Font(juce::FontOptions(10.0f)));
    g.drawFittedText(name_, labelRow.toNearestInt(), juce::Justification::centred, 1, 0.7f);

    // Value display centered inside the knob
    float val = static_cast<float>(getValue());
    float range = static_cast<float>(getMaximum() - getMinimum());
    juce::String valText;
    if (range <= 0.0f)
        valText = "";
    else if (getInterval() >= 1.0f)
        valText = juce::String(static_cast<int>(std::round(val)));
    else if (range > 100.0f)
    {
        // juce::String(val, 0) means "all digits", not "no decimals"
        const bool fraction = std::abs(val) < 100.0f && std::abs(val - std::round(val)) >= 0.05f;
        valText = fraction ? juce::String(val, 1) : juce::String(juce::roundToInt(val));
    }
    else if (range > 10.0f)
        valText = juce::String(val, 1);
    else
        valText = juce::String(val, 2);

    g.setColour(SynthColors::text().withAlpha(0.85f));
    g.setFont(juce::Font(juce::FontOptions(9.0f)));
    g.drawText(valText, cx - radius, cy - 4, size, 10, juce::Justification::centred);
}

void SynthKnob::resized() {}

// Spread knobs evenly over the panel, below its title and selector row.
static void layoutKnobRow(const juce::Component& panel, std::initializer_list<juce::Component*> knobs, int top = 66)
{
    const int count = static_cast<int>(knobs.size());
    if (count == 0) return;
    const int gap = 6;
    const int width = (panel.getWidth() - 24 - gap * (count - 1)) / count;
    const int height = juce::jmin(panel.getHeight() - top - 8, 84);
    int x = 12;
    for (auto* knob : knobs)
    {
        knob->setBounds(x, top, width, height);
        x += width + gap;
    }
}

// ── OscPanel ────────────────────────────────────────────────────────────────

OscPanel::OscPanel(juce::AudioProcessorValueTreeState& apvts, int oscIndex)
    : apvts_(apvts), oscIndex_(oscIndex),
      octaveKnob_("Octave", SynthColors::neonPurple()),
      detuneKnob_("Detune", SynthColors::hotPink()),
      volumeKnob_("Volume", SynthColors::neonYellow()),
      pulseWidthKnob_("PW", SynthColors::hotPink())
{
    addAndMakeVisible(octaveKnob_);
    addAndMakeVisible(detuneKnob_);
    addAndMakeVisible(volumeKnob_);
    addAndMakeVisible(pulseWidthKnob_);

    // One item per waveform parameter value (0-23, engine/Dart ids), so the
    // ComboBoxAttachment maps item index == parameter value.
    waveformSelector_.addItemList({"Sine", "Saw", "Square", "Triangle", "Noise", "Pulse",
        "WT Piano", "WT Guitar", "WT Choir", "WT Brass", "WT Strings", "WT Woodwind",
        "WT Organ", "WT Bell", "WT Synth Bass", "WT Synth Lead", "WT Pad", "WT E.Piano",
        "PM Karplus", "PM Karplus Bright", "PM Karplus Bass", "PM Mallet",
        "PM Vibraphone", "PM Steel"}, 1);
    addAndMakeVisible(waveformSelector_);

    juce::String prefix = oscIndex == 1 ? "osc1" : "osc2";
    waveformAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        apvts_, prefix + "Waveform", waveformSelector_);
    octaveAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts_, prefix + "Octave", octaveKnob_);
    detuneAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts_, prefix + "Detune", detuneKnob_);
    volumeAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts_, prefix + "Volume", volumeKnob_);
    pulseWidthAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts_, prefix + "PulseWidth", pulseWidthKnob_);

    if (auto* wave = apvts_.getParameter(prefix + "Waveform"))
    {
        waveformWatcher_ = std::make_unique<juce::ParameterAttachment>(*wave, [this](float w) {
            const bool isPulse = juce::roundToInt(w) == 5;  // Dart pulse id
            pulseWidthKnob_.setEnabled(isPulse);
            pulseWidthKnob_.setAlpha(isPulse ? 1.0f : 0.35f);
        });
        waveformWatcher_->sendInitialUpdate();
    }
}

void OscPanel::paint(juce::Graphics& g)
{
    auto b = getLocalBounds().toFloat();
    g.setColour(SynthColors::card());
    g.fillRoundedRectangle(b, 8.0f);

    // Neon border glow
    g.setColour(SynthColors::neonPurple().withAlpha(0.3f));
    g.drawRoundedRectangle(b.reduced(1.0f), 8.0f, 1.5f);

    g.setColour(SynthColors::neonPurple());
    g.setFont(juce::Font(juce::FontOptions(14.0f, juce::Font::bold)));
    juce::String title = oscIndex_ == 1 ? "OSCILLATOR 1" : "OSCILLATOR 2";
    g.drawText(title, 12, 8, 120, 20, juce::Justification::left);
    g.setColour(SynthColors::gridLine());
    g.drawHorizontalLine(32, 8, getWidth() - 8);
}

void OscPanel::resized()
{
    waveformSelector_.setBounds(12, 38, getWidth() - 24, 24);
    layoutKnobRow(*this, {&octaveKnob_, &detuneKnob_, &volumeKnob_, &pulseWidthKnob_});
}

// ── FilterPanel ─────────────────────────────────────────────────────────────

FilterPanel::FilterPanel(juce::AudioProcessorValueTreeState& apvts)
    : apvts_(apvts),
      cutoffKnob_("Cutoff", SynthColors::cyan()),
      resonanceKnob_("Resonance", SynthColors::cyan()),
      envAmtKnob_("Env Amt", SynthColors::hotPink()),
      driveKnob_("Drive", SynthColors::neonYellow())
{
    addAndMakeVisible(cutoffKnob_);
    addAndMakeVisible(resonanceKnob_);
    addAndMakeVisible(envAmtKnob_);
    addAndMakeVisible(driveKnob_);

    cutoffAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts_, "filterCutoff", cutoffKnob_);
    resonanceAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts_, "filterResonance", resonanceKnob_);
    envAmtAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts_, "filterEnvAmt", envAmtKnob_);
    driveAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts_, "filterDrive", driveKnob_);
}

void FilterPanel::paint(juce::Graphics& g)
{
    g.setColour(SynthColors::card());
    g.fillRoundedRectangle(getLocalBounds().toFloat(), 8.0f);
    g.setColour(SynthColors::cyan());
    g.setFont(juce::Font(juce::FontOptions(14.0f)));
    g.drawText("FILTER", 12, 8, 100, 20, juce::Justification::left);
    g.setColour(SynthColors::gridLine());
    g.drawHorizontalLine(32, 8, getWidth() - 8);
}

void FilterPanel::resized()
{
    layoutKnobRow(*this, {&cutoffKnob_, &resonanceKnob_, &envAmtKnob_, &driveKnob_}, 52);
}

// ── EnvelopePanel ───────────────────────────────────────────────────────────

EnvelopePanel::EnvelopePanel(juce::AudioProcessorValueTreeState& apvts, const juce::String& name)
    : apvts_(apvts), name_(name),
      attackKnob_("Attack", SynthColors::neonYellow()),
      decayKnob_("Decay", SynthColors::neonYellow()),
      sustainKnob_("Sustain", SynthColors::neonYellow()),
      releaseKnob_("Release", SynthColors::neonYellow())
{
    addAndMakeVisible(attackKnob_);
    addAndMakeVisible(decayKnob_);
    addAndMakeVisible(sustainKnob_);
    addAndMakeVisible(releaseKnob_);

    juce::String prefix = name == "AMP" ? "amp" : "filter";
    attackAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts_, prefix + "Attack", attackKnob_);
    decayAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts_, prefix + "Decay", decayKnob_);
    sustainAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts_, prefix + "Sustain", sustainKnob_);
    releaseAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts_, prefix + "Release", releaseKnob_);
}

void EnvelopePanel::paint(juce::Graphics& g)
{
    g.setColour(SynthColors::card());
    g.fillRoundedRectangle(getLocalBounds().toFloat(), 8.0f);
    g.setColour(SynthColors::neonYellow());
    g.setFont(juce::Font(juce::FontOptions(14.0f)));
    g.drawText(name_ + " ENVELOPE", 12, 8, 200, 20, juce::Justification::left);
    g.setColour(SynthColors::gridLine());
    g.drawHorizontalLine(32, 8, getWidth() - 8);
}

void EnvelopePanel::resized()
{
    layoutKnobRow(*this, {&attackKnob_, &decayKnob_, &sustainKnob_, &releaseKnob_}, 52);
}

// ── FxSlotPanel ─────────────────────────────────────────────────────────────

FxSlotPanel::FxSlotPanel(juce::AudioProcessorValueTreeState& apvts, int slotIndex)
    : apvts_(apvts), slotIndex_(slotIndex),
      paramKnobs_{{"P1", SynthColors::neonPurple()}, {"P2", SynthColors::hotPink()},
                   {"P3", SynthColors::cyan()}, {"P4", SynthColors::neonYellow()}}
{
    enabledButton_.setButtonText("ON");
    enabledButton_.setColour(juce::ToggleButton::tickColourId, SynthColors::neonPurple());
    addAndMakeVisible(enabledButton_);

    populateFxTypes();
    addAndMakeVisible(typeSelector_);

    for (auto& knob : paramKnobs_)
        addAndMakeVisible(knob);

    juce::String prefix = "fx" + juce::String(slotIndex);
    enabledAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
        apvts_, prefix + "Enabled", enabledButton_);
    typeAttach_ = std::make_unique<MenuAttachment>(apvts_, prefix + "Type", typeSelector_);
    typeAttach_->onValueShown = [this](int type) { updateParamLabels(type); };

    for (int i = 0; i < 4; ++i)
    {
        paramAttaches_[i] = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
            apvts_, prefix + "Param" + juce::String(i), paramKnobs_[i]);
    }

    // Initialize knob labels from current type
    updateParamLabels(typeSelector_.getSelectedId() - 1);
}

void FxSlotPanel::populateFxTypes()
{
    typeSelector_.addItem("None", 1);

    typeSelector_.addSectionHeading("── Modulation ──");
    typeSelector_.addItem("Chorus", 2);
    typeSelector_.addItem("Chorus Ensemble", 35);
    typeSelector_.addItem("Dimension D", 36);
    typeSelector_.addItem("Flanger", 6);
    typeSelector_.addItem("Phaser", 5);
    typeSelector_.addItem("Uni-Vibe", 34);
    typeSelector_.addItem("Tremolo", 12);
    typeSelector_.addItem("Vibrato", 32);
    typeSelector_.addItem("Auto-Pan", 33);
    typeSelector_.addItem("Rotary", 11);

    typeSelector_.addSectionHeading("── Delay ──");
    typeSelector_.addItem("Delay", 3);
    typeSelector_.addItem("Multi-tap Delay", 17);
    typeSelector_.addItem("Ping-Pong Delay", 18);
    typeSelector_.addItem("Tape Delay", 38);
    typeSelector_.addItem("Analog Delay", 39);
    typeSelector_.addItem("Diffusion Delay", 40);
    typeSelector_.addItem("Reverse Delay", 37);
    typeSelector_.addItem("Grain Delay", 65);

    typeSelector_.addSectionHeading("── Reverb ──");
    typeSelector_.addItem("Reverb", 4);
    typeSelector_.addItem("Room Reverb", 41);
    typeSelector_.addItem("Hall Reverb", 42);
    typeSelector_.addItem("Plate Reverb", 43);
    typeSelector_.addItem("Spring Reverb", 19);
    typeSelector_.addItem("Shimmer Reverb", 44);
    typeSelector_.addItem("Gated Reverb", 20);
    typeSelector_.addItem("Non-Linear Reverb", 45);

    typeSelector_.addSectionHeading("── Distortion ──");
    typeSelector_.addItem("Drive", 8);
    typeSelector_.addItem("Distortion", 24);
    typeSelector_.addItem("Overdrive", 25);
    typeSelector_.addItem("Fuzz", 26);
    typeSelector_.addItem("Tube Drive", 27);

    typeSelector_.addSectionHeading("── Filter ──");
    typeSelector_.addItem("EQ", 9);
    typeSelector_.addItem("Graphic EQ", 58);
    typeSelector_.addItem("Parametric EQ", 59);
    typeSelector_.addItem("Resonant Filter", 28);
    typeSelector_.addItem("Formant Filter", 29);
    typeSelector_.addItem("Comb Filter", 30);
    typeSelector_.addItem("Wah-Wah", 60);
    typeSelector_.addItem("Auto-Wah", 13);

    typeSelector_.addSectionHeading("── Dynamics ──");
    typeSelector_.addItem("Compressor", 7);
    typeSelector_.addItem("Multiband Comp", 52);
    typeSelector_.addItem("Limiter", 10);
    typeSelector_.addItem("Maximizer", 61);
    typeSelector_.addItem("Noise Gate", 49);
    typeSelector_.addItem("De-Esser", 50);
    typeSelector_.addItem("Transient Shaper", 51);

    typeSelector_.addSectionHeading("── Pitch ──");
    typeSelector_.addItem("Pitch Shift", 16);
    typeSelector_.addItem("Harmonizer", 46);
    typeSelector_.addItem("Octaver", 47);
    typeSelector_.addItem("Detune", 48);
    typeSelector_.addItem("Ring Mod", 15);
    typeSelector_.addItem("Talk Box", 31);
    typeSelector_.addItem("Vocoder", 23);

    typeSelector_.addSectionHeading("── Amp & Cabinet ──");
    typeSelector_.addItem("Amp Sim", 21);
    typeSelector_.addItem("Cabinet Sim", 57);

    typeSelector_.addSectionHeading("── Lo-Fi & Simulation ──");
    typeSelector_.addItem("Bitcrusher", 14);
    typeSelector_.addItem("Lo-Fi", 53);
    typeSelector_.addItem("Vinyl Sim", 54);
    typeSelector_.addItem("Radio Sim", 55);
    typeSelector_.addItem("Telephone Sim", 56);

    typeSelector_.addSectionHeading("── Spatial ──");
    typeSelector_.addItem("Stereo Widener", 22);
    typeSelector_.addItem("Stereo Imager", 63);
    typeSelector_.addItem("Exciter", 62);
    typeSelector_.addItem("Resonator", 64);
    typeSelector_.addItem("Spectral Freeze", 66);
}

void FxSlotPanel::paint(juce::Graphics& g)
{
    g.setColour(SynthColors::card());
    g.fillRoundedRectangle(getLocalBounds().toFloat(), 8.0f);

    juce::Colour accent = slotIndex_ == 1 ? SynthColors::neonPurple()
                         : slotIndex_ == 2 ? SynthColors::hotPink()
                         : SynthColors::cyan();
    g.setColour(accent);
    g.setFont(juce::Font(juce::FontOptions(14.0f)));
    g.drawText("FX SLOT " + juce::String(slotIndex_), 12, 8, 120, 20, juce::Justification::left);
    g.setColour(SynthColors::gridLine());
    g.drawHorizontalLine(32, 8, getWidth() - 8);
}

void FxSlotPanel::resized()
{
    enabledButton_.setBounds(12, 38, 54, 24);
    typeSelector_.setBounds(70, 38, getWidth() - 82, 24);
    layoutKnobRow(*this, {&paramKnobs_[0], &paramKnobs_[1], &paramKnobs_[2], &paramKnobs_[3]});
}

void FxSlotPanel::updateParamLabels(int fxTypeId)
{
    auto desc = opensynth::FxProcessor::getDescriptor(fxTypeId);
    for (int i = 0; i < 4; ++i)
    {
        if (i < desc.numParams)
        {
            paramKnobs_[i].setName(juce::String(desc.params[i].name));
            paramKnobs_[i].setVisible(true);
        }
        else
        {
            paramKnobs_[i].setName("");
            paramKnobs_[i].setVisible(fxTypeId == 0 ? false : true);
        }
    }
    repaint();
}

// ── ArpPanel ────────────────────────────────────────────────────────────────

ArpPanel::ArpPanel(juce::AudioProcessorValueTreeState& apvts)
    : apvts_(apvts),
      tempoKnob_("Tempo", SynthColors::neonPurple()),
      gateKnob_("Gate", SynthColors::hotPink()),
      swingKnob_("Swing", SynthColors::cyan()),
      octaveKnob_("Octave", SynthColors::neonYellow())
{
    enabledButton_.setButtonText("ARP ON");
    enabledButton_.setColour(juce::ToggleButton::tickColourId, SynthColors::neonPurple());
    addAndMakeVisible(enabledButton_);

    // The parameter reaches further (0-159), but only these are defined.
    const Arpeggiator names;
    for (int i = 0; i < Arpeggiator::PATTERN_COUNT_BUILTIN; ++i)
        patternSelector_.addItem(names.patternName(i), i + 1);
    addAndMakeVisible(patternSelector_);

    addAndMakeVisible(tempoKnob_);
    addAndMakeVisible(gateKnob_);
    addAndMakeVisible(swingKnob_);
    addAndMakeVisible(octaveKnob_);

    enabledAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
        apvts_, "arpEnabled", enabledButton_);
    patternAttach_ = std::make_unique<MenuAttachment>(apvts_, "arpPattern", patternSelector_);
    tempoAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts_, "arpTempo", tempoKnob_);
    gateAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts_, "arpGate", gateKnob_);
    swingAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts_, "arpSwing", swingKnob_);
    octaveAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts_, "arpOctave", octaveKnob_);
}

void ArpPanel::paint(juce::Graphics& g)
{
    g.setColour(SynthColors::card());
    g.fillRoundedRectangle(getLocalBounds().toFloat(), 8.0f);
    g.setColour(SynthColors::magenta());
    g.setFont(juce::Font(juce::FontOptions(14.0f)));
    g.drawText("ARPEGGIATOR", 12, 8, 120, 20, juce::Justification::left);
    g.setColour(SynthColors::gridLine());
    g.drawHorizontalLine(32, 8, getWidth() - 8);
}

void ArpPanel::resized()
{
    enabledButton_.setBounds(12, 38, 82, 24);
    patternSelector_.setBounds(98, 38, getWidth() - 110, 24);
    layoutKnobRow(*this, {&tempoKnob_, &gateKnob_, &swingKnob_, &octaveKnob_});
}

// ── RealismPanel ────────────────────────────────────────────────────────────

RealismPanel::RealismPanel(juce::AudioProcessorValueTreeState& apvts)
    : apvts_(apvts),
      bodyMixKnob_("Body Mix", SynthColors::neonPurple()),
      clickMixKnob_("Click", SynthColors::hotPink()),
      sympatheticKnob_("Sympathetic", SynthColors::cyan()),
      brightnessKnob_("Brightness", SynthColors::neonYellow())
{
    bodyTypeSelector_.addItemList({"None", "Piano", "Guitar", "Violin", "Organ", "Brass", "Plucked", "Mallet"}, 1);
    addAndMakeVisible(bodyTypeSelector_);

    addAndMakeVisible(bodyMixKnob_);
    addAndMakeVisible(clickMixKnob_);
    addAndMakeVisible(sympatheticKnob_);
    addAndMakeVisible(brightnessKnob_);

    attackCurveSelector_.addItemList({"Linear", "Exponential", "Logarithmic", "Double-Exp"}, 1);
    addAndMakeVisible(attackCurveSelector_);

    bodyTypeAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        apvts_, "realismBodyType", bodyTypeSelector_);
    bodyMixAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts_, "realismBodyMix", bodyMixKnob_);
    clickMixAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts_, "realismClickMix", clickMixKnob_);
    sympatheticAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts_, "realismSympatheticMix", sympatheticKnob_);
    brightnessAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts_, "realismBrightnessSens", brightnessKnob_);
    attackCurveAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        apvts_, "realismAttackCurve", attackCurveSelector_);
}

void RealismPanel::paint(juce::Graphics& g)
{
    g.setColour(SynthColors::card());
    g.fillRoundedRectangle(getLocalBounds().toFloat(), 8.0f);
    g.setColour(SynthColors::neonYellow());
    g.setFont(juce::Font(juce::FontOptions(14.0f)));
    g.drawText("INSTRUMENT REALISM", 12, 8, 160, 20, juce::Justification::left);
    g.setColour(SynthColors::gridLine());
    g.drawHorizontalLine(32, 8, getWidth() - 8);
}

void RealismPanel::resized()
{
    const int half = (getWidth() - 30) / 2;
    bodyTypeSelector_.setBounds(12, 38, half, 24);
    attackCurveSelector_.setBounds(18 + half, 38, half, 24);
    layoutKnobRow(*this, {&bodyMixKnob_, &clickMixKnob_, &sympatheticKnob_, &brightnessKnob_});
}

// ── MpePanel ────────────────────────────────────────────────────────────────

LfoPanel::LfoPanel(juce::AudioProcessorValueTreeState& apvts)
    : rateKnob_("Rate", SynthColors::hotPink()), depthKnob_("Depth", SynthColors::neonYellow())
{
    targetSelector_.addItemList({"Off", "Pitch", "Filter", "Volume"}, 1);
    waveformSelector_.addItemList({"Sine", "Triangle", "Saw", "Square", "Random", "Smooth random", "Drift"}, 1);
    targetSelector_.setTitle("LFO target");
    waveformSelector_.setTitle("LFO waveform");
    addAndMakeVisible(targetSelector_);
    addAndMakeVisible(waveformSelector_);
    addAndMakeVisible(rateKnob_);
    addAndMakeVisible(depthKnob_);

    targetAttach_ = std::make_unique<MenuAttachment>(apvts, "lfo1Target", targetSelector_);
    waveformAttach_ = std::make_unique<MenuAttachment>(apvts, "lfo1Waveform", waveformSelector_);
    rateAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, "lfo1Rate", rateKnob_);
    depthAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, "lfo1Depth", depthKnob_);
}

void LfoPanel::paint(juce::Graphics& g)
{
    g.setColour(SynthColors::card());
    g.fillRoundedRectangle(getLocalBounds().toFloat(), 6.0f);
    g.setColour(SynthColors::hotPink());
    g.setFont(juce::Font(juce::FontOptions(14.0f, juce::Font::bold)));
    g.drawText("LFO", 12, 8, 120, 20, juce::Justification::left);
    g.setColour(SynthColors::gridLine());
    g.drawHorizontalLine(32, 8, getWidth() - 8);
}

void LfoPanel::resized()
{
    const int half = (getWidth() - 30) / 2;
    targetSelector_.setBounds(12, 38, half, 24);
    waveformSelector_.setBounds(18 + half, 38, half, 24);
    layoutKnobRow(*this, {&rateKnob_, &depthKnob_});
}

MpePanel::MpePanel(juce::AudioProcessorValueTreeState& apvts)
    : apvts_(apvts)
    , bendRangeKnob_("Bend", SynthColors::cyan())
{
    enableButton_.setButtonText("MPE");
    enableButton_.setColour(juce::TextButton::buttonOnColourId, SynthColors::cyan());
    enableButton_.setColour(juce::TextButton::textColourOnId, SynthColors::text());
    addAndMakeVisible(enableButton_);

    zoneSelector_.addItem("Lower (Ch 1)", 1);
    zoneSelector_.addItem("Upper (Ch 16)", 2);
    addAndMakeVisible(zoneSelector_);

    addAndMakeVisible(bendRangeKnob_);

    enableAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(apvts_, "mpeEnabled", enableButton_);
    zoneAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(apvts_, "mpeZone", zoneSelector_);
    bendRangeAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts_, "mpeBendRange", bendRangeKnob_);
}

void MpePanel::paint(juce::Graphics& g)
{
    auto b = getLocalBounds().toFloat();
    g.setColour(SynthColors::card());
    g.fillRoundedRectangle(b, 6.0f);

    g.setColour(SynthColors::cyan());
    g.setFont(juce::Font(juce::FontOptions(14.0f, juce::Font::bold)));
    g.drawText("MPE", 12, 8, 120, 20, juce::Justification::left);
    g.setColour(SynthColors::gridLine());
    g.drawHorizontalLine(32, 8, getWidth() - 8);
}

void MpePanel::resized()
{
    enableButton_.setBounds(12, 38, 60, 24);
    zoneSelector_.setBounds(78, 38, getWidth() - 90, 24);
    bendRangeKnob_.setBounds(12, 66, 76, juce::jmin(getHeight() - 74, 84));
}

// ── PerformanceMeter ────────────────────────────────────────────────────────

PerformanceMeter::PerformanceMeter()
{
    startTimerHz(10);
}

void PerformanceMeter::setVoiceCount(int count) { voiceCount_ = count; }
void PerformanceMeter::setCpuLoad(float load) { cpuLoad_ = load; }

void PerformanceMeter::timerCallback() { repaint(); }

void PerformanceMeter::paint(juce::Graphics& g)
{
    auto b = getLocalBounds().toFloat();

    g.setColour(SynthColors::card());
    g.fillRoundedRectangle(b, 6.0f);

    // CPU bar
    float cpuNorm = juce::jlimit(0.0f, 1.0f, cpuLoad_ / 100.0f);
    juce::Colour cpuColor = cpuNorm < 0.5f ? SynthColors::neonPurple()
                          : cpuNorm < 0.8f ? SynthColors::neonYellow()
                          : SynthColors::danger();

    g.setColour(cpuColor.withAlpha(0.3f));
    g.fillRoundedRectangle(b.reduced(4), 4.0f);

    g.setColour(cpuColor);
    float barWidth = (b.getWidth() - 8) * cpuNorm;
    g.fillRoundedRectangle(b.getX() + 4, b.getY() + 4, barWidth, b.getHeight() - 8, 4.0f);

    // Text
    g.setColour(SynthColors::text());
    g.setFont(juce::Font(juce::FontOptions(10.0f)));
    g.drawText("CPU: " + juce::String(cpuLoad_, 1) + "% | Voices: " + juce::String(voiceCount_),
               b.toNearestInt(), juce::Justification::centred, false);
}

void PerformanceMeter::resized() {}

// ── ScopeComponent ──────────────────────────────────────────────────────────

ScopeComponent::ScopeComponent()
{
    startTimerHz(30);
}

void ScopeComponent::pushBuffer(const std::vector<float>& interleavedBuffer, int numChannels)
{
    if (numChannels < 1 || interleavedBuffer.empty()) return;

    juce::ScopedLock lock(bufferLock_);
    size_t numFrames = interleavedBuffer.size() / numChannels;
    displayBuffer_.resize(numFrames);

    // Mix down to mono for display
    for (size_t i = 0; i < numFrames; ++i)
    {
        float sum = 0.0f;
        for (int ch = 0; ch < numChannels; ++ch)
            sum += interleavedBuffer[i * numChannels + ch];
        displayBuffer_[i] = sum / numChannels;
    }
}

void ScopeComponent::timerCallback()
{
    repaint();
}

void ScopeComponent::paint(juce::Graphics& g)
{
    auto b = getLocalBounds().toFloat();
    g.setColour(SynthColors::card());
    g.fillRoundedRectangle(b, 6.0f);

    g.setColour(SynthColors::gridLine().withAlpha(0.3f));
    g.drawHorizontalLine(getHeight() / 2, 0, getWidth());

    juce::ScopedLock lock(bufferLock_);
    if (displayBuffer_.size() < 2) return;

    g.setColour(SynthColors::neonYellow());
    juce::Path path;
    float xStep = b.getWidth() / (float)(displayBuffer_.size() - 1);
    float centerY = b.getCentreY();
    float scale = b.getHeight() * 0.45f;

    path.startNewSubPath(b.getX(), centerY - displayBuffer_[0] * scale);
    for (size_t i = 1; i < displayBuffer_.size(); ++i)
        path.lineTo(b.getX() + i * xStep, centerY - displayBuffer_[i] * scale);

    g.strokePath(path, juce::PathStrokeType(2.0f));
}

void ScopeComponent::resized() {}

// ── PresetBrowser ───────────────────────────────────────────────────────────

// Library categories are snake_case ("synth_pad"); filters match whole words
// against the normalized form ("synth pad"), so "Pad" covers every pad variant.
static bool categoryMatchesFilter(const juce::String& presetCategory, const juce::String& filter)
{
    if (filter.isEmpty()) return true;
    juce::String cat = presetCategory.replaceCharacter('_', ' ').toLowerCase();
    if (cat == filter.toLowerCase()) return true;
    return (" " + cat + " ").contains(" " + filter.toLowerCase().trim() + " ");
}

static juce::String prettifyCategory(const juce::String& snakeCase)
{
    juce::StringArray words;
    words.addTokens(snakeCase.replaceCharacter('_', ' '), " ", "");
    for (auto& w : words)
        w = w.substring(0, 1).toUpperCase() + w.substring(1);
    return words.joinIntoString(" ");
}

PresetBrowser::PresetBrowser()
{
    setOpaque(true);

    titleLabel_.setText("PRESET BROWSER", juce::dontSendNotification);
    titleLabel_.setFont(juce::Font(juce::FontOptions(20.0f, juce::Font::bold)));
    titleLabel_.setColour(juce::Label::textColourId, SynthColors::neonPurple());
    addAndMakeVisible(titleLabel_);

    nowPlayingLabel_.setFont(juce::Font(juce::FontOptions(13.0f, juce::Font::bold)));
    nowPlayingLabel_.setColour(juce::Label::textColourId, SynthColors::neonYellow());
    nowPlayingLabel_.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(nowPlayingLabel_);

    searchBox_.setTextToShowWhenEmpty("Search presets...", SynthColors::textDim());
    searchBox_.setColour(juce::TextEditor::backgroundColourId, SynthColors::surface());
    searchBox_.setColour(juce::TextEditor::textColourId, SynthColors::text());
    searchBox_.addListener(this);
    searchBox_.addKeyListener(this);
    addAndMakeVisible(searchBox_);

    closeButton_.setButtonText("X");
    closeButton_.setColour(juce::TextButton::buttonColourId, SynthColors::danger());
    closeButton_.onClick = [this]() { setVisible(false); };
    addAndMakeVisible(closeButton_);

    savePresetButton_.setButtonText("Save Preset");
    savePresetButton_.setColour(juce::TextButton::buttonColourId, SynthColors::neonPurple());
    savePresetButton_.setColour(juce::TextButton::textColourOffId, SynthColors::text());
    savePresetButton_.onClick = [this]() {
        if (onSavePresetRequested)
            onSavePresetRequested();
    };
    addAndMakeVisible(savePresetButton_);

    importPresetsButton_.setButtonText("Import presets");
    importPresetsButton_.setColour(juce::TextButton::buttonColourId, SynthColors::surface());
    importPresetsButton_.setColour(juce::TextButton::textColourOffId, SynthColors::text());
    importPresetsButton_.setTooltip("Merge presets from a JSON file into your user presets");
    importPresetsButton_.onClick = [this]() {
        importChooser_ = std::make_unique<juce::FileChooser>(
            "Import presets", juce::File::getSpecialLocation(juce::File::userHomeDirectory), "*.json");
        importChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
            [this](const juce::FileChooser& fc) {
                auto file = fc.getResult();
                if (file == juce::File())
                    return;
                int n = importPresetsFromFile(file);
                if (onPresetsImported)
                    onPresetsImported(n);
            });
    };
    addAndMakeVisible(importPresetsButton_);

    showUserPresetsButton_.setButtonText("User Presets");
    showUserPresetsButton_.setColour(juce::ToggleButton::tickColourId, SynthColors::neonYellow());
    showUserPresetsButton_.setColour(juce::ToggleButton::tickDisabledColourId, SynthColors::textDim());
    showUserPresetsButton_.onClick = [this]() {
        showingUserPresets_ = showUserPresetsButton_.getToggleState();
        rebuildFilter();
    };
    addAndMakeVisible(showUserPresetsButton_);

    // Category filter — items derived from the actual preset library
    categoryFilter_.addItem("All Categories", 1);
    {
        juce::StringArray cats;
        for (int i = 0; i < kNumFullPresets; ++i)
            cats.addIfNotAlreadyThere(juce::String(kFullPresets[i].category));
        cats.sort(true);
        int id = 2;
        for (const auto& c : cats)
            categoryFilter_.addItem(prettifyCategory(c), id++);
        categoryFilter_.addItem("Custom", id);
    }
    categoryFilter_.setSelectedItemIndex(0, juce::dontSendNotification);
    categoryFilter_.onChange = [this]() {
        int idx = categoryFilter_.getSelectedItemIndex();
        currentCategory_ = (idx <= 0) ? "" : categoryFilter_.getItemText(idx);
        updateCategoryButtonStates();
        rebuildFilter();
    };
    addAndMakeVisible(categoryFilter_);

    static const char* quickLabels[kNumQuickCategories] = {
        "All", "Piano", "Organ", "Drums", "Bass", "Pads"
    };
    static const char* quickFilters[kNumQuickCategories] = {
        "", "piano", "organ", "drums", "bass", "pad"
    };
    for (int i = 0; i < kNumQuickCategories; ++i)
    {
        categoryButtons_[i].setButtonText(quickLabels[i]);
        categoryButtons_[i].getProperties().set("filter", quickFilters[i]);
        categoryButtons_[i].setColour(juce::TextButton::textColourOffId, SynthColors::text());
        categoryButtons_[i].onClick = [this, i]() {
            setCategoryFilter(categoryButtons_[i].getProperties()["filter"].toString());
        };
        addAndMakeVisible(categoryButtons_[i]);
    }
    updateCategoryButtonStates();

    presetList_.setModel(this);
    presetList_.setColour(juce::ListBox::backgroundColourId, SynthColors::surface());
    presetList_.setWantsKeyboardFocus(true);
    presetList_.addKeyListener(this);
    addAndMakeVisible(presetList_);

    rebuildFilter();
}

int PresetBrowser::importPresetsFromFile(const juce::File& file)
{
    UserPresetManager manager;
    int n = manager.importPresetsFromFile(file);
    if (n > 0)
    {
        showingUserPresets_ = true;
        showUserPresetsButton_.setToggleState(true, juce::dontSendNotification);
    }
    refreshUserPresets();
    return n;
}

void PresetBrowser::refreshUserPresets()
{
    UserPresetManager manager;
    userPresets_ = manager.getUserPresets();
    rebuildFilter();
}

void PresetBrowser::rebuildFilter()
{
    displayList_.clear();
    currentSearch_ = searchBox_.getText().toLowerCase();

    if (showingUserPresets_)
    {
        for (int i = 0; i < (int)userPresets_.size(); ++i)
        {
            const auto& preset = userPresets_[i];
            bool matchesSearch = currentSearch_.isEmpty() ||
                                 preset.name.toLowerCase().contains(currentSearch_);
            bool matchesCategory = categoryMatchesFilter(preset.category, currentCategory_);
            if (matchesSearch && matchesCategory)
            {
                juce::DynamicObject::Ptr obj = new juce::DynamicObject();
                obj->setProperty("isUser", true);
                obj->setProperty("name", preset.name);
                obj->setProperty("category", preset.category);
                obj->setProperty("index", i);
                displayList_.emplace_back(obj);
            }
        }
    }
    else
    {
        // Of presets that sound the same, the first that fits the search and
        // the category stands for all of them. So every name can be found.
        filteredFactoryPresetIndices_.clear();
        std::vector<bool> shown(static_cast<size_t>(kNumFullPresets), false);
        for (int i = 0; i < kNumFullPresets; ++i) {
            const auto& preset = kFullPresets[i];
            bool matchesSearch = currentSearch_.isEmpty() ||
                                 juce::String(preset.name).toLowerCase().contains(currentSearch_) ||
                                 juce::String(preset.id).toLowerCase().contains(currentSearch_);
            bool matchesCategory = categoryMatchesFilter(juce::String(preset.category), currentCategory_);
            if (matchesSearch && matchesCategory)
            {
                const auto sound = static_cast<size_t>(firstPresetLike(i));
                if (shown[sound]) continue;
                shown[sound] = true;
                filteredFactoryPresetIndices_.push_back(i);
                juce::DynamicObject::Ptr obj = new juce::DynamicObject();
                obj->setProperty("isUser", false);
                obj->setProperty("name", juce::String(preset.name));
                obj->setProperty("category", juce::String(preset.category));
                obj->setProperty("index", (int)(filteredFactoryPresetIndices_.size() - 1));
                displayList_.emplace_back(obj);
            }
        }
    }

    // The row that was selected holds another preset now.
    presetList_.deselectAllRows();
    presetList_.updateContent();
    presetList_.repaint();
}

void PresetBrowser::setCurrentPreset(int factoryIndex, const juce::String& name)
{
    currentFactoryIndex_ = factoryIndex;
    nowPlayingLabel_.setText("NOW PLAYING: " + name, juce::dontSendNotification);
    presetList_.repaint();
}

void PresetBrowser::setCategoryFilter(const juce::String& category)
{
    currentCategory_ = category;

    int comboIndex = -1;
    for (int i = 0; i < categoryFilter_.getNumItems(); ++i)
    {
        if (categoryFilter_.getItemText(i).equalsIgnoreCase(category))
        {
            comboIndex = i;
            break;
        }
    }
    // Group filters ("pad") have no single combo item — show the group name instead
    categoryFilter_.setTextWhenNothingSelected(prettifyCategory(category));
    categoryFilter_.setSelectedItemIndex(comboIndex, juce::dontSendNotification);
    updateCategoryButtonStates();
    rebuildFilter();
}

void PresetBrowser::cycleCategory(int delta)
{
    int idx = categoryFilter_.getSelectedItemIndex() + delta;
    int count = categoryFilter_.getNumItems();
    if (idx < 0) idx = count - 1;
    if (idx >= count) idx = 0;
    categoryFilter_.setSelectedItemIndex(idx, juce::sendNotificationSync);  // onChange updates filter + buttons
}

void PresetBrowser::updateCategoryButtonStates()
{
    for (int i = 0; i < kNumQuickCategories; ++i)
    {
        juce::String filter = categoryButtons_[i].getProperties()["filter"].toString();
        bool active = filter.equalsIgnoreCase(currentCategory_);
        categoryButtons_[i].setColour(juce::TextButton::buttonColourId,
                                      active ? SynthColors::neonPurple() : SynthColors::card());
        categoryButtons_[i].repaint();
    }
}

void PresetBrowser::moveSelection(int delta)
{
    if (displayList_.empty()) return;

    int row = presetList_.getSelectedRow() + delta;
    int count = (int)displayList_.size();
    if (row < 0) row = count - 1;
    if (row >= count) row = 0;

    presetList_.selectRow(row);  // selectedRowsChanged auditions the preset
    presetList_.scrollToEnsureRowIsOnscreen(row);
}

void PresetBrowser::loadRow(int row)
{
    if (row < 0)
        row = (displayList_.empty() ? -1 : 0);
    if (row < 0 || row >= (int)displayList_.size()) return;

    presetList_.selectRow(row);
    if (row == presetList_.getSelectedRow())
        selectedRowsChanged(row);  // re-selecting the same row still confirms the load
}

void PresetBrowser::closeBrowser()
{
    setVisible(false);
}

void PresetBrowser::paintListBoxItem(int rowNumber, juce::Graphics& g, int width, int height, bool rowIsSelected)
{
    if (rowNumber < 0 || rowNumber >= (int)displayList_.size()) return;

    auto* obj = displayList_[rowNumber].getDynamicObject();
    if (obj == nullptr) return;

    juce::String name = obj->getProperty("name");
    juce::String category = obj->getProperty("category");
    bool isUser = obj->getProperty("isUser");
    int index = obj->getProperty("index");

    bool isLoaded = !isUser && index >= 0 && index < (int)filteredFactoryPresetIndices_.size()
                    && currentFactoryIndex_ >= 0
                    && firstPresetLike(filteredFactoryPresetIndices_[index]) == firstPresetLike(currentFactoryIndex_);

    auto b = juce::Rectangle<int>(0, 0, width, height);

    if (rowIsSelected) {
        g.setColour(SynthColors::neonPurple().withAlpha(0.4f));
        g.fillRect(b);
    } else if (rowNumber % 2 == 0) {
        g.setColour(SynthColors::card().withAlpha(0.3f));
        g.fillRect(b);
    }

    if (isLoaded)
    {
        g.setColour(SynthColors::neonYellow().withAlpha(0.15f));
        g.fillRect(b);
        g.setColour(SynthColors::neonYellow());
        g.drawRect(b.reduced(1), 1);
    }

    if (isUser)
    {
        g.setColour(SynthColors::neonYellow());
        g.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
        g.drawText("[USER]", b.reduced(8, 2).removeFromLeft(50), juce::Justification::centredLeft, true);
    }

    if (isLoaded)
    {
        g.setColour(SynthColors::neonYellow());
        g.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
        g.drawText(juce::String::fromUTF8("\xe2\x96\xb6"), b.reduced(4, 2).removeFromLeft(16),
                   juce::Justification::centred, true);
    }

    g.setColour(isLoaded ? SynthColors::neonYellow() : SynthColors::text());
    g.setFont(juce::Font(juce::FontOptions(13.0f)));
    g.drawText(name, b.reduced(isUser ? 60 : (isLoaded ? 22 : 8), 2), juce::Justification::centredLeft, true);

    g.setColour(SynthColors::textDim());
    g.setFont(juce::Font(juce::FontOptions(10.0f)));
    g.drawText(prettifyCategory(category), b.reduced(8, 2), juce::Justification::centredRight, true);
}

void PresetBrowser::selectedRowsChanged(int lastRowSelected)
{
    if (suppressSelectionCallback_) return;

    if (lastRowSelected >= 0 && lastRowSelected < (int)displayList_.size()) {
        auto* obj = displayList_[lastRowSelected].getDynamicObject();
        if (obj == nullptr) return;

        bool isUser = obj->getProperty("isUser");
        if (isUser)
        {
            int userIndex = obj->getProperty("index");
            if (userIndex >= 0 && userIndex < (int)userPresets_.size() && onUserPresetSelected)
                onUserPresetSelected(userPresets_[userIndex]);
        }
        else
        {
            int factoryIndex = (int)obj->getProperty("index");
            if (factoryIndex >= 0 && factoryIndex < (int)filteredFactoryPresetIndices_.size()) {
                if (onPresetSelected)
                    onPresetSelected(filteredFactoryPresetIndices_[factoryIndex]);
            }
        }
    }
}

void PresetBrowser::listBoxItemClicked(int row, const juce::MouseEvent& e)
{
    juce::ignoreUnused(e);
    if (row < 0) return;
    // A row that was selected already (the loaded preset when the browser
    // opens, say) sends no selection change. Loading hides the browser, so if
    // it still shows, nothing was loaded yet.
    if (isVisible())
        selectedRowsChanged(row);
    closeBrowser();
}

bool PresetBrowser::handleKey(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::downKey)
    {
        moveSelection(1);
        return true;
    }
    if (key == juce::KeyPress::upKey)
    {
        moveSelection(-1);
        return true;
    }
    if (key == juce::KeyPress::returnKey)
    {
        loadRow(presetList_.getSelectedRow());
        closeBrowser();
        return true;
    }
    if (key == juce::KeyPress::escapeKey)
    {
        closeBrowser();
        return true;
    }
    if (key == juce::KeyPress::leftKey)
    {
        cycleCategory(-1);
        return true;
    }
    if (key == juce::KeyPress::rightKey)
    {
        cycleCategory(1);
        return true;
    }

    return false;
}

bool PresetBrowser::keyPressed(const juce::KeyPress& key, juce::Component* originatingComponent)
{
    // Keep caret movement when typing in the search field
    if (originatingComponent == &searchBox_ &&
        (key == juce::KeyPress::leftKey || key == juce::KeyPress::rightKey))
        return false;

    return handleKey(key);
}

void PresetBrowser::paint(juce::Graphics& g)
{
    g.fillAll(SynthColors::background().withAlpha(0.95f));

    g.setColour(SynthColors::gridLine());
    for (int x = 0; x < getWidth(); x += 40)
        g.drawVerticalLine(x, 0, getHeight());
    for (int y = 0; y < getHeight(); y += 40)
        g.drawHorizontalLine(y, 0, getWidth());
}

void PresetBrowser::resized()
{
    auto b = getLocalBounds().reduced(20);
    auto titleRow = b.removeFromTop(30);
    titleLabel_.setBounds(titleRow.removeFromLeft(300));
    nowPlayingLabel_.setBounds(titleRow.withTrimmedRight(40)); // the close button
    closeButton_.setBounds(getWidth() - 50, 20, 30, 30);

    auto filterRow = b.removeFromTop(30);
    savePresetButton_.setBounds(filterRow.removeFromLeft(100));
    filterRow.removeFromLeft(8);
    importPresetsButton_.setBounds(filterRow.removeFromLeft(120));
    filterRow.removeFromLeft(8);
    showUserPresetsButton_.setBounds(filterRow.removeFromLeft(110));
    filterRow.removeFromLeft(8);
    categoryFilter_.setBounds(filterRow.removeFromLeft(180));
    filterRow.removeFromLeft(8);
    searchBox_.setBounds(filterRow);

    b.removeFromTop(6);
    auto categoryRow = b.removeFromTop(28);
    for (int i = 0; i < kNumQuickCategories; ++i)
    {
        if (i > 0) categoryRow.removeFromLeft(6);
        categoryButtons_[i].setBounds(categoryRow.removeFromLeft(84));
    }

    b.removeFromTop(8);
    presetList_.setBounds(b);
}

void PresetBrowser::setVisible(bool shouldBeVisible)
{
    juce::Component::setVisible(shouldBeVisible);
    if (shouldBeVisible) {
        searchBox_.grabKeyboardFocus();
        refreshUserPresets();
        rebuildFilter();

        if (currentFactoryIndex_ >= 0)
        {
            for (int row = 0; row < (int)filteredFactoryPresetIndices_.size(); ++row)
            {
                if (firstPresetLike(filteredFactoryPresetIndices_[row]) == firstPresetLike(currentFactoryIndex_))
                {
                    suppressSelectionCallback_ = true;
                    presetList_.selectRow(row);
                    suppressSelectionCallback_ = false;
                    presetList_.scrollToEnsureRowIsOnscreen(row);
                    break;
                }
            }
        }
    }
}

// ── FavoritesBar ────────────────────────────────────────────────────────────

FavoritesBar::FavoritesBar()
{
    for (int i = 0; i < 8; ++i)
    {
        favButtons_[i].setButtonText(juce::String(i + 1));
        favButtons_[i].setColour(juce::TextButton::buttonColourId, SynthColors::card());
        favButtons_[i].setColour(juce::TextButton::textColourOffId, SynthColors::neonYellow());
        favButtons_[i].onClick = [this, i]() { buttonClicked(i); };
        addAndMakeVisible(favButtons_[i]);
    }
}

void FavoritesBar::paint(juce::Graphics& g)
{
    g.setColour(SynthColors::card());
    g.fillRoundedRectangle(getLocalBounds().toFloat(), 6.0f);
}

void FavoritesBar::resized()
{
    auto b = getLocalBounds().reduced(4);
    int btnWidth = b.getWidth() / 8 - 4;
    for (int i = 0; i < 8; ++i)
    {
        favButtons_[i].setBounds(b.getX() + i * (btnWidth + 4), b.getY(), btnWidth, b.getHeight());
    }
}

void FavoritesBar::buttonClicked(int index)
{
    if (onPresetSelected)
        onPresetSelected(presetIndices_[index]);
}

void FavoritesBar::assignPresetIndex(int slot, int presetIndex)
{
    if (slot >= 0 && slot < 8)
    {
        presetIndices_[slot] = presetIndex;
        if (presetIndex >= 0 && presetIndex < kNumFullPresets)
        {
            favButtons_[slot].setButtonText(juce::String(slot + 1) + ": " + kFullPresets[presetIndex].name);
            favButtons_[slot].setColour(juce::TextButton::textColourOffId, SynthColors::neonYellow());
        }
        else
        {
            favButtons_[slot].setButtonText(juce::String(slot + 1));
            favButtons_[slot].setColour(juce::TextButton::textColourOffId, SynthColors::textDim());
        }
    }
}

int FavoritesBar::getPresetIndex(int slot) const
{
    if (slot >= 0 && slot < 8)
        return presetIndices_[slot];
    return -1;
}

// ── SplitKeyboardOverlay ────────────────────────────────────────────────────

SplitKeyboardOverlay::SplitKeyboardOverlay()
{
    setInterceptsMouseClicks(true, false);
}

void SplitKeyboardOverlay::paint(juce::Graphics& g)
{
    if (!isVisible()) return;

    auto b = getLocalBounds().toFloat();
    float splitX = b.getX() + (splitPoint_ - 21) * b.getWidth() / (108 - 21);

    // Split line
    g.setColour(SynthColors::neonYellow());
    g.drawVerticalLine((int)splitX, b.getY(), b.getBottom());

    // Zone labels
    g.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
    g.setColour(SynthColors::hotPink());
    g.drawText("LOWER", (int)b.getX() + 4, (int)b.getY() + 4, 60, 20, juce::Justification::left);
    g.setColour(SynthColors::cyan());
    g.drawText("UPPER", (int)splitX + 4, (int)b.getY() + 4, 60, 20, juce::Justification::left);

    // Note name at split
    static const char* noteNames[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    int note = splitPoint_ % 12;
    int octave = splitPoint_ / 12 - 1;
    g.setColour(SynthColors::neonYellow());
    g.drawText(noteNames[note] + juce::String(octave), (int)splitX - 20, (int)b.getBottom() - 24, 40, 20, juce::Justification::centred);
}

void SplitKeyboardOverlay::resized() {}

void SplitKeyboardOverlay::setSplitPoint(int note)
{
    splitPoint_ = juce::jlimit(21, 108, note);
    repaint();
}

void SplitKeyboardOverlay::mouseDown(const juce::MouseEvent& e)
{
    dragging_ = true;
    setSplitPoint(noteAtX(e.getPosition().getX()));
    if (onSplitChanged)
        onSplitChanged(splitPoint_);
}

void SplitKeyboardOverlay::mouseDrag(const juce::MouseEvent& e)
{
    if (dragging_)
    {
        setSplitPoint(noteAtX(e.getPosition().getX()));
        if (onSplitChanged)
            onSplitChanged(splitPoint_);
    }
}

void SplitKeyboardOverlay::mouseUp(const juce::MouseEvent&)
{
    dragging_ = false;
}

int SplitKeyboardOverlay::noteAtX(int x) const
{
    auto b = getLocalBounds().toFloat();
    float norm = juce::jlimit(0.0f, 1.0f, (float)(x - b.getX()) / b.getWidth());
    return 21 + (int)(norm * (108 - 21));
}

// ── PianoKeyboard ───────────────────────────────────────────────────────────

PianoKeyboard::PianoKeyboard(OpenSynthProcessor& processor)
    : processor_(processor)
{
}

void PianoKeyboard::paint(juce::Graphics& g)
{
    auto b = getLocalBounds().toFloat();
    g.setColour(SynthColors::surface());
    g.fillRect(b);

    // White keys
    for (int note = 21; note <= 108; ++note)
    {
        if (!isBlackKey(note))
        {
            auto keyRect = getWhiteKeyRect(note);
            bool pressed = isPressed(note);
            bool isSplit = showSplit_ && note >= splitPoint_;

            g.setColour(pressed ? SynthColors::neonPurple() :
                        isSplit ? SynthColors::cyan().withAlpha(0.3f) :
                        juce::Colours::white);
            g.fillRect(keyRect);
            g.setColour(SynthColors::surface());
            g.drawRect(keyRect, 1.0f);
        }
    }

    // Black keys
    for (int note = 21; note <= 108; ++note)
    {
        if (isBlackKey(note))
        {
            auto keyRect = getBlackKeyRect(note);
            bool pressed = isPressed(note);
            bool isSplit = showSplit_ && note >= splitPoint_;

            juce::Colour keyColour = pressed ? SynthColors::hotPink() :
                                     isSplit ? SynthColors::cyan().withAlpha(0.7f) :
                                     juce::Colour(0xFF1a1a1a);
            g.setColour(keyColour);
            g.fillRect(keyRect);

            // Subtle highlight on left edge for 3D depth
            g.setColour(keyColour.brighter(0.15f));
            g.drawVerticalLine((int)keyRect.getX(), keyRect.getY(), keyRect.getBottom());

            // Shadow on right edge
            g.setColour(juce::Colours::black.withAlpha(0.6f));
            g.drawVerticalLine((int)keyRect.getRight() - 1, keyRect.getY(), keyRect.getBottom());

            // Bottom shadow
            g.drawHorizontalLine((int)keyRect.getBottom() - 1, keyRect.getX(), keyRect.getRight());
        }
    }

    // Split indicator line
    if (showSplit_)
    {
        auto splitRect = getWhiteKeyRect(splitPoint_);
        g.setColour(SynthColors::neonYellow());
        g.drawVerticalLine((int)splitRect.getX(), b.getY(), b.getBottom());
    }
}

void PianoKeyboard::resized() {}

void PianoKeyboard::mouseDown(const juce::MouseEvent& e)
{
    int note = getNoteAtPosition(e.getPosition());
    if (note >= 0)
    {
        pressedNote_ = note;
        processor_.injectMidiMessage(juce::MidiMessage::noteOn(1, note, 0.8f));
        repaint();
    }
}

void PianoKeyboard::mouseUp(const juce::MouseEvent&)
{
    releaseMouseNote();
}

void PianoKeyboard::releaseMouseNote()
{
    if (pressedNote_ >= 0)
    {
        processor_.injectMidiMessage(juce::MidiMessage::noteOff(1, pressedNote_, 0.0f));
        pressedNote_ = -1;
        repaint();
    }
}

void PianoKeyboard::mouseDrag(const juce::MouseEvent& e)
{
    int note = getNoteAtPosition(e.getPosition());
    if (note >= 0 && note != pressedNote_)
    {
        if (pressedNote_ >= 0)
            processor_.injectMidiMessage(juce::MidiMessage::noteOff(1, pressedNote_, 0.0f));
        pressedNote_ = note;
        processor_.injectMidiMessage(juce::MidiMessage::noteOn(1, note, 0.8f));
        repaint();
    }
}

void PianoKeyboard::setSplitPoint(int note)
{
    splitPoint_ = juce::jlimit(21, 108, note);
    repaint();
}

void PianoKeyboard::setKeyPressed(int note)
{
    if (note < 0 || note > 127) return;
    held_[static_cast<size_t>(note)].store(true);
    repaint();
}

void PianoKeyboard::setKeyReleased(int note)
{
    if (note < 0 || note > 127) return;
    held_[static_cast<size_t>(note)].store(false);
    repaint();
}

void PianoKeyboard::setShowSplit(bool show)
{
    showSplit_ = show;
    repaint();
}

bool PianoKeyboard::isBlackKey(int note) const
{
    int n = note % 12;
    return n == 1 || n == 3 || n == 6 || n == 8 || n == 10;
}

juce::Rectangle<float> PianoKeyboard::getWhiteKeyRect(int note) const
{
    auto b = getLocalBounds().toFloat();
    int whiteKeyIndex = 0;
    for (int n = 21; n < note; ++n)
        if (!isBlackKey(n))
            whiteKeyIndex++;

    int totalWhiteKeys = 0;
    for (int n = 21; n <= 108; ++n)
        if (!isBlackKey(n))
            totalWhiteKeys++;

    float keyWidth = b.getWidth() / totalWhiteKeys;
    return { b.getX() + whiteKeyIndex * keyWidth, b.getY(), keyWidth - 1, b.getHeight() };
}

juce::Rectangle<float> PianoKeyboard::getBlackKeyRect(int note) const
{
    auto whiteRect = getWhiteKeyRect(note - 1);
    float blackWidth = whiteRect.getWidth() * 0.6f;
    float blackHeight = getHeight() * 0.6f;
    return { whiteRect.getRight() - blackWidth * 0.5f, 0.0f, blackWidth, blackHeight };
}

int PianoKeyboard::getNoteAtPosition(juce::Point<int> pos) const
{
    for (int note = 108; note >= 21; --note)
    {
        if (isBlackKey(note))
        {
            if (getBlackKeyRect(note).toNearestInt().contains(pos))
                return note;
        }
    }
    for (int note = 21; note <= 108; ++note)
    {
        if (!isBlackKey(note))
        {
            if (getWhiteKeyRect(note).toNearestInt().contains(pos))
                return note;
        }
    }
    return -1;
}

} // namespace opensynth

// ── MidiLearnManager ────────────────────────────────────────────────────────

namespace opensynth {

void MidiLearnManager::startLearning(const juce::String& paramID)
{
    learningParam_ = paramID;
}

void MidiLearnManager::cancelLearning()
{
    learningParam_.clear();
}

bool MidiLearnManager::handleMidiCC(int ccNumber, float value, juce::AudioProcessorValueTreeState& apvts)
{
    if (learningParam_.isNotEmpty()) {
        auto it = ccToParam_.find(ccNumber);
        if (it != ccToParam_.end()) {
            paramToCC_.erase(it->second);
        }
        auto it2 = paramToCC_.find(learningParam_);
        if (it2 != paramToCC_.end()) {
            ccToParam_.erase(it2->second);
        }
        paramToCC_[learningParam_] = ccNumber;
        ccToParam_[ccNumber] = learningParam_;
        learningParam_.clear();
        return true;
    }

    auto it = ccToParam_.find(ccNumber);
    if (it != ccToParam_.end()) {
        auto* param = apvts.getParameter(it->second);
        if (param != nullptr) {
            param->setValueNotifyingHost(value);
        }
        return true;
    }
    return false;
}

std::vector<MidiLearnManager::Mapping> MidiLearnManager::getMappings() const
{
    std::vector<Mapping> result;
    result.reserve(paramToCC_.size());
    for (const auto& kv : paramToCC_) {
        result.push_back({kv.first, kv.second});
    }
    return result;
}

void MidiLearnManager::setMappings(const std::vector<Mapping>& mappings)
{
    paramToCC_.clear();
    ccToParam_.clear();
    for (const auto& m : mappings) {
        if (m.ccNumber >= 0 && m.ccNumber <= 127) {
            paramToCC_[m.paramID] = m.ccNumber;
            ccToParam_[m.ccNumber] = m.paramID;
        }
    }
}

int MidiLearnManager::getCCForParam(const juce::String& paramID) const
{
    auto it = paramToCC_.find(paramID);
    return (it != paramToCC_.end()) ? it->second : -1;
}

// ── MidiLearnableKnob ───────────────────────────────────────────────────────

MidiLearnableKnob::MidiLearnableKnob(const juce::String& name, juce::Colour accent,
                                     juce::AudioProcessorValueTreeState& apvts,
                                     const juce::String& paramID,
                                     MidiLearnManager& midiLearn)
    : SynthKnob(name, accent), apvts_(apvts), paramID_(paramID), midiLearn_(midiLearn)
{
}

void MidiLearnableKnob::mouseDown(const juce::MouseEvent& e)
{
    if (e.mods.isRightButtonDown()) {
        showContextMenu();
        return;
    }
    SynthKnob::mouseDown(e);
}

void MidiLearnableKnob::showContextMenu()
{
    juce::PopupMenu menu;
    int currentCC = midiLearn_.getCCForParam(paramID_);

    if (currentCC >= 0) {
        menu.addItem(juce::PopupMenu::Item("Mapped to CC " + juce::String(currentCC)).setEnabled(false));
        menu.addSeparator();
        menu.addItem("Unmap MIDI", [this]() {
            midiLearn_.setMappings({});
            repaint();
        });
    } else {
        menu.addItem("Learn MIDI CC", [this]() {
            midiLearn_.startLearning(paramID_);
            repaint();
        });
    }
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this));
}

void MidiLearnableKnob::paint(juce::Graphics& g)
{
    SynthKnob::paint(g);

    auto bounds = getLocalBounds().toFloat();
    float size = juce::jmin(bounds.getWidth(), bounds.getHeight()) - 8.0f;
    float cx = bounds.getCentreX();
    float cy = bounds.getCentreY();
    float radius = size * 0.5f;

    if (midiLearn_.isLearning() && midiLearn_.getLearningParam() == paramID_) {
        float pulse = 0.5f + 0.5f * std::sin(juce::Time::getMillisecondCounter() / 200.0f);
        g.setColour(SynthColors::neonYellow().withAlpha(pulse));
        g.drawEllipse(cx - radius - 3, cy - radius - 3, size + 6, size + 6, 2.0f);
    } else if (midiLearn_.getCCForParam(paramID_) >= 0) {
        g.setColour(SynthColors::neonYellow());
        g.fillEllipse(cx + radius - 6, cy - radius - 2, 8, 8);
    }
}

} // namespace opensynth

// ── OpenSynthEditor ────────────────────────────────────────────────────

namespace opensynth {

OpenSynthEditor::OpenSynthEditor(OpenSynthProcessor& proc)
    : AudioProcessorEditor(&proc), processor_(proc),
      osc1Panel_(proc.getParameters(), 1),
      osc2Panel_(proc.getParameters(), 2),
      filterPanel_(proc.getParameters()),
      ampEnvPanel_(proc.getParameters(), "AMP"),
      filterEnvPanel_(proc.getParameters(), "FILTER"),
      fx1Panel_(proc.getParameters(), 1),
      fx2Panel_(proc.getParameters(), 2),
      fx3Panel_(proc.getParameters(), 3),
      arpPanel_(proc.getParameters()),
      realismPanel_(proc.getParameters()),
      lfoPanel_(proc.getParameters()),
      mpePanel_(proc.getParameters()),
      dbeamPanel_(proc.getParameters()),
      phraseSamplerPanel_(proc),
      samplePanel_(proc.getParameters(), proc),
      performancePanel_(proc.getParameters()),
      rhythmPanel_(proc),
      keyboard_(proc),
      shortcutsOverlay_([] {
          std::vector<ShortcutsOverlay::Row> rows;
          for (const auto& s : shortcuts())
              if (*s.keys != 0) rows.push_back({s.section, s.keys, s.what});
          return rows;
      }(), keyToNote)
{
    addAndMakeVisible(content_);

    // ── Blackshield default LookAndFeel colour scheme ─────────────────
    auto& laf = getLookAndFeel();
    laf.setColour(juce::ResizableWindow::backgroundColourId, BlackshieldColours::iron());
    laf.setColour(juce::Label::textColourId, BlackshieldColours::bone());
    laf.setColour(juce::TextButton::buttonColourId, BlackshieldColours::steel());
    laf.setColour(juce::TextButton::buttonOnColourId, BlackshieldColours::blood());
    laf.setColour(juce::TextButton::textColourOffId, BlackshieldColours::bone());
    laf.setColour(juce::TextButton::textColourOnId, BlackshieldColours::boneBright());
    laf.setColour(juce::ComboBox::backgroundColourId, BlackshieldColours::steel());
    laf.setColour(juce::ComboBox::textColourId, BlackshieldColours::bone());
    laf.setColour(juce::ComboBox::outlineColourId, BlackshieldColours::ash());
    laf.setColour(juce::ComboBox::arrowColourId, BlackshieldColours::bone());
    laf.setColour(juce::PopupMenu::backgroundColourId, BlackshieldColours::steel());
    laf.setColour(juce::PopupMenu::textColourId, BlackshieldColours::bone());
    laf.setColour(juce::PopupMenu::highlightedBackgroundColourId, BlackshieldColours::blood());
    laf.setColour(juce::PopupMenu::highlightedTextColourId, BlackshieldColours::boneBright());
    laf.setColour(juce::TextEditor::backgroundColourId, BlackshieldColours::steel());
    laf.setColour(juce::TextEditor::textColourId, BlackshieldColours::bone());
    laf.setColour(juce::TextEditor::highlightColourId, BlackshieldColours::blood());
    laf.setColour(juce::TextEditor::highlightedTextColourId, BlackshieldColours::boneBright());
    laf.setColour(juce::TextEditor::outlineColourId, BlackshieldColours::ash());
    laf.setColour(juce::Slider::textBoxTextColourId, BlackshieldColours::bone());
    laf.setColour(juce::Slider::textBoxBackgroundColourId, BlackshieldColours::steel());
    laf.setColour(juce::Slider::textBoxOutlineColourId, BlackshieldColours::ash());
    laf.setColour(juce::ScrollBar::thumbColourId, BlackshieldColours::steelLight());
    laf.setColour(juce::AlertWindow::backgroundColourId, BlackshieldColours::iron());
    laf.setColour(juce::AlertWindow::textColourId, BlackshieldColours::bone());
    laf.setColour(juce::TooltipWindow::backgroundColourId, BlackshieldColours::steel());
    laf.setColour(juce::TooltipWindow::textColourId, BlackshieldColours::bone());

    // Title
    titleLabel_.setText("Open Synth", juce::dontSendNotification);
    titleLabel_.setFont(juce::Font(juce::FontOptions(28.0f, juce::Font::bold)));
    titleLabel_.setColour(juce::Label::textColourId, SynthColors::neonPurple());
    content_.addAndMakeVisible(titleLabel_);

    // Header buttons
    presetButton_.setButtonText("Presets");
    presetButton_.setColour(juce::TextButton::buttonColourId, SynthColors::card());
    presetButton_.setColour(juce::TextButton::textColourOffId, SynthColors::hotPink());
    presetButton_.onClick = [this]() { showPresetBrowser(); };
    content_.addAndMakeVisible(presetButton_);

    recordButton_.setButtonText("Rec");
    recordButton_.setTooltip("Record the sound and the keys to files in Music/Open Synth. Right-click to open the folder.");
    recordButton_.setColour(juce::TextButton::buttonColourId, SynthColors::card());
    recordButton_.setColour(juce::TextButton::textColourOffId, SynthColors::danger());
    recordButton_.onClick = [this] { toggleRecording(); };
    recordButton_.onMenu = [this] {
        juce::PopupMenu menu;
        menu.addItem("Open the recordings folder", [] {
            const auto folder = TakeRecorder::defaultFolder();
            if (folder.createDirectory()) folder.startAsProcess();
        });
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(recordButton_));
    };
    content_.addAndMakeVisible(recordButton_);

    setlistButton_.setButtonText("Setlist");
    setlistButton_.setColour(juce::TextButton::buttonColourId, SynthColors::card());
    setlistButton_.setColour(juce::TextButton::textColourOffId, SynthColors::cyan());
    setlistButton_.onClick = [this]() { showSetlistMode(); };
    content_.addAndMakeVisible(setlistButton_);

    undoButton_.setButtonText("Undo");
    undoButton_.setColour(juce::TextButton::buttonColourId, SynthColors::card());
    undoButton_.setColour(juce::TextButton::textColourOffId, SynthColors::textDim());
    undoButton_.onClick = [this]() {
        processor_.getUndoManager().undo();
        showUndoFeedback("Undo");
    };
    content_.addAndMakeVisible(undoButton_);

    redoButton_.setButtonText("Redo");
    redoButton_.setColour(juce::TextButton::buttonColourId, SynthColors::card());
    redoButton_.setColour(juce::TextButton::textColourOffId, SynthColors::textDim());
    redoButton_.onClick = [this]() {
        processor_.getUndoManager().redo();
        showUndoFeedback("Redo");
    };
    content_.addAndMakeVisible(redoButton_);

    shortcutsButton_.setButtonText("?");
    shortcutsButton_.setTitle("Keyboard shortcuts");
    shortcutsButton_.setTooltip("Show what the computer keyboard does");
    shortcutsButton_.setColour(juce::TextButton::buttonColourId, SynthColors::card());
    shortcutsButton_.setColour(juce::TextButton::textColourOffId, SynthColors::neonYellow());
    shortcutsButton_.onClick = [this] { shortcutsOverlay_.setVisible(true); shortcutsOverlay_.toFront(false); };
    content_.addAndMakeVisible(shortcutsButton_);

    // Undo feedback label
    undoFeedbackLabel_.setText("", juce::dontSendNotification);
    undoFeedbackLabel_.setFont(juce::Font(juce::FontOptions(14.0f, juce::Font::bold)));
    undoFeedbackLabel_.setColour(juce::Label::textColourId, SynthColors::neonYellow());
    undoFeedbackLabel_.setJustificationType(juce::Justification::centred);
    undoFeedbackLabel_.setColour(juce::Label::backgroundColourId, SynthColors::surface());
    undoFeedbackLabel_.setColour(juce::Label::outlineColourId, SynthColors::neonYellow());
    undoFeedbackLabel_.setInterceptsMouseClicks(false, false);
    content_.addChildComponent(undoFeedbackLabel_);

    // Setlist overlay
    setlistOverlay_.onSlotSelected = [this](int slotIndex) {
        juce::String name = setlistOverlay_.getSlotPresetName(slotIndex);
        if (name.isEmpty() || name == "Empty") return;
        for (int i = 0; i < kNumFullPresets; ++i) {
            if (juce::String(kFullPresets[i].name) == name) {
                loadPresetByIndex(i);
                setlistOverlay_.setVisible(false);
                return;
            }
        }
        for (const auto& preset : userPresetManager_.getUserPresets()) {
            if (preset.name == name) {
                processor_.applyUserPreset(preset);
                showCurrentPatch();
                setlistOverlay_.setVisible(false);
                return;
            }
        }
        showUndoFeedback("There is no preset called " + name + " any more");
    };
    setlistOverlay_.onSlotAssigned = [this](int slotIndex) {
        juce::String currentName = titleLabel_.getText();
        setlistOverlay_.assignPresetToSlot(slotIndex, currentName);
    };
    content_.addChildComponent(setlistOverlay_);

    // Favorites bar
    favorites_.onPresetSelected = [this](int idx) {
        if (idx >= 0 && idx < kNumFullPresets)
            loadPresetByIndex(idx);
    };
    content_.addAndMakeVisible(favorites_);

    // Preset browser callback
    presetBrowser_.onPresetSelected = [this](int presetIndex) {
        if (presetIndex >= 0 && presetIndex < kNumFullPresets) {
            if (choosingSecondSound_)
                processor_.loadSecondFactoryPreset(presetIndex);
            else
                loadPresetByIndex(presetIndex);
            presetBrowser_.setVisible(false);
        }
    };
    presetBrowser_.onSavePresetRequested = [this]() {
        saveCurrentPreset();
    };
    presetBrowser_.onPresetsImported = [this](int n) {
        showUndoFeedback(n > 0 ? "Imported " + juce::String(n) + (n == 1 ? " preset" : " presets")
                               : juce::String("Import failed"));
    };
    presetBrowser_.onUserPresetSelected = [this](const UserPreset& preset) {
        if (choosingSecondSound_)
        {
            processor_.applySecondUserPreset(preset);
            presetBrowser_.setVisible(false);
            return;
        }
        processor_.applyUserPreset(preset);
        samplePanel_.refresh();
        titleLabel_.setText(preset.name, juce::dontSendNotification);
        presetBrowser_.setCurrentPreset(-1, preset.name);
        presetBrowser_.setVisible(false);
    };

    // Master volume and engine badge
    masterLabel_.setText("Master", juce::dontSendNotification);
    masterLabel_.setFont(juce::Font(juce::FontOptions(12.0f)));
    masterLabel_.setColour(juce::Label::textColourId, SynthColors::textDim());
    masterLabel_.setJustificationType(juce::Justification::centredRight);
    content_.addAndMakeVisible(masterLabel_);
    masterSlider_.setSliderStyle(juce::Slider::LinearHorizontal);
    masterSlider_.setTextBoxStyle(juce::Slider::TextBoxRight, false, 40, 20);
    masterSlider_.setTitle("Master volume");
    content_.addAndMakeVisible(masterSlider_);
    masterAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        proc.getParameters(), "masterVolume", masterSlider_);

    engineLabel_.setFont(juce::Font(juce::FontOptions(11.0f)));
    engineLabel_.setJustificationType(juce::Justification::centred);
    engineLabel_.setColour(juce::Label::textColourId, SynthColors::cyan());
    content_.addAndMakeVisible(engineLabel_);

    // Meters + Scope
    content_.addAndMakeVisible(meters_);
    content_.addAndMakeVisible(scope_);

    // Panels
    content_.addAndMakeVisible(osc1Panel_);
    content_.addAndMakeVisible(osc2Panel_);
    content_.addAndMakeVisible(filterPanel_);
    content_.addAndMakeVisible(ampEnvPanel_);
    content_.addAndMakeVisible(filterEnvPanel_);
    content_.addAndMakeVisible(fx1Panel_);
    content_.addAndMakeVisible(fx2Panel_);
    content_.addAndMakeVisible(fx3Panel_);
    content_.addAndMakeVisible(arpPanel_);
    content_.addAndMakeVisible(realismPanel_);
    content_.addAndMakeVisible(lfoPanel_);
    content_.addAndMakeVisible(mpePanel_);
    content_.addAndMakeVisible(samplePanel_);
    content_.addAndMakeVisible(dbeamPanel_);
    content_.addAndMakeVisible(phraseSamplerPanel_);
    content_.addAndMakeVisible(performancePanel_);
    content_.addAndMakeVisible(rhythmPanel_);
    content_.addAndMakeVisible(keyboard_);
    content_.addAndMakeVisible(waveformDisplay_);
    proc.setWaveformDisplay(&waveformDisplay_);

    // Overlays (initially hidden)
    content_.addChildComponent(presetBrowser_);
    content_.addChildComponent(splitOverlay_);
    content_.addChildComponent(shortcutsOverlay_);

    // The keyboard stays with the window: a button, menu or knob that was
    // clicked must not take the arrow keys or Return. The browser and text
    // boxes still take it, and give it back when they close.
    setWantsKeyboardFocus(true);
    content_.setWantsKeyboardFocus(true);
    std::function<void(juce::Component&)> leaveFocus = [&](juce::Component& parent) {
        for (auto* child : parent.getChildren())
        {
            if (child == &presetBrowser_) continue;
            if (dynamic_cast<juce::Button*>(child) || dynamic_cast<juce::ComboBox*>(child) || dynamic_cast<juce::Slider*>(child))
                child->setMouseClickGrabsKeyboardFocus(false);
            leaveFocus(*child);
        }
    };
    leaveFocus(content_);
    content_.addMouseListener(this, true);

    splitOverlay_.onSplitChanged = [this](int note)
    {
        keyboard_.setSplitPoint(note);
        // Update performance panel slider to match
        if (auto* param = processor_.getParameters().getParameter("perfSplitPoint"))
        {
            param->beginChangeGesture();
            param->setValueNotifyingHost((note - 21) / 87.0f);
            param->endChangeGesture();
        }
    };

    performancePanel_.onSplitChanged = [this](int note)
    {
        keyboard_.setSplitPoint(note);
        splitOverlay_.setSplitPoint(note);
    };

    performancePanel_.onChooseSecondSound = [this] { showPresetBrowser(true); };
    performancePanel_.onSwapSounds = [this] { swapSounds(); };
    performancePanel_.onClearSecondSound = [this] { processor_.clearSecondSound(); };

    dbeamPanel_.onValueChanged = [this](float value)
    {
        if (auto* param = processor_.getParameters().getParameter("dbeamValue"))
        {
            param->beginChangeGesture();
            param->setValueNotifyingHost(value);
            param->endChangeGesture();
        }

        // Also route to target parameter based on dbeamTarget
        int target = static_cast<int>(*processor_.getParameters().getRawParameterValue("dbeamTarget"));
        switch (target)
        {
        case 0: // Filter cutoff
            if (auto* p = processor_.getParameters().getParameter("filterCutoff"))
            {
                float min = 20.0f, max = 20000.0f;
                p->beginChangeGesture();
                p->setValueNotifyingHost((min + value * (max - min) - 20.0f) / 19980.0f);
                p->endChangeGesture();
            }
            break;
        case 1: // Pitch bend
            // Pitch bend is handled per-note, store in a mod source
            break;
        case 2: // FX depth
            if (auto* p = processor_.getParameters().getParameter("fx1Param3"))
            {
                p->beginChangeGesture();
                p->setValueNotifyingHost(value);
                p->endChangeGesture();
            }
            break;
        case 3: // Master volume
            if (auto* p = processor_.getParameters().getParameter("masterVolume"))
            {
                p->beginChangeGesture();
                p->setValueNotifyingHost(value);
                p->endChangeGesture();
            }
            break;
        }
    };

    // The layout is drawn at a fixed design size and scaled to the window,
    // so every control stays visible at any size.
    int width = processor_.getWindowWidth(); // before the limits resize the window
    setResizable(true, true);
    getConstrainer()->setFixedAspectRatio((double)kDesignWidth / kDesignHeight);
    setResizeLimits(kDesignWidth / 2, kDesignHeight / 2, kDesignWidth * 2, kDesignHeight * 2);
    if (width <= 0)
    {
        width = kDesignWidth;
        if (const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
        {
            // leave room for the title bar and panels of the desktop
            const auto area = display->userArea;
            width = juce::jmin(width, area.getWidth() - 40, (area.getHeight() - 80) * kDesignWidth / kDesignHeight);
        }
    }
    width = juce::jlimit(kDesignWidth / 2, kDesignWidth * 2, width);
    setSize(width, juce::roundToInt(width * (double)kDesignHeight / kDesignWidth));

    // Start meter timer
    startTimerHz(10);

    // Load persisted app state (setlist, favorites, last preset)
    loadAppState();

    // The standalone app listens to the first MIDI input itself. As a plugin
    // the host delivers MIDI; grabbing a hardware port there would take it
    // away from the host.
    if (juce::JUCEApplicationBase::isStandaloneApp())
        openDefaultMidiInput();
}

void OpenSynthEditor::loadAppState()
{
    // Load setlist
    auto setlist = appStateManager_.loadSetlist();
    for (int i = 0; i < SetlistState::kNumSlots; ++i)
        setlistOverlay_.assignPresetToSlot(i, setlist.slotPresetNames[i]);

    // Load favorites
    auto favorites = appStateManager_.loadFavorites();
    for (int i = 0; i < FavoritesState::kNumSlots; ++i)
    {
        int idx = favorites.presetIndices[i];
        if (idx >= 0 && idx < kNumFullPresets)
            favorites_.assignPresetIndex(i, idx);
    }

    // The patch belongs to the processor. Opening the window must not
    // change it: only a brand-new instance, with nothing loaded or restored
    // yet, gets the last used preset.
    if (!processor_.hasPatch())
    {
        auto lastID = appStateManager_.loadLastPresetID();
        if (lastID.isEmpty() || findFactoryPresetIndex(lastID) < 0)
            loadPresetByIndex(0);
        else
            loadPresetByID(lastID);
    }
    else
    {
        showCurrentPatch();
    }

    // Refresh user presets in browser
    presetBrowser_.refreshUserPresets();
}

void OpenSynthEditor::saveAppState()
{
    // Save setlist
    SetlistState setlist;
    for (int i = 0; i < SetlistState::kNumSlots; ++i)
        setlist.slotPresetNames[i] = setlistOverlay_.getSlotPresetName(i);
    appStateManager_.saveSetlist(setlist);

    // Save favorites
    FavoritesState favorites;
    for (int i = 0; i < FavoritesState::kNumSlots; ++i)
        favorites.presetIndices[i] = favorites_.getPresetIndex(i);
    appStateManager_.saveFavorites(favorites);

    // Save last preset ID
    if (currentPresetIndex_ >= 0 && currentPresetIndex_ < kNumFullPresets)
        appStateManager_.saveLastPresetID(kFullPresets[currentPresetIndex_].id);
}

void OpenSynthEditor::handleMidiCC(int ccNumber, float value)
{
    midiLearnManager_.handleMidiCC(ccNumber, value, processor_.getParameters());
}

void OpenSynthEditor::openDefaultMidiInput()
{
    auto devices = juce::MidiInput::getAvailableDevices();
    if (devices.isEmpty()) return;

    // Prefer the first non-virtual device, or just the first one
    for (const auto& device : devices)
    {
        midiInput_ = juce::MidiInput::openDevice(device.identifier, this);
        if (midiInput_ != nullptr)
        {
            midiInput_->start();
            break;
        }
    }
}

void OpenSynthEditor::handleIncomingMidiMessage(juce::MidiInput* source, const juce::MidiMessage& message)
{
    juce::ignoreUnused(source);
    receiveMidi(message);
}

void OpenSynthEditor::receiveMidi(const juce::MidiMessage& message)
{
    // Everything is played on channel 1, as the piano on the screen is.
    if (message.isNoteOn())
    {
        int note = message.getNoteNumber();
        processor_.injectMidiMessage(juce::MidiMessage::noteOn(1, note, message.getFloatVelocity()));
        keyboard_.setKeyPressed(note);
    }
    else if (message.isNoteOff())
    {
        int note = message.getNoteNumber();
        processor_.injectMidiMessage(juce::MidiMessage::noteOff(1, note, 0.0f));
        keyboard_.setKeyReleased(note);
    }
    else if (message.isController())
    {
        handleMidiCC(message.getControllerNumber(), message.getControllerValue() / 127.0f);
        processor_.injectMidiMessage(juce::MidiMessage::controllerEvent(1, message.getControllerNumber(), message.getControllerValue()));
    }
    else if (message.isPitchWheel())
    {
        processor_.injectMidiMessage(juce::MidiMessage::pitchWheel(1, message.getPitchWheelValue()));
    }
    else if (message.isChannelPressure())
    {
        processor_.injectMidiMessage(juce::MidiMessage::channelPressureChange(1, message.getChannelPressureValue()));
    }
}

void OpenSynthEditor::timerCallback()
{
    int voices = processor_.getActiveVoiceCount();
    float cpu = processor_.getCpuLoad() * 100.0f;
    meters_.setVoiceCount(voices);
    meters_.setCpuLoad(cpu);

    const bool classic = processor_.getEngineMode() == EngineMode::Classic220;
    lfoPanel_.setEnabled(!classic); // the 2.2.0 engine has no working LFO
    lfoPanel_.setAlpha(classic ? 0.4f : 1.0f);
    engineLabel_.setText(classic ? "2.2.0 sound" : "Current sound", juce::dontSendNotification);

    const bool recording = processor_.isRecording();
    if (recording || wasRecording_)
    {
        const int seconds = static_cast<int>(processor_.getRecordedSeconds());
        recordButton_.setButtonText(recording ? juce::String(seconds / 60) + ":" + juce::String(seconds % 60).paddedLeft('0', 2)
                                              : juce::String("Rec"));
        recordButton_.setColour(juce::TextButton::buttonColourId, recording ? SynthColors::danger() : SynthColors::card());
        recordButton_.setColour(juce::TextButton::textColourOffId, recording ? SynthColors::text() : SynthColors::danger());
        if (wasRecording_ && !recording && !stoppedRecording_)
            showUndoFeedback("Recording ended: the sample rate changed. Saved in Music/Open Synth");
        stoppedRecording_ = false;
        wasRecording_ = recording;
    }

    const auto second = processor_.getSecondPatchInfo().name;
    performancePanel_.showSecondSound(processor_.hasSecondSound() && second.isEmpty() ? juce::String("Sound 2") : second);

    // Push audio buffer to scope
    auto buffer = processor_.getScopeBuffer();
    if (!buffer.empty())
        scope_.pushBuffer(buffer, 2);

    // A key can go up while another window has the keyboard.
    if (!heldKeys_.empty()) releaseKeys(!hasKeyboardFocus(true));
    // The app can be played as soon as its window has the keyboard. In a host
    // the keyboard is the host's until the window is clicked.
    if (!tookFocus_ && juce::JUCEApplicationBase::isStandaloneApp() && isShowing())
        if (auto* peer = getPeer(); peer != nullptr && peer->isFocused())
        {
            content_.grabKeyboardFocus();
            tookFocus_ = content_.hasKeyboardFocus(false);
        }

    // Update undo/redo button states
    undoButton_.setEnabled(processor_.getUndoManager().canUndo());
    redoButton_.setEnabled(processor_.getUndoManager().canRedo());
    undoButton_.setColour(juce::TextButton::textColourOffId,
        processor_.getUndoManager().canUndo() ? SynthColors::text() : SynthColors::textDim());
    redoButton_.setColour(juce::TextButton::textColourOffId,
        processor_.getUndoManager().canRedo() ? SynthColors::text() : SynthColors::textDim());

    // Fade out undo feedback
    if (undoFeedbackCounter_ > 0)
    {
        undoFeedbackCounter_--;
        if (undoFeedbackCounter_ <= 0)
            undoFeedbackLabel_.setVisible(false);
    }
}

void OpenSynthEditor::showPresetBrowser(bool forSecondSound)
{
    choosingSecondSound_ = forSecondSound;
    presetBrowser_.setHeading(forSecondSound ? "CHOOSE SOUND 2" : "PRESET BROWSER");
    const auto patch = forSecondSound ? processor_.getSecondPatchInfo() : processor_.getPatchInfo();
    presetBrowser_.setCurrentPreset(findFactoryPresetIndex(patch.id), patch.name.isNotEmpty() ? patch.name : juce::String("-"));
    presetBrowser_.setVisible(true);
    presetBrowser_.toFront(true);
}

void OpenSynthEditor::showSetlistMode()
{
    setlistOverlay_.setVisible(true);
    setlistOverlay_.toFront(true);
}

void OpenSynthEditor::loadFavoritePreset(int index)
{
    int presetIdx = favorites_.getPresetIndex(index);
    if (presetIdx >= 0 && presetIdx < kNumFullPresets)
        loadPresetByIndex(presetIdx);
}

void OpenSynthEditor::loadPresetByIndex(int index)
{
    if (index >= 0 && index < kNumFullPresets) {
        currentPresetIndex_ = index;
        loadPresetByID(kFullPresets[index].id);
    }
}

void OpenSynthEditor::loadPresetByID(const juce::String& id)
{
    // The processor loads the preset (parameters, engine, samples); the
    // window only shows the result.
    if (processor_.loadFactoryPresetById(id))
        showCurrentPatch();
}

// Bring title, browser selection and sample panel in line with the processor's patch.
void OpenSynthEditor::showCurrentPatch()
{
    const auto patch = processor_.getPatchInfo();
    if (patch.kind == OpenSynthProcessor::PatchInfo::Kind::Factory)
    {
        const int index = findFactoryPresetIndex(patch.id);
        if (index >= 0)
            currentPresetIndex_ = index;
        presetBrowser_.setCurrentPreset(index, patch.name);
    }
    else if (patch.kind == OpenSynthProcessor::PatchInfo::Kind::User)
    {
        presetBrowser_.setCurrentPreset(-1, patch.name);
    }
    if (patch.name.isNotEmpty())
        titleLabel_.setText(patch.name, juce::dontSendNotification);
    samplePanel_.refresh();
}

void OpenSynthEditor::saveCurrentPreset()
{
    askPresetName(titleLabel_.getText());
}

void OpenSynthEditor::askPresetName(const juce::String& suggestion)
{
    auto* alert = new juce::AlertWindow("Save Preset", "Enter a name for your preset:", juce::AlertWindow::QuestionIcon, this);
    alert->addTextEditor("name", suggestion, "Preset Name");
    alert->addButton("Save", 1, juce::KeyPress(juce::KeyPress::returnKey));
    alert->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));

    alert->enterModalState(true, juce::ModalCallbackFunction::create(
        [alert, window = juce::Component::SafePointer<OpenSynthEditor>(this)](int result)
    {
        // The plugin window may have been closed while the dialog was open.
        if (result != 1 || window == nullptr) return;
        const auto name = alert->getTextEditorContents("name").trim();
        if (name.isEmpty()) return;
        if (window->userPresetManager_.hasPreset(name))
            window->confirmReplacePreset(name);
        else
            window->storePreset(name);
    }), true); // deletes the dialog
    // So the name can be typed right away. The dialog's window only has the
    // keyboard a moment after it opens.
    juce::Timer::callAfterDelay(150, [box = juce::Component::SafePointer<juce::TextEditor>(alert->getTextEditor("name"))]
    {
        if (box != nullptr) box->grabKeyboardFocus();
    });
}

void OpenSynthEditor::confirmReplacePreset(const juce::String& name)
{
    auto* alert = new juce::AlertWindow("Replace Preset", "\"" + name + "\" already exists. Replace it?",
                                        juce::AlertWindow::WarningIcon, this);
    alert->addButton("Replace", 1);
    alert->addButton("Back", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    alert->enterModalState(true, juce::ModalCallbackFunction::create(
        [name, window = juce::Component::SafePointer<OpenSynthEditor>(this)](int result)
    {
        if (window == nullptr) return;
        if (result == 1) window->storePreset(name);
        else window->askPresetName(name);
    }), true); // deletes the dialog
}

void OpenSynthEditor::storePreset(const juce::String& name)
{
    if (userPresetManager_.savePreset(name, "Custom", {}, processor_.getParameters()))
    {
        processor_.patchSavedAs(name);
        showCurrentPatch();
        presetBrowser_.refreshUserPresets();
        showUndoFeedback("Preset Saved");
    }
    else
    {
        showUndoFeedback("Preset not saved: disk full, or no access to the presets folder");
    }
}

void OpenSynthEditor::toggleRecording()
{
    if (!processor_.isRecording())
    {
        if (!processor_.startRecording())
            showUndoFeedback("Cannot record: no audio, or no access to the Music folder");
        return;
    }
    stoppedRecording_ = true;
    const auto take = processor_.stopRecording();
    if (take.complete)
        showUndoFeedback("Saved in Music/Open Synth");
    else
        showUndoFeedback("Saved, but parts are missing: disk full or too slow");
}

void OpenSynthEditor::showUndoFeedback(const juce::String& text)
{
    undoFeedbackLabel_.setText(text, juce::dontSendNotification);
    undoFeedbackLabel_.setVisible(true);
    undoFeedbackLabel_.toFront(false);
    undoFeedbackCounter_ = 30; // ~3 seconds at 10Hz timer
}

void OpenSynthEditor::paint(juce::Graphics& g)
{
    g.fillAll(SynthColors::background());

    // Animated grid lines with subtle pulse
    float alpha = 0.08f + 0.04f * std::sin(juce::Time::getMillisecondCounter() / 2000.0f);
    g.setColour(SynthColors::neonPurple().withAlpha(alpha));
    for (int x = 0; x < getWidth(); x += 40)
        g.drawVerticalLine(x, 0, getHeight());
    for (int y = 0; y < getHeight(); y += 40)
        g.drawHorizontalLine(y, 0, getWidth());

    // Horizon line (synthwave sunset effect)
    float horizonY = getHeight() * 0.65f;
    g.setColour(SynthColors::hotPink().withAlpha(0.05f));
    g.drawHorizontalLine((int)horizonY, 0, (float)getWidth());
    g.setColour(SynthColors::hotPink().withAlpha(0.03f));
    g.drawHorizontalLine((int)horizonY - 1, 0, (float)getWidth());
    g.drawHorizontalLine((int)horizonY + 1, 0, (float)getWidth());
}

void OpenSynthEditor::resized()
{
    processor_.setWindowWidth(getWidth());
    content_.setBounds(0, 0, kDesignWidth, kDesignHeight);
    content_.setTransform(juce::AffineTransform::scale((float)getWidth() / kDesignWidth,
                                                       (float)getHeight() / kDesignHeight));

    auto b = content_.getLocalBounds().reduced(12);
    const int gap = 12;

    // Header
    auto header = b.removeFromTop(40);
    shortcutsButton_.setBounds(header.removeFromRight(32).reduced(2, 0));
    undoButton_.setBounds(header.removeFromRight(56).reduced(2, 0));
    redoButton_.setBounds(header.removeFromRight(56).reduced(2, 0));
    presetButton_.setBounds(header.removeFromRight(72).reduced(2, 0));
    setlistButton_.setBounds(header.removeFromRight(72).reduced(2, 0));
    recordButton_.setBounds(header.removeFromRight(64).reduced(2, 0));
    titleLabel_.setBounds(header.removeFromLeft(254));
    favorites_.setBounds(header.removeFromLeft(270));
    engineLabel_.setBounds(header.removeFromLeft(104).reduced(4, 8));
    meters_.setBounds(header.removeFromLeft(140).reduced(2, 0));
    scope_.setBounds(header.removeFromLeft(90).reduced(2, 0));
    masterLabel_.setBounds(header.removeFromLeft(50));
    masterSlider_.setBounds(header.withTrimmedRight(8));
    b.removeFromTop(10);

    // One row of equally wide panels
    auto row = [&b, gap](int height, std::initializer_list<juce::Component*> panels)
    {
        auto r = b.removeFromTop(height);
        const int count = static_cast<int>(panels.size());
        const int width = (r.getWidth() - gap * (count - 1)) / count;
        for (auto* panel : panels)
        {
            panel->setBounds(r.removeFromLeft(width));
            r.removeFromLeft(gap);
        }
        b.removeFromTop(gap);
    };
    row(158, {&osc1Panel_, &osc2Panel_, &filterPanel_, &arpPanel_});
    row(158, {&ampEnvPanel_, &filterEnvPanel_, &fx1Panel_, &fx2Panel_, &fx3Panel_});
    row(158, {&realismPanel_, &lfoPanel_, &mpePanel_, &dbeamPanel_, &performancePanel_});

    auto samples = b.removeFromTop(172);
    b.removeFromTop(gap);
    waveformDisplay_.setBounds(samples.removeFromRight(204));
    samples.removeFromRight(gap);
    rhythmPanel_.setBounds(samples.removeFromRight(340));
    samples.removeFromRight(gap);
    phraseSamplerPanel_.setBounds(samples.removeFromRight(240));
    samples.removeFromRight(gap);
    samplePanel_.setBounds(samples);

    keyboard_.setBounds(b);

    // Overlays fill the whole window
    const auto all = content_.getLocalBounds();
    presetBrowser_.setBounds(all);
    setlistOverlay_.setBounds(all);
    shortcutsOverlay_.setBounds(all);
    splitOverlay_.setBounds(keyboard_.getBounds());
    undoFeedbackLabel_.setBounds(all.withSizeKeepingCentre(500, 40));
}

// ── D-Beam Panel ────────────────────────────────────────────────────────────

DBeamPanel::DBeamPanel(juce::AudioProcessorValueTreeState& apvts)
    : apvts_(apvts)
{
    targetSelector_.addItemList({"Filter Cutoff", "Pitch Bend", "FX Depth", "Master Volume"}, 1);
    addAndMakeVisible(targetSelector_);
    targetAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        apvts_, "dbeamTarget", targetSelector_);
}

void DBeamPanel::paint(juce::Graphics& g)
{
    auto b = getLocalBounds().toFloat();
    g.setColour(SynthColors::card());
    g.fillRoundedRectangle(b, 8.0f);

    g.setColour(SynthColors::neonYellow());
    g.setFont(juce::Font(juce::FontOptions(14.0f, juce::Font::bold)));
    g.drawText("D-BEAM", 12, 8, 120, 20, juce::Justification::left);
    g.setColour(SynthColors::gridLine());
    g.drawHorizontalLine(32, 8, getWidth() - 8);

    // Draw horizontal bar representing current value
    int barY = 68;
    int barHeight = 20;
    int barX = 12;
    int barWidth = getWidth() - 24;

    g.setColour(SynthColors::surface());
    g.fillRoundedRectangle((float)barX, (float)barY, (float)barWidth, (float)barHeight, 4.0f);

    // Filled portion
    int fillWidth = static_cast<int>(barWidth * currentValue_);
    juce::Colour beamColor = SynthColors::neonYellow().withAlpha(0.6f + 0.4f * currentValue_);
    g.setColour(beamColor);
    g.fillRoundedRectangle((float)barX, (float)barY, (float)fillWidth, (float)barHeight, 4.0f);

    // Glow line at the value position
    g.setColour(SynthColors::neonYellow().brighter());
    g.drawVerticalLine(barX + fillWidth, barY, barY + barHeight);

    // Value text
    g.setColour(SynthColors::text());
    g.setFont(juce::Font(juce::FontOptions(11.0f)));
    g.drawText(juce::String(static_cast<int>(currentValue_ * 100)) + "%",
               barX, barY + barHeight + 4, barWidth, 16, juce::Justification::centred);

    // Instruction
    g.setColour(SynthColors::textDim());
    g.setFont(juce::Font(juce::FontOptions(10.0f)));
    g.drawText("Click & drag vertically to control",
               barX, barY + barHeight + 20, barWidth, 16, juce::Justification::centred);
}

void DBeamPanel::resized()
{
    targetSelector_.setBounds(12, 36, getWidth() - 24, 22);
}

void DBeamPanel::mouseDown(const juce::MouseEvent& e)
{
    dragging_ = true;
    updateValueFromY(e.getPosition().getY());
}

void DBeamPanel::mouseDrag(const juce::MouseEvent& e)
{
    if (dragging_)
        updateValueFromY(e.getPosition().getY());
}

void DBeamPanel::mouseUp(const juce::MouseEvent&)
{
    dragging_ = false;
}

void DBeamPanel::updateValueFromY(int y)
{
    float norm = 1.0f - juce::jlimit(0.0f, 1.0f, (float)(y - 50) / (getHeight() - 70));
    currentValue_ = norm;
    if (onValueChanged)
        onValueChanged(currentValue_);
    repaint();
}

// ── Phrase Sampler Panel ────────────────────────────────────────────────────

PhraseSamplerPanel::PhraseSamplerPanel(OpenSynthProcessor& processor)
    : processor_(processor)
{
    setOpaque(false);

    loadButton_.setButtonText("Load");
    loadButton_.setColour(juce::TextButton::buttonColourId, SynthColors::card());
    loadButton_.setColour(juce::TextButton::textColourOffId, SynthColors::neonYellow());
    loadButton_.onClick = [this]() { loadFile(); };
    addAndMakeVisible(loadButton_);

    playButton_.setButtonText("Play");
    playButton_.setColour(juce::TextButton::buttonColourId, SynthColors::card());
    playButton_.setColour(juce::TextButton::textColourOffId, SynthColors::cyan());
    playButton_.onClick = [this]() { play(); };
    addAndMakeVisible(playButton_);

    stopButton_.setButtonText("Stop");
    stopButton_.setColour(juce::TextButton::buttonColourId, SynthColors::card());
    stopButton_.setColour(juce::TextButton::textColourOffId, SynthColors::danger());
    stopButton_.onClick = [this]() { stop(); };
    addAndMakeVisible(stopButton_);

    loopButton_.setButtonText("Loop");
    loopButton_.setColour(juce::ToggleButton::textColourId, SynthColors::textDim());
    loopButton_.setColour(juce::ToggleButton::tickColourId, SynthColors::hotPink());
    loopButton_.onClick = [this]() {
        processor_.phraseSample.looping.store(loopButton_.getToggleState(),
                                               std::memory_order_release);
    };
    addAndMakeVisible(loopButton_);

    fileLabel_.setText("No file loaded", juce::dontSendNotification);
    fileLabel_.setColour(juce::Label::textColourId, SynthColors::textDim());
    fileLabel_.setFont(juce::Font(juce::FontOptions(11.0f)));
    addAndMakeVisible(fileLabel_);

    posLabel_.setText("", juce::dontSendNotification);
    posLabel_.setColour(juce::Label::textColourId, SynthColors::cyan());
    posLabel_.setFont(juce::Font(juce::FontOptions(10.0f)));
    addAndMakeVisible(posLabel_);

    volumeSlider_.setSliderStyle(juce::Slider::LinearHorizontal);
    volumeSlider_.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    volumeSlider_.setRange(0.0, 1.0, 0.01);
    volumeSlider_.setValue(0.8);
    volumeSlider_.onValueChange = [this]() {
        processor_.phraseSample.volume = static_cast<float>(volumeSlider_.getValue());
    };
    addAndMakeVisible(volumeSlider_);

    formatManager_.registerBasicFormats();

    startTimerHz(15);
}

PhraseSamplerPanel::~PhraseSamplerPanel() = default;

void PhraseSamplerPanel::paint(juce::Graphics& g)
{
    auto b = getLocalBounds().toFloat();
    float w = b.getWidth();

    g.setColour(SynthColors::card());
    g.fillRoundedRectangle(b, 8.0f);

    g.setColour(SynthColors::hotPink());
    g.setFont(juce::Font(juce::FontOptions(14.0f, juce::Font::bold)));
    g.drawText("PHRASE SAMPLER", 12, 8, 150, 20, juce::Justification::left);
    g.setColour(SynthColors::gridLine());
    g.drawHorizontalLine(32, 8, w - 8);

    // Waveform area
    float waveY = 92.0f;
    float waveH = 42.0f;
    g.setColour(SynthColors::surface());
    g.fillRoundedRectangle(12.0f, waveY, w - 24.0f, waveH, 4.0f);

    // Draw real waveform thumbnail
    if (!thumbnail_.empty())
    {
        float cy = waveY + waveH * 0.5f;
        float scale = waveH * 0.45f;
        int numSamples = static_cast<int>(thumbnail_.size());

        // Center line
        g.setColour(SynthColors::gridLine().withAlpha(0.3f));
        g.drawHorizontalLine(static_cast<int>(cy), 12.0f, w - 12.0f);

        // Waveform
        g.setColour(SynthColors::hotPink());
        juce::Path path;
        float xStep = (w - 24.0f) / static_cast<float>(numSamples - 1);
        path.startNewSubPath(12.0f, cy - thumbnail_[0] * scale);
        for (int i = 1; i < numSamples; ++i)
            path.lineTo(12.0f + i * xStep, cy - thumbnail_[i] * scale);
        g.strokePath(path, juce::PathStrokeType(1.5f));

        // Playhead position
        if (processor_.phraseSample.playing.load(std::memory_order_acquire))
        {
            int pos = processor_.phraseSample.playPosition.load(std::memory_order_relaxed);
            int total = processor_.phraseSample.getNumSamples();
            if (total > 0)
            {
                float px = 12.0f + (w - 24.0f) * static_cast<float>(pos) / static_cast<float>(total);
                g.setColour(SynthColors::neonYellow());
                g.drawVerticalLine(static_cast<int>(px), waveY, waveY + waveH);
            }
        }
    }
    else
    {
        // Empty state — animated placeholder dots
        g.setColour(SynthColors::neonPurple().withAlpha(0.3f));
        float cy = waveY + waveH * 0.5f;
        for (int i = 0; i < static_cast<int>(w) - 24; i += 4)
        {
            float y = cy + std::sin(i * 0.1f + juce::Time::getMillisecondCounter() / 500.0f) * 8.0f;
            g.fillEllipse(12.0f + i, y, 2.0f, 2.0f);
        }
    }
}

void PhraseSamplerPanel::resized()
{
    int y = 38;
    loadButton_.setBounds(12, y, 52, 22);
    playButton_.setBounds(68, y, 44, 22);
    stopButton_.setBounds(116, y, 44, 22);
    loopButton_.setBounds(164, y, 50, 22);
    y += 26;
    fileLabel_.setBounds(12, y, getWidth() - 24, 16);
    y += 18;
    posLabel_.setBounds(12, y, getWidth() - 24, 14);
    y += 16;
    // Waveform area is drawn in paint() at fixed y
    volumeSlider_.setBounds(12, getHeight() - 26, getWidth() - 24, 18);
}

void PhraseSamplerPanel::timerCallback()
{
    // Update playhead position label
    if (processor_.phraseSample.playing.load(std::memory_order_acquire))
    {
        int pos = processor_.phraseSample.playPosition.load(std::memory_order_relaxed);
        int total = processor_.phraseSample.getNumSamples();
        double sr = processor_.phraseSample.sampleRate;
        if (total > 0 && sr > 0)
        {
            double posSec = static_cast<double>(pos) / sr;
            double totalSec = static_cast<double>(total) / sr;
            auto fmtTime = [](double s) -> juce::String {
                int min = static_cast<int>(s) / 60;
                double sec = s - min * 60;
                return juce::String::formatted("%d:%05.2f", min, sec);
            };
            posLabel_.setText(fmtTime(posSec) + " / " + fmtTime(totalSec),
                              juce::dontSendNotification);
        }
        repaint();
    }
    else if (!posLabel_.getText().isEmpty())
    {
        posLabel_.setText("", juce::dontSendNotification);
    }
}

void PhraseSamplerPanel::loadFile()
{
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Select an audio file...",
        juce::File::getSpecialLocation(juce::File::userMusicDirectory),
        "*.wav;*.aiff;*.flac;*.ogg");

    fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this](const juce::FileChooser& chooser)
    {
        auto file = chooser.getResult();
        if (file == juce::File()) return;

        auto* reader = formatManager_.createReaderFor(file);
        if (reader == nullptr)
        {
            fileLabel_.setText("Failed to load", juce::dontSendNotification);
            fileLabel_.setColour(juce::Label::textColourId, SynthColors::danger());
            return;
        }

        // Read entire file into the processor's phrase buffer
        int numSamples = static_cast<int>(reader->lengthInSamples);
        int numChannels = reader->numChannels;
        double sampleRate = reader->sampleRate;

        // Decode into a new buffer, then swap it in under the lock. Resizing the
        // live buffer while the audio thread plays it reads freed memory.
        juce::AudioBuffer<float> incoming(numChannels, numSamples);
        reader->read(&incoming, 0, numSamples, 0, true, true);
        delete reader;

        {
            const juce::SpinLock::ScopedLockType phraseLock(processor_.phraseSample.lock);
            std::swap(processor_.phraseSample.buffer, incoming);
            processor_.phraseSample.sampleRate = sampleRate;
            processor_.phraseSample.stop();
        }

        auto& buf = processor_.phraseSample.buffer;

        currentFile_ = file;
        fileLabel_.setText(file.getFileNameWithoutExtension(), juce::dontSendNotification);
        fileLabel_.setColour(juce::Label::textColourId, SynthColors::text());

        // Build waveform thumbnail (downsample for display)
        const int kThumbnailSize = 256;
        thumbnail_.resize(kThumbnailSize);
        thumbnailSamples_ = numSamples;
        const float* ch0 = buf.getReadPointer(0);
        int samplesPerBucket = numSamples / kThumbnailSize;
        if (samplesPerBucket < 1) samplesPerBucket = 1;
        for (int i = 0; i < kThumbnailSize; ++i)
        {
            float maxVal = 0.0f;
            int start = i * samplesPerBucket;
            int end = std::min(start + samplesPerBucket, numSamples);
            for (int s = start; s < end; ++s)
                maxVal = std::max(maxVal, std::abs(ch0[s]));
            thumbnail_[i] = maxVal;
        }

        repaint();
    });
}

void PhraseSamplerPanel::play()
{
    if (processor_.phraseSample.getNumSamples() > 0)
    {
        processor_.phraseSample.start();
        fileLabel_.setText(currentFile_.getFileNameWithoutExtension() + " (playing)",
                           juce::dontSendNotification);
    }
}

void PhraseSamplerPanel::stop()
{
    processor_.phraseSample.stop();
    if (currentFile_.existsAsFile())
    {
        fileLabel_.setText(currentFile_.getFileNameWithoutExtension(),
                           juce::dontSendNotification);
    }
    posLabel_.setText("", juce::dontSendNotification);
    repaint();
}

// ── Sample Panel ────────────────────────────────────────────────────────────

SamplePanel::SamplePanel(juce::AudioProcessorValueTreeState& apvts, OpenSynthProcessor& processor)
    : apvts_(apvts), processor_(processor),
      mixKnob_("Mix", SynthColors::hotPink()),
      attackKnob_("Atk", SynthColors::cyan()),
      decayKnob_("Dec", SynthColors::cyan()),
      sustainKnob_("Sus", SynthColors::cyan()),
      releaseKnob_("Rel", SynthColors::cyan())
{
    setOpaque(false);

    sampleNameLabel_.setText("No sample loaded", juce::dontSendNotification);
    sampleNameLabel_.setFont(juce::Font(juce::FontOptions(11.0f)));
    sampleNameLabel_.setColour(juce::Label::textColourId, SynthColors::textDim());
    addAndMakeVisible(sampleNameLabel_);

    categoryLabel_.setText("", juce::dontSendNotification);
    categoryLabel_.setFont(juce::Font(juce::FontOptions(10.0f)));
    categoryLabel_.setColour(juce::Label::textColourId, SynthColors::textDim());
    addAndMakeVisible(categoryLabel_);

    zoneCountLabel_.setText("Zones: 0", juce::dontSendNotification);
    zoneCountLabel_.setFont(juce::Font(juce::FontOptions(10.0f)));
    zoneCountLabel_.setColour(juce::Label::textColourId, SynthColors::textDim());
    addAndMakeVisible(zoneCountLabel_);

    mixKnob_.setRange(0.0, 1.0, 0.01);
    mixKnob_.setValue(0.0);
    addAndMakeVisible(mixKnob_);
    mixAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts_, "sampleMix", mixKnob_);

    // ADSR knobs for sample envelope
    attackKnob_.setRange(0.1, 5000.0, 0.1);
    attackKnob_.setSkewFactorFromMidPoint(100.0);
    attackKnob_.setValue(10.0);
    addAndMakeVisible(attackKnob_);
    attackAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts_, "sampleAttack", attackKnob_);

    decayKnob_.setRange(1.0, 5000.0, 0.1);
    decayKnob_.setSkewFactorFromMidPoint(200.0);
    decayKnob_.setValue(100.0);
    addAndMakeVisible(decayKnob_);
    decayAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts_, "sampleDecay", decayKnob_);

    sustainKnob_.setRange(0.0, 1.0, 0.01);
    sustainKnob_.setValue(1.0);
    addAndMakeVisible(sustainKnob_);
    sustainAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts_, "sampleSustain", sustainKnob_);

    releaseKnob_.setRange(1.0, 10000.0, 0.1);
    releaseKnob_.setSkewFactorFromMidPoint(500.0);
    releaseKnob_.setValue(200.0);
    addAndMakeVisible(releaseKnob_);
    releaseAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts_, "sampleRelease", releaseKnob_);

    browseButton_.setButtonText("Browse...");
    browseButton_.setColour(juce::TextButton::buttonColourId, SynthColors::card());
    browseButton_.setColour(juce::TextButton::textColourOffId, SynthColors::neonYellow());
    browseButton_.onClick = [this]() { browseForSample(); };
    addAndMakeVisible(browseButton_);

    clearButton_.setButtonText("Clear");
    clearButton_.setColour(juce::TextButton::buttonColourId, SynthColors::card());
    clearButton_.setColour(juce::TextButton::textColourOffId, SynthColors::danger());
    clearButton_.onClick = [this]() { clearSample(); };
    addAndMakeVisible(clearButton_);

    editZonesButton_.setButtonText("Edit Zones");
    editZonesButton_.setColour(juce::TextButton::buttonColourId, SynthColors::card());
    editZonesButton_.setColour(juce::TextButton::textColourOffId, SynthColors::cyan());
    editZonesButton_.onClick = [this]() { showZoneEditor(); };
    addAndMakeVisible(editZonesButton_);

    zoneViewport_.setViewedComponent(&zoneContainer_, false);
    zoneViewport_.setScrollBarsShown(true, false);
    addAndMakeVisible(zoneViewport_);

    startTimerHz(5);
}

void SamplePanel::paint(juce::Graphics& g)
{
    auto b = getLocalBounds().toFloat();
    g.setColour(SynthColors::card());
    g.fillRoundedRectangle(b, 8.0f);

    g.setColour(SynthColors::hotPink());
    g.setFont(juce::Font(juce::FontOptions(14.0f, juce::Font::bold)));
    g.drawText("SAMPLE PLAYER", 12, 8, 150, 20, juce::Justification::left);
    g.setColour(SynthColors::gridLine());
    g.drawHorizontalLine(32, 8, getWidth() - 8);
}

void SamplePanel::resized()
{
    int y = 38;
    sampleNameLabel_.setBounds(12, y, 354, 18);
    y += 18;
    categoryLabel_.setBounds(12, y, 354, 16);
    y += 18;
    zoneCountLabel_.setBounds(12, y, 354, 16);
    y += 22;

    // Left: knobs and buttons. Right: the zone list, over the full height.
    const int left = juce::jmin(getWidth() - 24, 366);
    int x = 12;
    for (auto* knob : {&mixKnob_, &attackKnob_, &decayKnob_, &sustainKnob_, &releaseKnob_})
    {
        knob->setBounds(x, y, 54, 72);
        x += 57;
    }
    browseButton_.setBounds(x + 4, y, 72, 22);
    clearButton_.setBounds(x + 4, y + 25, 72, 22);
    editZonesButton_.setBounds(x + 4, y + 50, 72, 22);
    y = 38;

    zoneViewport_.setBounds(24 + left, y, getWidth() - left - 36, getHeight() - y - 8);
    zoneContainer_.setBounds(0, 0, zoneViewport_.getWidth() - 4, 200);

}

void SamplePanel::refresh()
{
    rebuildZoneList();
}

void SamplePanel::timerCallback()
{
    refresh();
}

void SamplePanel::browseForSample()
{
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Select a sample or manifest...",
        juce::File::getSpecialLocation(juce::File::userMusicDirectory),
        "*.wav;*.aiff;*.flac;*.json");

    fileChooser_->launchAsync(
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this](const juce::FileChooser& chooser)
    {
        auto file = chooser.getResult();
        if (file == juce::File())
            return;
        loadFile(file);
    });
}

void SamplePanel::clearSample()
{
    loadFailed_ = false;
    processor_.clearSample();
    rebuildZoneList();
}

void SamplePanel::rebuildZoneList()
{
    updateSampleLabels();
    zoneLabels_.clear();

    auto* engine = processor_.getSynth().getEngine();
    auto* player = engine ? engine->getSamplePlayer() : nullptr;
    int zoneCount = player ? player->zoneCount() : 0;
    zoneCountLabel_.setText("Zones: " + juce::String(zoneCount), juce::dontSendNotification);

    // The rows belong to zoneLabels_; clearing it above took them off the list.
    auto addRow = [this](const juce::String& text, juce::Colour colour) {
        zoneLabels_.push_back(std::make_unique<juce::Label>());
        auto* label = zoneLabels_.back().get();
        label->setText(text, juce::dontSendNotification);
        label->setFont(juce::Font(juce::FontOptions(10.0f)));
        label->setColour(juce::Label::textColourId, colour);
        zoneContainer_.addAndMakeVisible(label);
        return label;
    };

    if (!player || zoneCount == 0)
    {
        zoneContainer_.setSize(zoneViewport_.getWidth() - 4, 20);
        addRow("No zones loaded", SynthColors::textDim())->setBounds(4, 2, zoneContainer_.getWidth() - 8, 16);
        return;
    }

    int rowH = 18;
    int totalH = zoneCount * rowH + 4;
    zoneContainer_.setSize(zoneViewport_.getWidth() - 4, totalH);

    int y = 2;
    for (const auto& zone : player->getZones())
    {
        juce::String layers;
        int layerCount = 0;
        for (int i = 0; i < static_cast<int>(VelocityLayer::Count); ++i)
        {
            if (zone->streams[i])
            {
                if (layerCount > 0) layers += ", ";
                switch (static_cast<VelocityLayer>(i))
                {
                    case VelocityLayer::Soft:   layers += "S"; break;
                    case VelocityLayer::Medium: layers += "M"; break;
                    case VelocityLayer::Loud:   layers += "L"; break;
                    default: break;
                }
                ++layerCount;
            }
        }
        if (layerCount == 0) layers = "-";

        juce::String text = juce::String("Root ") + juce::MidiMessage::getMidiNoteName(zone->rootNote, true, true, 3)
            + " | " + juce::MidiMessage::getMidiNoteName(zone->minNote, true, true, 3)
            + "-" + juce::MidiMessage::getMidiNoteName(zone->maxNote, true, true, 3)
            + " | Vel " + juce::String(static_cast<int>(zone->minVelocity * 127))
            + "-" + juce::String(static_cast<int>(zone->maxVelocity * 127))
            + " | " + layers
            + (zone->rrGroup > 0 ? " | RR:" + juce::String(zone->rrGroup) : "")
            + (zone->isReleaseSample ? " | REL" : "")
            + (zone->startOffset > 0 ? " | Off:" + juce::String(zone->startOffset) : "");

        addRow(text, SynthColors::text())->setBounds(4, y, zoneContainer_.getWidth() - 8, rowH);
        y += rowH;
    }

    // Release zones
    for (const auto& zone : player->getReleaseZones())
    {
        juce::String text = juce::String("REL ") + juce::MidiMessage::getMidiNoteName(zone->rootNote, true, true, 3)
            + " | " + juce::MidiMessage::getMidiNoteName(zone->minNote, true, true, 3)
            + "-" + juce::MidiMessage::getMidiNoteName(zone->maxNote, true, true, 3);

        addRow(text, SynthColors::danger())->setBounds(4, y, zoneContainer_.getWidth() - 8, rowH);
        y += rowH;
    }
}

// ── Drag & Drop ──────────────────────────────────────────────────────────────

bool SamplePanel::isInterestedInFileDrag(const juce::StringArray& files)
{
    for (const auto& f : files)
    {
        if (f.endsWithIgnoreCase(".wav") || f.endsWithIgnoreCase(".aiff")
            || f.endsWithIgnoreCase(".flac") || f.endsWithIgnoreCase(".json"))
            return true;
    }
    return false;
}

void SamplePanel::filesDropped(const juce::StringArray& files, int /*x*/, int /*y*/)
{
    if (files.isEmpty()) return;
    loadFile(juce::File(files[0]));
}

void SamplePanel::loadFile(const juce::File& file)
{
    // The processor builds the new sample set aside and swaps it in, so the
    // audio thread never sees a half-loaded one.
    loadFailed_ = !processor_.loadSampleFile(file);
    if (!loadFailed_)
        if (auto* mix = processor_.getParameters().getParameter("sampleMix"))
            if (mix->getValue() <= 0.0f)
                mix->setValueNotifyingHost(mix->getDefaultValue() > 0.0f ? mix->getDefaultValue() : 0.8f);
    rebuildZoneList();
}

// Name and kind of the loaded sample set, from the processor's patch.
void SamplePanel::updateSampleLabels()
{
    const auto source = processor_.getSampleSource();
    auto* engine = processor_.getSynth().getEngine();
    auto* player = engine ? engine->getSamplePlayer() : nullptr;
    const int zones = player ? player->zoneCount() : 0;

    juce::String name, kind;
    if (loadFailed_)
    {
        name = "Could not load that file";
    }
    else if (source.startsWith("factory:"))
    {
        if (const auto* preset = getFactoryPreset(findFactoryPresetIndex(source.fromFirstOccurrenceOf("factory:", false, false))))
            name = preset->name;
        kind = "Factory sample set";
    }
    else if (source.startsWith("file:"))
    {
        const juce::File file(source.fromFirstOccurrenceOf("file:", false, false));
        name = file.getFileNameWithoutExtension();
        kind = file.hasFileExtension("json") ? "Multi-sample" : "Single sample (C3 root)";
    }
    else if (zones > 0)
    {
        name = "Sample set loaded";
    }

    if (!loadFailed_ && processor_.isSampleMissing())
        kind = "Samples not found on this computer";

    if (name.isEmpty())
    {
        sampleNameLabel_.setText("No sample loaded", juce::dontSendNotification);
        sampleNameLabel_.setColour(juce::Label::textColourId, SynthColors::textDim());
    }
    else
    {
        sampleNameLabel_.setText(name, juce::dontSendNotification);
        sampleNameLabel_.setColour(juce::Label::textColourId, loadFailed_ ? SynthColors::danger() : SynthColors::text());
    }
    categoryLabel_.setText(kind, juce::dontSendNotification);
}

// ── Zone Editor ─────────────────────────────────────────────────────────────

static const juce::Colour zoneColors[] = {
    juce::Colour(0xFF00F0FF),  // cyan
    juce::Colour(0xFFFF7EDB),  // hot pink
    juce::Colour(0xFFF3E70F),  // yellow
    juce::Colour(0xFF8F00FF),  // purple
    juce::Colour(0xFF00FF7F),  // green
    juce::Colour(0xFFFF6600),  // orange
    juce::Colour(0xFF6666FF),  // blue
    juce::Colour(0xFFFF0066),  // red
};

ZoneEditor::ZoneEditor(OpenSynthProcessor& processor, std::function<void()> onClose)
    : processor_(processor), onClose_(std::move(onClose))
{
    setOpaque(false);

    titleLabel_.setText("ZONE EDITOR", juce::dontSendNotification);
    titleLabel_.setFont(juce::Font(juce::FontOptions(16.0f, juce::Font::bold)));
    titleLabel_.setColour(juce::Label::textColourId, SynthColors::cyan());
    addAndMakeVisible(titleLabel_);

    closeButton_.setButtonText("X");
    closeButton_.setColour(juce::TextButton::buttonColourId, SynthColors::danger());
    closeButton_.setColour(juce::TextButton::textColourOffId, SynthColors::text());
    closeButton_.onClick = [this]() { onClose_(); };
    addAndMakeVisible(closeButton_);

    selLabel_.setText("No zone selected", juce::dontSendNotification);
    selLabel_.setFont(juce::Font(juce::FontOptions(12.0f)));
    selLabel_.setColour(juce::Label::textColourId, SynthColors::textDim());
    addAndMakeVisible(selLabel_);

    // Note sliders
    auto makeNoteSlider = [this](juce::Slider& s, const juce::String& /*name*/) {
        s.setSliderStyle(juce::Slider::LinearHorizontal);
        s.setTextBoxStyle(juce::Slider::TextBoxRight, false, 42, 18);
        s.setRange(0.0, 127.0, 1.0);
        addAndMakeVisible(s);
    };

    rootNoteSlider_.onValueChange = [this]() { applySlidersToZone(); };
    minNoteSlider_.onValueChange = [this]() { applySlidersToZone(); };
    maxNoteSlider_.onValueChange = [this]() { applySlidersToZone(); };
    minVelSlider_.onValueChange = [this]() { applySlidersToZone(); };
    maxVelSlider_.onValueChange = [this]() { applySlidersToZone(); };

    makeNoteSlider(rootNoteSlider_, "Root");
    makeNoteSlider(minNoteSlider_, "Min");
    makeNoteSlider(maxNoteSlider_, "Max");

    minVelSlider_.setRange(0.0, 127.0, 1.0);
    minVelSlider_.setSliderStyle(juce::Slider::LinearHorizontal);
    minVelSlider_.setTextBoxStyle(juce::Slider::TextBoxRight, false, 42, 18);
    addAndMakeVisible(minVelSlider_);

    maxVelSlider_.setRange(0.0, 127.0, 1.0);
    maxVelSlider_.setSliderStyle(juce::Slider::LinearHorizontal);
    maxVelSlider_.setTextBoxStyle(juce::Slider::TextBoxRight, false, 42, 18);
    addAndMakeVisible(maxVelSlider_);

    loopToggle_.setButtonText("Loop");
    loopToggle_.setColour(juce::ToggleButton::textColourId, SynthColors::text());
    loopToggle_.setColour(juce::ToggleButton::tickColourId, SynthColors::hotPink());
    loopToggle_.onClick = [this]() { applySlidersToZone(); };
    addAndMakeVisible(loopToggle_);

    deleteButton_.setButtonText("Delete Zone");
    deleteButton_.setColour(juce::TextButton::buttonColourId, SynthColors::danger());
    deleteButton_.setColour(juce::TextButton::textColourOffId, SynthColors::text());
    deleteButton_.onClick = [this]() {
        bool removed = false;
        processor_.withSamplePlayerLocked([this, &removed](SamplePlayer* player) {
            if (player && selectedZone_ >= 0 && selectedZone_ < player->zoneCount()) {
                player->allSoundOff(); // no voice may keep pointing at the zone
                player->removeZone(selectedZone_);
                removed = true;
            }
        });
        if (removed) {
            processor_.markZonesEdited();
            selectedZone_ = -1;
            updateSlidersFromZone();
            repaint();
        }
    };
    addAndMakeVisible(deleteButton_);
}

float ZoneEditor::noteToX(int note, float width) const
{
    return (static_cast<float>(note - kKeyStart) / static_cast<float>(kNumKeys)) * width;
}

int ZoneEditor::xToNote(float x, float width) const
{
    int note = static_cast<int>((x / width) * kNumKeys) + kKeyStart;
    return std::clamp(note, 0, 127);
}

void ZoneEditor::updateSlidersFromZone()
{
    auto* engine = processor_.getSynth().getEngine();
    auto* player = engine ? engine->getSamplePlayer() : nullptr;
    if (!player || selectedZone_ < 0 || selectedZone_ >= player->zoneCount()) {
        selLabel_.setText("No zone selected", juce::dontSendNotification);
        rootNoteSlider_.setEnabled(false);
        minNoteSlider_.setEnabled(false);
        maxNoteSlider_.setEnabled(false);
        minVelSlider_.setEnabled(false);
        maxVelSlider_.setEnabled(false);
        loopToggle_.setEnabled(false);
        deleteButton_.setEnabled(false);
        return;
    }

    const auto& zones = player->getZones();
    const auto& zone = zones[selectedZone_];
    rootNoteSlider_.setValue(zone->rootNote, juce::dontSendNotification);
    minNoteSlider_.setValue(zone->minNote, juce::dontSendNotification);
    maxNoteSlider_.setValue(zone->maxNote, juce::dontSendNotification);
    minVelSlider_.setValue(zone->minVelocity * 127.0f, juce::dontSendNotification);
    maxVelSlider_.setValue(zone->maxVelocity * 127.0f, juce::dontSendNotification);
    loopToggle_.setToggleState(zone->loopEnabled, juce::dontSendNotification);

    juce::String name = juce::MidiMessage::getMidiNoteName(zone->rootNote, true, true, 3);
    selLabel_.setText("Zone " + juce::String(selectedZone_) + " — Root " + name,
                      juce::dontSendNotification);
    selLabel_.setColour(juce::Label::textColourId, SynthColors::text());

    rootNoteSlider_.setEnabled(true);
    minNoteSlider_.setEnabled(true);
    maxNoteSlider_.setEnabled(true);
    minVelSlider_.setEnabled(true);
    maxVelSlider_.setEnabled(true);
    loopToggle_.setEnabled(true);
    deleteButton_.setEnabled(true);
}

void ZoneEditor::applySlidersToZone()
{
    processor_.withSamplePlayerLocked([this](SamplePlayer* player) {
        if (!player || selectedZone_ < 0 || selectedZone_ >= player->zoneCount()) return;

        auto& zone = player->getZones()[static_cast<size_t>(selectedZone_)];
        zone->rootNote = static_cast<int>(rootNoteSlider_.getValue());
        zone->minNote = static_cast<int>(minNoteSlider_.getValue());
        zone->maxNote = static_cast<int>(maxNoteSlider_.getValue());
        zone->minVelocity = static_cast<float>(minVelSlider_.getValue()) / 127.0f;
        zone->maxVelocity = static_cast<float>(maxVelSlider_.getValue()) / 127.0f;
        zone->loopEnabled = loopToggle_.getToggleState();
        processor_.markZonesEdited();
    });
    repaint();
}

void ZoneEditor::paint(juce::Graphics& g)
{
    auto b = getLocalBounds().toFloat();
    g.setColour(SynthColors::surface().withAlpha(0.95f));
    g.fillRoundedRectangle(b, 12.0f);

    g.setColour(SynthColors::card());
    g.drawRoundedRectangle(b, 12.0f, 2.0f);

    // Slider names
    g.setColour(SynthColors::textDim());
    g.setFont(juce::Font(juce::FontOptions(11.0f)));
    auto nameRow = [&g](const juce::Slider& slider, const char* name) {
        g.drawText(name, slider.getX() - 54, slider.getY(), 52, slider.getHeight(), juce::Justification::centredLeft);
    };
    nameRow(rootNoteSlider_, "Root");
    nameRow(minNoteSlider_, "Lowest");
    nameRow(maxNoteSlider_, "Highest");
    nameRow(minVelSlider_, "Vel. min");
    nameRow(maxVelSlider_, "Vel. max");

    // Keyboard map area (below title bar)
    float mapTop = 44.0f;
    float mapH = 120.0f;
    float mapW = static_cast<float>(getWidth()) - 24.0f;
    float mapX = 12.0f;

    // Background
    g.setColour(SynthColors::card());
    g.fillRoundedRectangle(mapX, mapTop, mapW, mapH, 6.0f);

    // Draw piano keys
    for (int n = kKeyStart; n < kKeyEnd; ++n)
    {
        float x = mapX + noteToX(n, mapW);
        float w = noteToX(n + 1, mapW) - noteToX(n, mapW);
        int noteInOctave = n % 12;
        bool isBlack = (noteInOctave == 1 || noteInOctave == 3 || noteInOctave == 6
                        || noteInOctave == 8 || noteInOctave == 10);

        g.setColour(isBlack ? juce::Colour(0xFF1A1A2E) : juce::Colour(0xFF2D2D44));
        g.fillRect(x, mapTop + mapH - 20.0f, w, 20.0f);

        // Note name for C notes
        if (noteInOctave == 0) {
            g.setColour(SynthColors::textDim());
            g.setFont(juce::Font(juce::FontOptions(8.0f)));
            int octave = n / 12 - 2; // middle C is C3 here, as in the zone names
            g.drawText("C" + juce::String(octave), static_cast<int>(x), static_cast<int>(mapTop + mapH - 18), static_cast<int>(w), 16, juce::Justification::centred);
        }
    }

    // Draw zone bars
    auto* engine = processor_.getSynth().getEngine();
    auto* player = engine ? engine->getSamplePlayer() : nullptr;
    if (player) {
        const auto& zones = player->getZones();
        float zoneBarTop = mapTop + 8.0f;
        float zoneBarH = 60.0f;

        for (int i = 0; i < static_cast<int>(zones.size()); ++i) {
            const auto& z = zones[i];
            float x1 = mapX + noteToX(std::max(z->minNote, kKeyStart), mapW);
            float x2 = mapX + noteToX(std::min(z->maxNote + 1, kKeyEnd), mapW);
            float w = x2 - x1;
            if (w < 1.0f) w = 1.0f;

            juce::Colour color = zoneColors[i % 8];
            float alpha = (i == selectedZone_) ? 0.9f : 0.5f;

            g.setColour(color.withAlpha(alpha));
            g.fillRoundedRectangle(x1, zoneBarTop, w, zoneBarH, 4.0f);

            // Root note marker
            float rootX = mapX + noteToX(z->rootNote, mapW);
            g.setColour(SynthColors::text());
            g.drawVerticalLine(static_cast<int>(rootX), zoneBarTop, zoneBarTop + zoneBarH);

            // Zone label
            if (w > 30.0f) {
                g.setColour(SynthColors::text());
                g.setFont(juce::Font(juce::FontOptions(9.0f)));
                juce::String name = juce::MidiMessage::getMidiNoteName(z->rootNote, true, true, 3);
                g.drawText("#" + juce::String(i) + " " + name,
                           static_cast<int>(x1 + 4), static_cast<int>(zoneBarTop + 2),
                           static_cast<int>(w - 8), 14, juce::Justification::left);
            }

            // Selection outline
            if (i == selectedZone_) {
                g.setColour(color);
                g.drawRoundedRectangle(x1, zoneBarTop, w, zoneBarH, 4.0f, 2.0f);
            }
        }
    }
}

void ZoneEditor::resized()
{
    int w = getWidth();
    titleLabel_.setBounds(12, 10, 160, 28);
    closeButton_.setBounds(w - 44, 10, 30, 28);

    // Edit controls below the keyboard map (map is at y=44..164)
    int y = 174;
    int colW = (w - 24) / 2;

    selLabel_.setBounds(12, y, w - 24, 18);
    y += 22;

    // Left column: note sliders
    auto addSliderRow = [&](juce::Slider& s, int yy, const char* /*label*/) {
        // Label drawn in paint, slider occupies full row
        s.setBounds(66, yy, colW - 78, 22);
    };

    addSliderRow(rootNoteSlider_, y, "Root");   y += 26;
    addSliderRow(minNoteSlider_, y, "Min Note"); y += 26;
    addSliderRow(maxNoteSlider_, y, "Max Note"); y += 26;

    // Right column: velocity + loop + delete
    int rx = colW + 16;
    minVelSlider_.setBounds(rx + 56, 196, colW - 68, 22);
    maxVelSlider_.setBounds(rx + 56, 222, colW - 68, 22);
    loopToggle_.setBounds(rx, 248, 80, 22);
    deleteButton_.setBounds(rx + 90, 248, 100, 22);
}

void ZoneEditor::mouseDown(const juce::MouseEvent& e)
{
    // Check if click is in the zone map area
    float mapTop = 44.0f;
    float mapH = 120.0f;
    float mapW = static_cast<float>(getWidth()) - 24.0f;
    float mapX = 12.0f;

    if (e.y < mapTop || e.y > mapTop + mapH + 68.0f) return;

    auto* engine = processor_.getSynth().getEngine();
    auto* player = engine ? engine->getSamplePlayer() : nullptr;
    if (!player) return;

    const auto& zones = player->getZones();
    int clickNote = xToNote(static_cast<float>(e.x) - mapX, mapW);

    // Find the zone that contains this note
    for (int i = 0; i < static_cast<int>(zones.size()); ++i) {
        if (clickNote >= zones[i]->minNote && clickNote <= zones[i]->maxNote) {
            selectedZone_ = i;
            updateSlidersFromZone();
            repaint();
            return;
        }
    }

    // Clicked empty area — deselect
    selectedZone_ = -1;
    updateSlidersFromZone();
    repaint();
}

// ── Zone Editor (stub) ─────────────────────────────────────────────────────

void SamplePanel::showZoneEditor()
{
    auto* editor = new ZoneEditor(processor_, [this]() { hideZoneEditor(); });
    zoneEditor_.reset(editor);
    // It needs more height than this panel has: float it over the window.
    auto* host = getParentComponent() != nullptr ? getParentComponent() : this;
    host->addAndMakeVisible(zoneEditor_.get());
    zoneEditor_->setBounds(host->getLocalBounds().withSizeKeepingCentre(juce::jmin(900, host->getWidth()),
                                                                       juce::jmin(290, host->getHeight())));
}

void SamplePanel::hideZoneEditor()
{
    zoneEditor_.reset();
    rebuildZoneList();
}

// ── Performance Panel ───────────────────────────────────────────────────────

RhythmPanel::RhythmPanel(OpenSynthProcessor& processor)
    : processor_(processor)
{
    const auto button = [this](juce::TextButton& b, const char* text, const char* tip, std::function<void()> action) {
        b.setButtonText(text);
        b.setTooltip(tip);
        b.setColour(juce::TextButton::buttonColourId, SynthColors::surface());
        b.setColour(juce::TextButton::textColourOffId, SynthColors::text());
        b.setColour(juce::TextButton::buttonOnColourId, SynthColors::hotPink());
        b.onClick = std::move(action);
        addAndMakeVisible(b);
    };
    button(playButton_, "Play", "Start or stop the rhythm. It follows the host while the host plays.", [this] { togglePlay(); });
    button(variationButton_, "A", "Variation A or B, from the next bar", [this] { toggleVariation(); });
    button(fillButton_, "Fill", "Play a fill up to the next bar", [this] { processor_.getRhythmMachine().requestFill(); });

    const auto box = [this](juce::ComboBox& b, const char* title, const char* id) {
        b.setTitle(title);
        b.onChange = [this, &b, id] {
            if (b.getSelectedId() == 0) return;
            set(id, static_cast<float>(b.getSelectedId() - 1));
            // Chosen while stopped, a rhythm brings the tempo it was made for.
            if (&b == &patternBox_ && !processor_.getRhythmMachine().isRunning())
                set("rhythmTempo", getRhythms()[static_cast<size_t>(b.getSelectedId() - 1)].tempo);
        };
        addAndMakeVisible(b);
    };
    juce::String category;
    const auto& rhythms = getRhythms();
    for (int i = 0; i < static_cast<int>(rhythms.size()); ++i)
    {
        const auto& r = rhythms[static_cast<size_t>(i)];
        if (category != r.category)
        {
            category = r.category;
            patternBox_.addSectionHeading(category);
        }
        patternBox_.addItem(r.name, i + 1);
    }
    box(patternBox_, "Rhythm pattern", "rhythmPattern");
    for (int i = 0; i < kNumDrumKits; ++i)
        kitBox_.addItem(juce::String(getDrumKitName(i)) + " kit", i + 1);
    box(kitBox_, "Drum kit", "rhythmKit");
    for (int bars : {0, 2, 4, 8, 16})
        fillEveryBox_.addItem(bars == 0 ? juce::String("Off") : juce::String(bars) + " bars", bars + 1);
    box(fillEveryBox_, "Fill every", "rhythmFillEvery");

    const auto label = [this](juce::Label& l, const char* text) {
        l.setText(text, juce::dontSendNotification);
        l.setColour(juce::Label::textColourId, SynthColors::textDim());
        l.setFont(juce::Font(juce::FontOptions(11.0f)));
        l.setBorderSize(juce::BorderSize<int>(0));
        addAndMakeVisible(l);
    };
    const auto slider = [this](juce::Slider& s, const char* id, const char* title, int decimals) {
        s.setSliderStyle(juce::Slider::LinearHorizontal);
        s.setTextBoxStyle(juce::Slider::TextBoxLeft, false, 40, 18);
        s.setTitle(title);
        addAndMakeVisible(s);
        auto attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(processor_.getParameters(), id, s);
        s.textFromValueFunction = [decimals](double v) { return juce::String(v, decimals); };
        s.updateText();
        return attachment;
    };
    label(fillEveryLabel_, "Fill every");
    label(tempoLabel_, "Tempo");
    tempoAttach_ = slider(tempoSlider_, "rhythmTempo", "Rhythm tempo", 0);
    label(levelLabel_, "Level");
    levelAttach_ = slider(levelSlider_, "rhythmLevel", "Rhythm level", 2);

    timerCallback();
    startTimerHz(20);
}

int RhythmPanel::value(const char* id) const
{
    return juce::roundToInt(processor_.getParameters().getRawParameterValue(id)->load());
}

void RhythmPanel::togglePlay()
{
    // On but silent means it waits for the host: start it on its own.
    if (value("rhythmOn") != 0 && !processor_.getRhythmMachine().isRunning())
        processor_.getRhythmMachine().startNow();
    else
        set("rhythmOn", value("rhythmOn") != 0 ? 0.0f : 1.0f);
    timerCallback();
}

void RhythmPanel::toggleVariation()
{
    set("rhythmVariation", value("rhythmVariation") != 0 ? 0.0f : 1.0f);
    timerCallback();
}

void RhythmPanel::set(const char* id, float plainValue)
{
    if (auto* p = processor_.getParameters().getParameter(id))
    {
        p->beginChangeGesture();
        p->setValueNotifyingHost(p->convertTo0to1(plainValue));
        p->endChangeGesture();
    }
}

void RhythmPanel::timerCallback()
{
    const auto show = [](juce::ComboBox& b, int id) {
        if (b.getSelectedId() != id && !b.isPopupActive()) b.setSelectedId(id, juce::dontSendNotification);
    };
    show(patternBox_, std::min(value("rhythmPattern"), static_cast<int>(getRhythms().size()) - 1) + 1);
    show(kitBox_, std::min(value("rhythmKit"), kNumDrumKits - 1) + 1);
    // A project or the host can ask for a number that is not in the menu.
    const int fillEvery = value("rhythmFillEvery");
    if (fillEveryBox_.indexOfItemId(fillEvery + 1) >= 0)
        show(fillEveryBox_, fillEvery + 1);
    else if (!fillEveryBox_.isPopupActive())
        fillEveryBox_.setText(fillEvery == 1 ? juce::String("1 bar") : juce::String(fillEvery) + " bars", juce::dontSendNotification);

    auto& machine = processor_.getRhythmMachine();
    const bool on = value("rhythmOn") != 0;
    playButton_.setToggleState(on, juce::dontSendNotification);
    playButton_.setButtonText(machine.isRunning() ? "Stop" : on ? "Waiting" : "Play");
    variationButton_.setButtonText(value("rhythmVariation") != 0 ? "B" : "A");
    fillButton_.setToggleState(machine.isFilling(), juce::dontSendNotification);
    if (const int beat = machine.isRunning() ? machine.currentBeat() : -1; beat != shownBeat_)
    {
        shownBeat_ = beat;
        repaint(0, 0, getWidth(), 32);
    }
}

void RhythmPanel::paint(juce::Graphics& g)
{
    g.setColour(SynthColors::card());
    g.fillRoundedRectangle(getLocalBounds().toFloat(), 8.0f);
    g.setColour(SynthColors::neonYellow());
    g.setFont(juce::Font(juce::FontOptions(14.0f, juce::Font::bold)));
    g.drawText("RHYTHM", 12, 8, 120, 20, juce::Justification::left);

    const auto& rhythms = getRhythms();
    const int beats = rhythms[std::min(static_cast<size_t>(value("rhythmPattern")), rhythms.size() - 1)].beats;
    for (int i = 0; i < beats; ++i)
    {
        g.setColour(i == shownBeat_ ? SynthColors::neonYellow() : SynthColors::gridLine());
        g.fillEllipse(static_cast<float>(getWidth() - 12 - (beats - i) * 14), 14.0f, 8.0f, 8.0f);
    }
    g.setColour(SynthColors::gridLine());
    g.drawHorizontalLine(32, 8.0f, static_cast<float>(getWidth() - 8));
}

void RhythmPanel::resized()
{
    auto b = getLocalBounds().reduced(12, 0).withTrimmedTop(38).withTrimmedBottom(8);
    const int height = b.getHeight() / 4;
    const auto row = [&b, height] { return b.removeFromTop(height).reduced(0, 3); };

    auto r = row();
    playButton_.setBounds(r.removeFromLeft(84));
    r.removeFromLeft(6);
    variationButton_.setBounds(r.removeFromLeft(40));
    r.removeFromLeft(6);
    fillButton_.setBounds(r.removeFromLeft(52));
    r.removeFromLeft(8);
    fillEveryLabel_.setBounds(r.removeFromLeft(50));
    fillEveryBox_.setBounds(r);

    r = row();
    patternBox_.setBounds(r.removeFromLeft((r.getWidth() - 6) / 2 + 14));
    r.removeFromLeft(6);
    kitBox_.setBounds(r);

    r = row();
    tempoLabel_.setBounds(r.removeFromLeft(40));
    tempoSlider_.setBounds(r);
    r = row();
    levelLabel_.setBounds(r.removeFromLeft(40));
    levelSlider_.setBounds(r);
}

PerformancePanel::PerformancePanel(juce::AudioProcessorValueTreeState& apvts)
    : apvts_(apvts)
{
    const auto label = [this](juce::Label& l, const char* text) {
        l.setText(text, juce::dontSendNotification);
        l.setColour(juce::Label::textColourId, SynthColors::textDim());
        l.setFont(juce::Font(juce::FontOptions(11.0f)));
        l.setBorderSize(juce::BorderSize<int>(0));
        addAndMakeVisible(l);
    };
    const auto slider = [this](juce::Slider& s, const char* id, const char* title, int boxWidth) {
        s.setSliderStyle(juce::Slider::LinearHorizontal);
        s.setTextBoxStyle(juce::Slider::TextBoxLeft, false, boxWidth, 18);
        s.setTitle(title);
        addAndMakeVisible(s);
        return std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts_, id, s);
    };
    const auto toggle = [this](juce::ToggleButton& b, const char* id, const char* text) {
        b.setButtonText(text);
        b.setColour(juce::ToggleButton::tickColourId, SynthColors::hotPink());
        addAndMakeVisible(b);
        return std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(apvts_, id, b);
    };
    const auto button = [this](juce::TextButton& b, const char* text, const char* tip, std::function<void()>& action) {
        b.setButtonText(text);
        b.setTooltip(tip);
        b.setColour(juce::TextButton::buttonColourId, SynthColors::surface());
        b.setColour(juce::TextButton::textColourOffId, SynthColors::text());
        b.onClick = [&action] { if (action) action(); };
        addAndMakeVisible(b);
    };

    splitEnableAttach_ = toggle(splitButton_, "perfSplitEnabled", "Split");
    layerAttach_ = toggle(layerButton_, "perfLayerEnabled", "Dual");
    label(splitLabel_, "at");
    splitAttach_ = slider(splitSlider_, "perfSplitPoint", "Split point", 34);
    splitSlider_.textFromValueFunction = [](double v) { return juce::MidiMessage::getMidiNoteName((int)v, true, true, 4); };
    splitSlider_.updateText();

    label(secondLabel_, "Sound 2");
    button(secondButton_, "Choose...", "Choose the second sound for Split and Dual", onChooseSecondSound);
    button(swapButton_, "Swap", "Swap the two sounds. The panels edit sound 1.", onSwapSounds);
    button(clearButton_, "X", "Remove the second sound", onClearSecondSound);

    label(level1Label_, "Level 1");
    level1Attach_ = slider(level1Slider_, "perfUpperLevel", "Sound 1 level", 34);
    label(level2Label_, "2");
    level2Attach_ = slider(level2Slider_, "perfLowerLevel", "Sound 2 level", 34);

    label(transposeLabel_, "Transpose");
    transposeAttach_ = slider(transposeSlider_, "perfTranspose", "Transpose", 28);
    label(octaveLabel_, "Oct 2");
    octaveAttach_ = slider(octaveSlider_, "perfLowerOctave", "Sound 2 octave", 24);

    splitSlider_.onValueChange = [this]()
    {
        if (onSplitChanged)
            onSplitChanged(static_cast<int>(splitSlider_.getValue()));
    };
    showSecondSound({});
}

void PerformancePanel::showSecondSound(const juce::String& name)
{
    if (name == secondName_) return;
    secondName_ = name;
    const bool loaded = name.isNotEmpty();
    secondButton_.setButtonText(loaded ? name : juce::String("Choose..."));
    for (auto* c : std::initializer_list<juce::Component*>{&swapButton_, &clearButton_, &level1Slider_, &level2Slider_, &octaveSlider_})
    {
        c->setEnabled(loaded);
        c->setAlpha(loaded ? 1.0f : 0.4f);
    }
}

void PerformancePanel::paint(juce::Graphics& g)
{
    auto b = getLocalBounds().toFloat();
    g.setColour(SynthColors::card());
    g.fillRoundedRectangle(b, 8.0f);

    g.setColour(SynthColors::cyan());
    g.setFont(juce::Font(juce::FontOptions(14.0f, juce::Font::bold)));
    g.drawText("PERFORMANCE", 12, 8, 120, 20, juce::Justification::left);
    g.setColour(SynthColors::gridLine());
    g.drawHorizontalLine(32, 8, getWidth() - 8);
}

void PerformancePanel::resized()
{
    auto b = getLocalBounds().reduced(12, 0).withTrimmedTop(36).withTrimmedBottom(6);
    const int height = b.getHeight() / 4;
    const auto row = [&b, height] { return b.removeFromTop(height).reduced(0, 3); };

    auto r = row();
    splitButton_.setBounds(r.removeFromLeft(56));
    layerButton_.setBounds(r.removeFromRight(56));
    splitLabel_.setBounds(r.removeFromLeft(16));
    splitSlider_.setBounds(r);

    r = row();
    secondLabel_.setBounds(r.removeFromLeft(50));
    clearButton_.setBounds(r.removeFromRight(24));
    r.removeFromRight(4);
    swapButton_.setBounds(r.removeFromRight(44));
    r.removeFromRight(4);
    secondButton_.setBounds(r);

    r = row();
    level1Label_.setBounds(r.removeFromLeft(50));
    level1Slider_.setBounds(r.removeFromLeft((r.getWidth() - 14) / 2));
    level2Label_.setBounds(r.removeFromLeft(14).withTrimmedLeft(4));
    level2Slider_.setBounds(r);

    r = row();
    transposeLabel_.setBounds(r.removeFromLeft(56));
    octaveSlider_.setBounds(r.removeFromRight(76));
    octaveLabel_.setBounds(r.removeFromRight(36).withTrimmedLeft(4));
    transposeSlider_.setBounds(r);
}

// Plain keys belong to the notes; other shortcuts use Shift, because hosts keep
// Ctrl for themselves (Ctrl+S must still save the project).
const std::vector<OpenSynthEditor::Shortcut>& OpenSynthEditor::shortcuts()
{
#if JUCE_MAC
#define OPENSYNTH_COMMAND "Cmd"
#else
#define OPENSYNTH_COMMAND "Ctrl"
#endif
    using E = OpenSynthEditor;
    using With = Shortcut::With;
    using Key = juce::KeyPress;
    static const std::vector<Shortcut> table = [] {
        std::vector<Shortcut> t{
            {'[', With::Nothing, true, "Playing", "[  ]", "Octave down, up", [](E& e) { e.shiftOctave(-1); }},
            {']', With::Nothing, true, "Playing", "", "", [](E& e) { e.shiftOctave(1); }},
            {'-', With::Nothing, true, "Playing", "-  =", "Play softer, harder", [](E& e) { e.changeVelocity(-0.1f); }},
            {'=', With::Nothing, true, "Playing", "", "", [](E& e) { e.changeVelocity(0.1f); }},
            {'a', With::Nothing, false, "Playing", "A", "Arpeggiator", [](E& e) { e.toggleParameter("arpEnabled", "Arpeggiator"); }},
            {Key::escapeKey, With::Nothing, false, "Playing", "Esc", "Stop all notes, or close a page",
             [](E& e) { if (!e.closeOverlays()) e.panic(); }},

            {Key::spaceKey, With::Shift, false, "Rhythm and recording", "Space", "Start or stop the rhythm (in a DAW: Shift + Space)",
             [](E& e) { e.rhythmPanel_.togglePlay(); }},
            {'f', With::Nothing, false, "Rhythm and recording", "F", "Fill", [](E& e) { e.processor_.getRhythmMachine().requestFill(); }},
            {'v', With::Shift, false, "Rhythm and recording", "Shift + V", "Variation A or B", [](E& e) { e.rhythmPanel_.toggleVariation(); }},
            {'r', With::Shift, false, "Rhythm and recording", "Shift + R", "Start or stop recording", [](E& e) { e.toggleRecording(); }},

            {Key::upKey, With::Nothing, true, "Sounds", "Up  Down", "Previous, next preset", [](E& e) { e.stepPreset(-1); }},
            {Key::downKey, With::Nothing, true, "Sounds", "", "", [](E& e) { e.stepPreset(1); }},
            {Key::F1Key, With::Nothing, false, "Sounds", "F1 to F8", "Favorites 1 to 8", [](E& e) { e.loadFavoritePreset(0); }},
            {'p', With::Shift, false, "Sounds", "Shift + P", "Preset browser", [](E& e) { e.showPresetBrowser(); }},
            {'w', With::Shift, false, "Sounds", "Shift + W", "Save as a user preset", [](E& e) { e.saveCurrentPreset(); }},
            {'l', With::Shift, false, "Sounds", "Shift + L", "Setlist", [](E& e) { e.showSetlistMode(); }},

            {'s', With::Shift, false, "Two sounds", "Shift + S", "Split", [](E& e) { e.toggleParameter("perfSplitEnabled", "Split"); }},
            {'d', With::Shift, false, "Two sounds", "Shift + D", "Dual", [](E& e) { e.toggleParameter("perfLayerEnabled", "Dual"); }},
            {'c', With::Shift, false, "Two sounds", "Shift + C", "Choose Sound 2", [](E& e) { e.showPresetBrowser(true); }},
            {'x', With::Shift, false, "Two sounds", "Shift + X", "Swap the two sounds", [](E& e) { e.swapSounds(); }},

            {'m', With::Shift, false, "General", "Shift + M", "Mute", [](E& e) { e.toggleMute(); }},
            {'z', With::Command, true, "General", OPENSYNTH_COMMAND " + Z", "Undo", [](E& e) { e.undoButton_.onClick(); }},
            {'z', With::CommandShift, true, "General", OPENSYNTH_COMMAND " + Shift + Z", "Redo", [](E& e) { e.redoButton_.onClick(); }},
            {'y', With::Command, true, "General", "", "", [](E& e) { e.redoButton_.onClick(); }},
            {'?', With::Shift, false, "General", "?", "This page",
             [](E& e) { if (!e.shortcutsOverlay_.isVisible()) e.shortcutsButton_.onClick(); else e.closeOverlays(); }},
        };
        for (int i = 1; i < 8; ++i)
            t.push_back({Key::F1Key + i, With::Nothing, false, "Sounds", "", "", [i](E& e) { e.loadFavoritePreset(i); }});
        return t;
    }();
    return table;
#undef OPENSYNTH_COMMAND
}

bool OpenSynthEditor::keyPressed(const juce::KeyPress& key)
{
    const auto mods = key.getModifiers();
    const bool command = mods.isCommandDown();
    if (mods.isAltDown() || (mods.isCtrlDown() && !command)) return false;

    // With Ctrl the text is a control character. Without it the text is right
    // on every layout, and lower case makes Caps Lock harmless.
    const bool isText = !command && key.getTextCharacter() > ' ';
    int code = isText ? static_cast<int>(key.getTextCharacter()) : key.getKeyCode();
    if (code < 256) code = static_cast<int>(juce::CharacterFunctions::toLowerCase(static_cast<juce::juce_wchar>(code)));

    bool shift = mods.isShiftDown();
    if (code == '?') shift = true; // some layouts have it without Shift
    // Space alone belongs to the transport in a host.
    if (code == juce::KeyPress::spaceKey && !command)
    {
        const auto wrapper = processor_.wrapperType;
        if (!shift && wrapper != juce::AudioProcessor::wrapperType_Standalone && wrapper != juce::AudioProcessor::wrapperType_Undefined)
            return false;
        shift = true;
    }

    const auto with = command ? (shift ? Shortcut::With::CommandShift : Shortcut::With::Command)
                              : (shift ? Shortcut::With::Shift : Shortcut::With::Nothing);
    for (const auto& shortcut : shortcuts())
    {
        if (shortcut.key != code || shortcut.with != with) continue;
        if (shortcut.repeats || heldKeys_.emplace(code, -1).second)
            shortcut.action(*this);
        return true;
    }

    if (with != Shortcut::With::Nothing || !isText) return false;
    const int key0 = keyToNote(code);
    if (key0 < 0) return false;
    if (heldKeys_.count(code) == 0)
    {
        const int note = key0 + 12 * keyOctave_;
        heldKeys_[code] = note;
        processor_.injectMidiMessage(juce::MidiMessage::noteOn(1, note, keyVelocity_));
        keyboard_.setKeyPressed(note);
    }
    return true;
}

bool OpenSynthEditor::keyStateChanged(bool)
{
    releaseKeys(false);
    return false; // allow other handlers
}

// Ends the notes of the keys that went up, or of all keys.
void OpenSynthEditor::releaseKeys(bool all)
{
    for (auto it = heldKeys_.begin(); it != heldKeys_.end();)
    {
        if (!all && juce::KeyPress::isKeyCurrentlyDown(it->first)) { ++it; continue; }
        const int note = it->second;
        it = heldKeys_.erase(it);
        // Q and the comma play the same note: it lasts until both are up.
        const bool stillHeld = std::any_of(heldKeys_.begin(), heldKeys_.end(), [note](const auto& k) { return k.second == note; });
        if (note < 0 || stillHeld) continue;
        processor_.injectMidiMessage(juce::MidiMessage::noteOff(1, note, 0.0f));
        keyboard_.setKeyReleased(note);
    }
}

void OpenSynthEditor::mouseDown(const juce::MouseEvent& e)
{
    // A click anywhere on the panels brings the keyboard to the window.
    if (presetBrowser_.isVisible() || dynamic_cast<juce::TextEditor*>(e.originalComponent) != nullptr) return;
    if (!content_.hasKeyboardFocus(false)) content_.grabKeyboardFocus();
}

void OpenSynthEditor::panic()
{
    releaseKeys(true);
    for (int channel = 1; channel <= 16; ++channel)
    {
        processor_.injectMidiMessage(juce::MidiMessage::allNotesOff(channel));
        processor_.injectMidiMessage(juce::MidiMessage::allSoundOff(channel));
    }
    for (int note = 0; note < 128; ++note) keyboard_.setKeyReleased(note);
    showUndoFeedback("All notes off");
}

void OpenSynthEditor::toggleParameter(const char* id, const juce::String& name)
{
    auto* param = processor_.getParameters().getParameter(id);
    if (param == nullptr) return;
    const bool on = param->getValue() < 0.5f;
    param->beginChangeGesture();
    param->setValueNotifyingHost(on ? 1.0f : 0.0f);
    param->endChangeGesture();
    showUndoFeedback(name + (on ? " on" : " off"));
}

void OpenSynthEditor::toggleMute()
{
    auto* param = processor_.getParameters().getParameter("masterVolume");
    if (param == nullptr) return;
    const float now = param->getValue();
    const bool mute = now > 0.0f;
    if (mute) volumeBeforeMute_ = now;
    param->beginChangeGesture();
    param->setValueNotifyingHost(mute ? 0.0f : volumeBeforeMute_ > 0.0f ? volumeBeforeMute_ : param->getDefaultValue());
    param->endChangeGesture();
    showUndoFeedback(mute ? "Muted" : "Sound on");
}

void OpenSynthEditor::stepPreset(int by)
{
    if (kNumFullPresets <= 0) return;
    int index = currentPresetIndex_;
    // Past the ones that would sound like one before them.
    do index = (index + by + kNumFullPresets) % kNumFullPresets;
    while (firstPresetLike(index) != index && index != currentPresetIndex_);
    loadPresetByIndex(index);
}

void OpenSynthEditor::shiftOctave(int by)
{
    keyOctave_ = juce::jlimit(-3, 3, keyOctave_ + by);
    showUndoFeedback("Z plays " + juce::MidiMessage::getMidiNoteName(keyToNote('z') + 12 * keyOctave_, true, true, 4));
}

void OpenSynthEditor::changeVelocity(float by)
{
    keyVelocity_ = juce::jlimit(0.1f, 1.0f, keyVelocity_ + by);
    showUndoFeedback("Velocity " + juce::String(juce::roundToInt(keyVelocity_ * 100.0f)) + "%");
}

void OpenSynthEditor::swapSounds()
{
    if (!processor_.hasSecondSound())
    {
        showUndoFeedback("Choose Sound 2 first");
        return;
    }
    processor_.swapSounds();
    showCurrentPatch();
}

bool OpenSynthEditor::closeOverlays()
{
    bool wasOpen = false;
    for (juce::Component* page : std::initializer_list<juce::Component*>{&shortcutsOverlay_, &setlistOverlay_, &presetBrowser_})
    {
        wasOpen = wasOpen || page->isVisible();
        page->setVisible(false);
    }
    return wasOpen;
}

// Two rows of piano keys: Z to / from C3, and Q to P from C4.
int OpenSynthEditor::keyToNote(int key)
{
    static const juce::String lower("zsxdcvgbhnjm,l.;/"), upper("q2w3er5t6y7ui9o0p");
    if (key <= 0 || key > 127) return -1;
    if (const int i = lower.indexOfChar(static_cast<juce::juce_wchar>(key)); i >= 0) return 48 + i;
    if (const int i = upper.indexOfChar(static_cast<juce::juce_wchar>(key)); i >= 0) return 60 + i;
    return -1;
}

// ── ShortcutsOverlay ────────────────────────────────────────────────────────

ShortcutsOverlay::ShortcutsOverlay(std::vector<Row> rows, std::function<int(int)> keyToNote)
    : rows_(std::move(rows))
{
    setOpaque(true);
    // the lower row first, so that a key of both rows reads ", Q"
    for (const char* row : {"zsxdcvgbhnjm,l.;/", "q2w3er5t6y7ui9o0p"})
        for (; *row != 0; ++row)
            if (const int note = keyToNote(*row); note >= 0)
            {
                auto& text = noteKeys_[note];
                text << (text.isEmpty() ? "" : "\n") << juce::String::charToString(static_cast<juce::juce_wchar>(*row)).toUpperCase();
            }

    titleLabel_.setText("KEYBOARD", juce::dontSendNotification);
    titleLabel_.setFont(juce::Font(juce::FontOptions(20.0f, juce::Font::bold)));
    titleLabel_.setColour(juce::Label::textColourId, SynthColors::cyan());
    addAndMakeVisible(titleLabel_);
    closeButton_.setButtonText("X");
    closeButton_.setTitle("Close");
    closeButton_.setColour(juce::TextButton::buttonColourId, SynthColors::danger());
    closeButton_.onClick = [this] { setVisible(false); };
    addAndMakeVisible(closeButton_);
}

void ShortcutsOverlay::resized()
{
    titleLabel_.setBounds(getLocalBounds().reduced(40, 20).removeFromTop(30).withTrimmedRight(40));
    closeButton_.setBounds(getWidth() - 50, 20, 30, 30);
}

void ShortcutsOverlay::paintPiano(juce::Graphics& g, juce::Rectangle<float> area) const
{
    const auto isBlack = [](int note) { return juce::MidiMessage::isMidiNoteBlack(note); };
    int whites = 0;
    for (const auto& [note, text] : noteKeys_) whites += isBlack(note) ? 0 : 1;
    if (whites == 0) return;
    const float width = area.getWidth() / static_cast<float>(whites);
    g.setFont(juce::Font(juce::FontOptions(17.0f, juce::Font::bold)));
    for (const bool black : {false, true})
    {
        float x = area.getX();
        for (const auto& [note, text] : noteKeys_)
        {
            const auto key = isBlack(note) ? juce::Rectangle<float>(x - width * 0.31f, area.getY(), width * 0.62f, area.getHeight() * 0.6f)
                                           : juce::Rectangle<float>(x, area.getY(), width, area.getHeight());
            if (!isBlack(note)) x += width;
            if (isBlack(note) != black) continue;
            g.setColour(black ? juce::Colour(0xFF1a1a1a) : juce::Colours::white);
            g.fillRect(key);
            g.setColour(SynthColors::surface());
            g.drawRect(key, 1.0f);
            g.setColour(black ? SynthColors::neonYellow() : juce::Colour(0xFF1a1a1a));
            g.drawFittedText(text, key.reduced(2.0f, 8.0f).removeFromBottom(46.0f).toNearestInt(), juce::Justification::centredBottom, 2);
            if (!black && note % 12 == 0)
            {
                g.setColour(SynthColors::hotPink());
                g.drawText(juce::MidiMessage::getMidiNoteName(note, true, true, 4), key.withTrimmedTop(area.getHeight() * 0.62f).withHeight(18.0f), juce::Justification::centred);
            }
        }
    }
}

void ShortcutsOverlay::paint(juce::Graphics& g)
{
    g.fillAll(SynthColors::background());
    auto area = getLocalBounds().reduced(40, 20).toFloat();
    area.removeFromTop(48.0f);
    paintPiano(g, area.removeFromTop(210.0f));
    area.removeFromTop(28.0f);

    // Sections flow into three columns.
    const float gap = 36.0f, columnWidth = (area.getWidth() - 2.0f * gap) / 3.0f, rowHeight = 30.0f;
    juce::String section;
    float x = area.getX(), y = area.getY();
    for (size_t i = 0; i < rows_.size(); ++i)
    {
        const auto& row = rows_[i];
        if (row.section != section)
        {
            section = row.section;
            const auto count = std::count_if(rows_.begin(), rows_.end(), [&](const Row& r) { return r.section == section; });
            if (y > area.getY())
            {
                y += 18.0f;
                if (y + rowHeight * static_cast<float>(count + 1) > area.getBottom())
                {
                    x += columnWidth + gap;
                    y = area.getY();
                }
            }
            g.setColour(SynthColors::hotPink());
            g.setFont(juce::Font(juce::FontOptions(16.0f, juce::Font::bold)));
            g.drawText(section, juce::Rectangle<float>(x, y, columnWidth, rowHeight), juce::Justification::centredLeft);
            y += rowHeight;
        }
        auto line = juce::Rectangle<float>(x, y, columnWidth, rowHeight);
        g.setFont(juce::Font(juce::FontOptions(14.0f, juce::Font::bold)));
        g.setColour(SynthColors::neonYellow());
        g.drawText(row.keys, line.removeFromLeft(118.0f), juce::Justification::centredLeft);
        g.setFont(juce::Font(juce::FontOptions(14.0f)));
        g.setColour(SynthColors::text());
        g.drawFittedText(row.what, line.toNearestInt(), juce::Justification::centredLeft, 2);
        y += rowHeight;
    }
}

} // namespace opensynth

// ── SetlistOverlay ──────────────────────────────────────────────────────────

namespace opensynth {

SetlistOverlay::SetlistOverlay()
{
    setOpaque(true);

    titleLabel_.setText("SETLIST MODE", juce::dontSendNotification);
    titleLabel_.setFont(juce::Font(juce::FontOptions(20.0f, juce::Font::bold)));
    titleLabel_.setColour(juce::Label::textColourId, SynthColors::cyan());
    addAndMakeVisible(titleLabel_);

    closeButton_.setButtonText("X");
    closeButton_.setColour(juce::TextButton::buttonColourId, SynthColors::danger());
    closeButton_.onClick = [this]() { setVisible(false); };
    addAndMakeVisible(closeButton_);

    clearButton_.setButtonText("Clear All");
    clearButton_.setColour(juce::TextButton::buttonColourId, SynthColors::card());
    clearButton_.setColour(juce::TextButton::textColourOffId, SynthColors::textDim());
    clearButton_.onClick = [this]() { clearAll(); };
    addAndMakeVisible(clearButton_);

    for (int i = 0; i < kNumSlots; ++i)
    {
        slotPresetNames_[i] = "Empty";
        slotButtons_[i].setButtonText(juce::String(i + 1) + ": Empty");
        slotButtons_[i].setColour(juce::TextButton::buttonColourId, SynthColors::card());
        slotButtons_[i].setColour(juce::TextButton::textColourOffId, SynthColors::textDim());
        slotButtons_[i].onClick = [this, i]() { slotClicked(i); };
        addAndMakeVisible(slotButtons_[i]);
    }
}

void SetlistOverlay::paint(juce::Graphics& g)
{
    g.fillAll(SynthColors::background().withAlpha(0.95f));

    g.setColour(SynthColors::gridLine());
    for (int x = 0; x < getWidth(); x += 40)
        g.drawVerticalLine(x, 0, getHeight());
    for (int y = 0; y < getHeight(); y += 40)
        g.drawHorizontalLine(y, 0, getWidth());
}

void SetlistOverlay::resized()
{
    auto b = getLocalBounds().reduced(20);
    titleLabel_.setBounds(b.removeFromTop(30).withTrimmedRight(40)); // the close button
    closeButton_.setBounds(getWidth() - 50, 20, 30, 30);

    auto controls = b.removeFromTop(30);
    clearButton_.setBounds(controls.removeFromLeft(100));
    b.removeFromTop(12);

    int cols = 4;
    int rows = kNumSlots / cols;
    int btnWidth = (b.getWidth() - (cols - 1) * 12) / cols;
    int btnHeight = (b.getHeight() - (rows - 1) * 12) / rows;

    for (int i = 0; i < kNumSlots; ++i)
    {
        int col = i % cols;
        int row = i / cols;
        slotButtons_[i].setBounds(
            b.getX() + col * (btnWidth + 12),
            b.getY() + row * (btnHeight + 12),
            btnWidth, btnHeight);
    }
}

void SetlistOverlay::setVisible(bool shouldBeVisible)
{
    juce::Component::setVisible(shouldBeVisible);
}

void SetlistOverlay::slotClicked(int index)
{
    if (juce::ModifierKeys::getCurrentModifiers().isShiftDown())
    {
        if (onSlotAssigned)
            onSlotAssigned(index);
    }
    else
    {
        if (onSlotSelected)
            onSlotSelected(index);
    }
}

void SetlistOverlay::assignPresetToSlot(int slotIndex, const juce::String& presetName)
{
    if (slotIndex >= 0 && slotIndex < kNumSlots)
    {
        const bool empty = presetName.isEmpty() || presetName == "Empty";
        slotPresetNames_[slotIndex] = empty ? juce::String("Empty") : presetName;
        slotButtons_[slotIndex].setButtonText(juce::String(slotIndex + 1) + ": " + slotPresetNames_[slotIndex]);
        slotButtons_[slotIndex].setColour(juce::TextButton::textColourOffId,
            empty ? SynthColors::textDim() : SynthColors::neonYellow());
    }
}

juce::String SetlistOverlay::getSlotPresetName(int slotIndex) const
{
    if (slotIndex >= 0 && slotIndex < kNumSlots)
        return slotPresetNames_[slotIndex];
    return {};
}

void SetlistOverlay::clearSlot(int slotIndex)
{
    if (slotIndex >= 0 && slotIndex < kNumSlots)
        assignPresetToSlot(slotIndex, "Empty");
}

void SetlistOverlay::clearAll()
{
    for (int i = 0; i < kNumSlots; ++i)
        assignPresetToSlot(i, "Empty");
}

} // namespace opensynth
