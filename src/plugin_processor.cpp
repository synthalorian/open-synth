#include "plugin_processor.h"
#include "plugin_editor.h"
#include "synth_engine.h"
#include "fx_engine.h"
#include "sample_player.h"
#include "preset_data.h"
#include "../classic220/synth_engine_wrapper.h"
#include <type_traits>
#include <utility>

#if defined(JucePlugin_IsSynth)
static_assert(JucePlugin_IsSynth && JucePlugin_WantsMidiInput,
              "Open Synth must be built as an instrument with MIDI input, or the VST3 and AU stay silent");
#endif

namespace opensynth {

using ClassicWrapper = opensynth_classic220::SynthEngineWrapper;

struct OpenSynthProcessor::Params {
    using P = std::atomic<float>*;
    P osc1Waveform, osc1Octave, osc1Detune, osc1Volume, osc1PulseWidth;
    P osc2Waveform, osc2Octave, osc2Detune, osc2Volume, osc2PulseWidth, oscMix;
    P filterCutoff, filterResonance, filterEnvAmt, filterDrive;
    P ampAttack, ampDecay, ampSustain, ampRelease;
    P filterAttack, filterDecay, filterSustain, filterRelease;
    P lfo1Rate, lfo1Depth, lfo1Waveform, lfo1Target, masterVolume;
    P perfSplitEnabled, perfSplitPoint, perfLayerEnabled, perfTranspose;
    P sampleMix, sampleAttack, sampleDecay, sampleSustain, sampleRelease;
    P fxEnabled[3], fxType[3], fxParam[3][4];
    P arpEnabled, arpPattern, arpTempo, arpGate, arpSwing, arpOctave;
    P realismBodyType, realismBodyMix, realismClickMix, realismSympatheticMix, realismAttackCurve, realismBrightnessSens;
    P mpeEnabled, mpeZone, mpeBendRange;
    P perfUpperLevel, perfLowerLevel, perfLowerOctave;
    P rhythmOn, rhythmPattern, rhythmVariation, rhythmKit, rhythmLevel, rhythmTempo, rhythmFillEvery;

    explicit Params(juce::AudioProcessorValueTreeState& s)
    {
        auto get = [&s, this](const juce::String& id) {
            auto* v = s.getRawParameterValue(id);
            jassert(v != nullptr);
            all.push_back(v);
            return v;
        };
        osc1Waveform = get("osc1Waveform"); osc1Octave = get("osc1Octave"); osc1Detune = get("osc1Detune");
        osc1Volume = get("osc1Volume"); osc1PulseWidth = get("osc1PulseWidth");
        osc2Waveform = get("osc2Waveform"); osc2Octave = get("osc2Octave"); osc2Detune = get("osc2Detune");
        osc2Volume = get("osc2Volume"); osc2PulseWidth = get("osc2PulseWidth"); oscMix = get("oscMix");
        filterCutoff = get("filterCutoff"); filterResonance = get("filterResonance");
        filterEnvAmt = get("filterEnvAmt"); filterDrive = get("filterDrive");
        ampAttack = get("ampAttack"); ampDecay = get("ampDecay"); ampSustain = get("ampSustain"); ampRelease = get("ampRelease");
        filterAttack = get("filterAttack"); filterDecay = get("filterDecay");
        filterSustain = get("filterSustain"); filterRelease = get("filterRelease");
        lfo1Rate = get("lfo1Rate"); lfo1Depth = get("lfo1Depth");
        lfo1Waveform = get("lfo1Waveform"); lfo1Target = get("lfo1Target"); masterVolume = get("masterVolume");
        perfSplitEnabled = get("perfSplitEnabled"); perfSplitPoint = get("perfSplitPoint");
        perfLayerEnabled = get("perfLayerEnabled"); perfTranspose = get("perfTranspose");
        sampleMix = get("sampleMix"); sampleAttack = get("sampleAttack"); sampleDecay = get("sampleDecay");
        sampleSustain = get("sampleSustain"); sampleRelease = get("sampleRelease");
        for (int slot = 0; slot < 3; ++slot) {
            const juce::String prefix = "fx" + juce::String(slot + 1);
            fxEnabled[slot] = get(prefix + "Enabled");
            fxType[slot] = get(prefix + "Type");
            for (int i = 0; i < 4; ++i) fxParam[slot][i] = get(prefix + "Param" + juce::String(i));
        }
        arpEnabled = get("arpEnabled"); arpPattern = get("arpPattern"); arpTempo = get("arpTempo");
        arpGate = get("arpGate"); arpSwing = get("arpSwing"); arpOctave = get("arpOctave");
        realismBodyType = get("realismBodyType"); realismBodyMix = get("realismBodyMix");
        realismClickMix = get("realismClickMix"); realismSympatheticMix = get("realismSympatheticMix");
        realismAttackCurve = get("realismAttackCurve"); realismBrightnessSens = get("realismBrightnessSens");
        mpeEnabled = get("mpeEnabled"); mpeZone = get("mpeZone"); mpeBendRange = get("mpeBendRange");
        perfUpperLevel = get("perfUpperLevel"); perfLowerLevel = get("perfLowerLevel"); perfLowerOctave = get("perfLowerOctave");
        rhythmOn = get("rhythmOn"); rhythmPattern = get("rhythmPattern"); rhythmVariation = get("rhythmVariation");
        rhythmKit = get("rhythmKit"); rhythmLevel = get("rhythmLevel"); rhythmTempo = get("rhythmTempo");
        rhythmFillEvery = get("rhythmFillEvery");
        seen.resize(all.size());
    }

    // Has any value changed since the last call? Audio thread only.
    bool changed()
    {
        bool result = false;
        for (size_t i = 0; i < all.size(); ++i)
        {
            const float value = all[i]->load(std::memory_order_relaxed);
            result = result || value != seen[i];
            seen[i] = value;
        }
        return result;
    }

private:
    std::vector<P> all;
    std::vector<float> seen;
};

OpenSynthProcessor::OpenSynthProcessor()
    : AudioProcessor(BusesProperties()
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)
                         .withInput("Input", juce::AudioChannelSet::stereo(), false)),
      apvts_(*this, &undoManager_, "PARAMETERS", createParameterLayout())
{
    params_ = std::make_unique<Params>(apvts_);
    for (const auto* id : {"fx1Type", "fx2Type", "fx3Type"})
        apvts_.addParameterListener(id, this);
    startTimer(30);
}

OpenSynthProcessor::~OpenSynthProcessor()
{
    stopTimer();
    for (const auto* id : {"fx1Type", "fx2Type", "fx3Type"})
        apvts_.removeParameterListener(id, this);
}

void OpenSynthProcessor::rebuildClassicEngine()
{
    ClassicGrid::warmUp();
    auto fresh = std::make_unique<ClassicWrapper>();
    if (preparedSampleRate_ > 0.0)
        fresh->prepare(preparedSampleRate_, ClassicGrid::kBlock);
    {
        const juce::SpinLock::ScopedLockType lock(classicLock_);
        std::swap(classic_, fresh);
        classicGrid_.reset();
    }
    // the previous engine (now in `fresh`) is freed here, outside the lock
}

void OpenSynthProcessor::setEngineMode(EngineMode mode)
{
    if (mode == EngineMode::Classic220)
        rebuildClassicEngine();
    // A classic patch starts from silence, so the output limiter starts fresh too.
    if (mode == EngineMode::Classic220)
        limiterNeedsReset_.store(true, std::memory_order_release);
    const int previous = engineMode_.exchange(static_cast<int>(mode), std::memory_order_acq_rel);
    if (mode == EngineMode::Classic220 && previous != static_cast<int>(mode))
        modernNeedsNotesOff_.store(true, std::memory_order_release);
}

juce::AudioProcessorValueTreeState::ParameterLayout OpenSynthProcessor::createParameterLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    // ── Oscillator 1 ─────────────────────────────────────────────────────────
    {
        auto osc1Group = std::make_unique<juce::AudioProcessorParameterGroup>("osc1", "Oscillator 1", "|");
        osc1Group->addChild(std::make_unique<juce::AudioParameterInt>("osc1Waveform", "Waveform", 0, 23, 0));
        osc1Group->addChild(std::make_unique<juce::AudioParameterInt>("osc1Octave", "Octave", -2, 2, 0));
        osc1Group->addChild(std::make_unique<juce::AudioParameterFloat>("osc1Detune", "Detune", juce::NormalisableRange<float>(-100.0f, 100.0f, 0.1f), 0.0f, "cents"));
        osc1Group->addChild(std::make_unique<juce::AudioParameterFloat>("osc1Volume", "Volume", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.8f));
        layout.add(std::move(osc1Group));
    }

    // ── Oscillator 2 ─────────────────────────────────────────────────────────
    {
        auto osc2Group = std::make_unique<juce::AudioProcessorParameterGroup>("osc2", "Oscillator 2", "|");
        osc2Group->addChild(std::make_unique<juce::AudioParameterInt>("osc2Waveform", "Waveform", 0, 23, 0));
        osc2Group->addChild(std::make_unique<juce::AudioParameterInt>("osc2Octave", "Octave", -2, 2, 0));
        osc2Group->addChild(std::make_unique<juce::AudioParameterFloat>("osc2Detune", "Detune", juce::NormalisableRange<float>(-100.0f, 100.0f, 0.1f), 0.0f, "cents"));
        osc2Group->addChild(std::make_unique<juce::AudioParameterFloat>("osc2Volume", "Volume", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.0f));
        osc2Group->addChild(std::make_unique<juce::AudioParameterFloat>("oscMix", "Osc Mix", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.5f));
        layout.add(std::move(osc2Group));
    }

    // ── Filter ───────────────────────────────────────────────────────────────
    {
        auto filterGroup = std::make_unique<juce::AudioProcessorParameterGroup>("filter", "Filter", "|");
        filterGroup->addChild(std::make_unique<juce::AudioParameterFloat>("filterCutoff", "Cutoff", juce::NormalisableRange<float>(20.0f, 20000.0f, 1.0f, 0.3f), 2000.0f, "Hz"));
        filterGroup->addChild(std::make_unique<juce::AudioParameterFloat>("filterResonance", "Resonance", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.3f));
        filterGroup->addChild(std::make_unique<juce::AudioParameterFloat>("filterEnvAmt", "Env Amt", juce::NormalisableRange<float>(-1.0f, 1.0f, 0.01f), 0.5f));
        filterGroup->addChild(std::make_unique<juce::AudioParameterFloat>("filterDrive", "Drive", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.0f));
        layout.add(std::move(filterGroup));
    }

    // ── Amp Envelope ─────────────────────────────────────────────────────────
    {
        auto ampEnvGroup = std::make_unique<juce::AudioProcessorParameterGroup>("ampEnv", "Amp Envelope", "|");
        ampEnvGroup->addChild(std::make_unique<juce::AudioParameterFloat>("ampAttack", "Attack", juce::NormalisableRange<float>(0.1f, 5000.0f, 0.1f, 0.3f), 10.0f, "ms"));
        ampEnvGroup->addChild(std::make_unique<juce::AudioParameterFloat>("ampDecay", "Decay", juce::NormalisableRange<float>(0.1f, 5000.0f, 0.1f, 0.3f), 200.0f, "ms"));
        ampEnvGroup->addChild(std::make_unique<juce::AudioParameterFloat>("ampSustain", "Sustain", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.7f));
        ampEnvGroup->addChild(std::make_unique<juce::AudioParameterFloat>("ampRelease", "Release", juce::NormalisableRange<float>(0.1f, 10000.0f, 0.1f, 0.3f), 300.0f, "ms"));
        layout.add(std::move(ampEnvGroup));
    }

    // ── Filter Envelope ──────────────────────────────────────────────────────
    {
        auto filterEnvGroup = std::make_unique<juce::AudioProcessorParameterGroup>("filterEnv", "Filter Envelope", "|");
        filterEnvGroup->addChild(std::make_unique<juce::AudioParameterFloat>("filterAttack", "Attack", juce::NormalisableRange<float>(0.1f, 5000.0f, 0.1f, 0.3f), 10.0f, "ms"));
        filterEnvGroup->addChild(std::make_unique<juce::AudioParameterFloat>("filterDecay", "Decay", juce::NormalisableRange<float>(0.1f, 5000.0f, 0.1f, 0.3f), 200.0f, "ms"));
        filterEnvGroup->addChild(std::make_unique<juce::AudioParameterFloat>("filterSustain", "Sustain", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.5f));
        filterEnvGroup->addChild(std::make_unique<juce::AudioParameterFloat>("filterRelease", "Release", juce::NormalisableRange<float>(0.1f, 10000.0f, 0.1f, 0.3f), 300.0f, "ms"));
        layout.add(std::move(filterEnvGroup));
    }

    // ── LFO ──────────────────────────────────────────────────────────────────
    {
        auto lfoGroup = std::make_unique<juce::AudioProcessorParameterGroup>("lfo", "LFO", "|");
        lfoGroup->addChild(std::make_unique<juce::AudioParameterFloat>("lfo1Rate", "Rate", juce::NormalisableRange<float>(0.1f, 20.0f, 0.01f, 0.5f), 4.0f, "Hz"));
        lfoGroup->addChild(std::make_unique<juce::AudioParameterFloat>("lfo1Depth", "Depth", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.3f));
        layout.add(std::move(lfoGroup));
    }

    // ── Master ───────────────────────────────────────────────────────────────
    {
        auto masterGroup = std::make_unique<juce::AudioProcessorParameterGroup>("master", "Master", "|");
        masterGroup->addChild(std::make_unique<juce::AudioParameterFloat>("masterVolume", "Volume", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.8f));
        layout.add(std::move(masterGroup));
    }

    // ── Sample Player ────────────────────────────────────────────────────────
    {
        auto sampleGroup = std::make_unique<juce::AudioProcessorParameterGroup>("sample", "Sample Player", "|");
        sampleGroup->addChild(std::make_unique<juce::AudioParameterFloat>("sampleMix", "Sample Mix", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.0f));
        sampleGroup->addChild(std::make_unique<juce::AudioParameterFloat>("sampleAttack", "Sample Attack", juce::NormalisableRange<float>(0.1f, 5000.0f, 0.1f, 0.3f), 10.0f));
        sampleGroup->addChild(std::make_unique<juce::AudioParameterFloat>("sampleDecay", "Sample Decay", juce::NormalisableRange<float>(1.0f, 5000.0f, 0.1f, 0.3f), 100.0f));
        sampleGroup->addChild(std::make_unique<juce::AudioParameterFloat>("sampleSustain", "Sample Sustain", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 1.0f));
        sampleGroup->addChild(std::make_unique<juce::AudioParameterFloat>("sampleRelease", "Sample Release", juce::NormalisableRange<float>(1.0f, 10000.0f, 0.1f, 0.3f), 200.0f));
        layout.add(std::move(sampleGroup));
    }

    // ── FX Slot 1 ────────────────────────────────────────────────────────────
    {
        auto fx1Group = std::make_unique<juce::AudioProcessorParameterGroup>("fx1", "FX 1", "|");
        fx1Group->addChild(std::make_unique<juce::AudioParameterInt>("fx1Type", "Type", 0, 65, 0));
        fx1Group->addChild(std::make_unique<juce::AudioParameterBool>("fx1Enabled", "On", false));
        fx1Group->addChild(std::make_unique<juce::AudioParameterFloat>("fx1Param0", "P1", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.5f));
        fx1Group->addChild(std::make_unique<juce::AudioParameterFloat>("fx1Param1", "P2", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.5f));
        fx1Group->addChild(std::make_unique<juce::AudioParameterFloat>("fx1Param2", "P3", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.5f));
        fx1Group->addChild(std::make_unique<juce::AudioParameterFloat>("fx1Param3", "P4", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.5f));
        layout.add(std::move(fx1Group));
    }

    // ── FX Slot 2 ────────────────────────────────────────────────────────────
    {
        auto fx2Group = std::make_unique<juce::AudioProcessorParameterGroup>("fx2", "FX 2", "|");
        fx2Group->addChild(std::make_unique<juce::AudioParameterInt>("fx2Type", "Type", 0, 65, 0));
        fx2Group->addChild(std::make_unique<juce::AudioParameterBool>("fx2Enabled", "On", false));
        fx2Group->addChild(std::make_unique<juce::AudioParameterFloat>("fx2Param0", "P1", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.5f));
        fx2Group->addChild(std::make_unique<juce::AudioParameterFloat>("fx2Param1", "P2", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.5f));
        fx2Group->addChild(std::make_unique<juce::AudioParameterFloat>("fx2Param2", "P3", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.5f));
        fx2Group->addChild(std::make_unique<juce::AudioParameterFloat>("fx2Param3", "P4", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.5f));
        layout.add(std::move(fx2Group));
    }

    // ── FX Slot 3 ────────────────────────────────────────────────────────────
    {
        auto fx3Group = std::make_unique<juce::AudioProcessorParameterGroup>("fx3", "FX 3", "|");
        fx3Group->addChild(std::make_unique<juce::AudioParameterInt>("fx3Type", "Type", 0, 65, 0));
        fx3Group->addChild(std::make_unique<juce::AudioParameterBool>("fx3Enabled", "On", false));
        fx3Group->addChild(std::make_unique<juce::AudioParameterFloat>("fx3Param0", "P1", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.5f));
        fx3Group->addChild(std::make_unique<juce::AudioParameterFloat>("fx3Param1", "P2", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.5f));
        fx3Group->addChild(std::make_unique<juce::AudioParameterFloat>("fx3Param2", "P3", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.5f));
        fx3Group->addChild(std::make_unique<juce::AudioParameterFloat>("fx3Param3", "P4", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.5f));
        layout.add(std::move(fx3Group));
    }

    // ── Arpeggiator ──────────────────────────────────────────────────────────
    {
        auto arpGroup = std::make_unique<juce::AudioProcessorParameterGroup>("arp", "Arpeggiator", "|");
        arpGroup->addChild(std::make_unique<juce::AudioParameterBool>("arpEnabled", "On", false));
        arpGroup->addChild(std::make_unique<juce::AudioParameterInt>("arpPattern", "Pattern", 0, 159, 0));
        arpGroup->addChild(std::make_unique<juce::AudioParameterFloat>("arpTempo", "Tempo", juce::NormalisableRange<float>(20.0f, 300.0f, 0.1f), 120.0f, "BPM"));
        arpGroup->addChild(std::make_unique<juce::AudioParameterFloat>("arpGate", "Gate", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.5f));
        arpGroup->addChild(std::make_unique<juce::AudioParameterFloat>("arpSwing", "Swing", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.0f));
        arpGroup->addChild(std::make_unique<juce::AudioParameterInt>("arpOctave", "Octave", 1, 4, 1));
        layout.add(std::move(arpGroup));
    }

    // ── D-Beam Controller ────────────────────────────────────────────────────
    {
        auto dbeamGroup = std::make_unique<juce::AudioProcessorParameterGroup>("dbeam", "D-Beam", "|");
        dbeamGroup->addChild(std::make_unique<juce::AudioParameterInt>("dbeamTarget", "Target", 0, 3, 0));
        dbeamGroup->addChild(std::make_unique<juce::AudioParameterFloat>("dbeamValue", "Value", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.0f));
        layout.add(std::move(dbeamGroup));
    }

    // ── Performance Controls ─────────────────────────────────────────────────
    {
        auto perfGroup = std::make_unique<juce::AudioProcessorParameterGroup>("perf", "Performance", "|");
        perfGroup->addChild(std::make_unique<juce::AudioParameterInt>("perfSplitPoint", "Split Point", 21, 108, 60));
        perfGroup->addChild(std::make_unique<juce::AudioParameterBool>("perfSplitEnabled", "Split On", false));
        perfGroup->addChild(std::make_unique<juce::AudioParameterBool>("perfLayerEnabled", "Layer On", false));
        perfGroup->addChild(std::make_unique<juce::AudioParameterInt>("perfTranspose", "Transpose", -12, 12, 0));
        layout.add(std::move(perfGroup));
    }

    // ── Instrument Realism ───────────────────────────────────────────────────
    {
        auto realismGroup = std::make_unique<juce::AudioProcessorParameterGroup>("realism", "Instrument Realism", "|");
        realismGroup->addChild(std::make_unique<juce::AudioParameterInt>("realismBodyType", "Body Type", 0, 7, 0));
        realismGroup->addChild(std::make_unique<juce::AudioParameterFloat>("realismBodyMix", "Body Mix", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.0f));
        realismGroup->addChild(std::make_unique<juce::AudioParameterFloat>("realismClickMix", "Click Mix", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.0f));
        realismGroup->addChild(std::make_unique<juce::AudioParameterFloat>("realismSympatheticMix", "Sympathetic", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.0f));
        realismGroup->addChild(std::make_unique<juce::AudioParameterInt>("realismAttackCurve", "Attack Curve", 0, 3, 0));
        realismGroup->addChild(std::make_unique<juce::AudioParameterFloat>("realismBrightnessSens", "Brightness", juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.0f));
        layout.add(std::move(realismGroup));
    }

    // ── MPE Settings ─────────────────────────────────────────────────────────
    {
        auto mpeGroup = std::make_unique<juce::AudioProcessorParameterGroup>("mpe", "MPE", "|");
        mpeGroup->addChild(std::make_unique<juce::AudioParameterBool>("mpeEnabled", "MPE On", false));
        mpeGroup->addChild(std::make_unique<juce::AudioParameterInt>("mpeZone", "Zone", 0, 1, 0));
        mpeGroup->addChild(std::make_unique<juce::AudioParameterFloat>("mpeBendRange", "Bend Range", juce::NormalisableRange<float>(2.0f, 96.0f, 1.0f), 48.0f, "st"));
        layout.add(std::move(mpeGroup));
    }

    // Appended at the end (not in the osc groups) so flattened parameter indices
    // of existing params stay unchanged for index-based hosts; version hint 2
    // keeps AU ordering; names carry the oscillator number since they are ungrouped.
    layout.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{"osc1PulseWidth", 2}, "Osc 1 Pulse Width", juce::NormalisableRange<float>(0.05f, 0.95f, 0.01f), 0.5f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{"osc2PulseWidth", 2}, "Osc 2 Pulse Width", juce::NormalisableRange<float>(0.05f, 0.95f, 0.01f), 0.5f));
    layout.add(std::make_unique<juce::AudioParameterInt>(juce::ParameterID{"lfo1Waveform", 3}, "LFO Waveform", 0, 6, 0));
    layout.add(std::make_unique<juce::AudioParameterInt>(juce::ParameterID{"lfo1Target", 3}, "LFO Target", 0, 3, 0)); // 0 = none

    // Second sound (split and dual)
    layout.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{"perfUpperLevel", 4}, "Sound 1 Level",
                                                           juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 1.0f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{"perfLowerLevel", 4}, "Sound 2 Level",
                                                           juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 1.0f));
    layout.add(std::make_unique<juce::AudioParameterInt>(juce::ParameterID{"perfLowerOctave", 4}, "Sound 2 Octave", -3, 3, 0));

    // Rhythm. The lists have room to grow without moving automation.
    const auto named = [](std::function<const char*(int)> name) {
        return juce::AudioParameterIntAttributes().withStringFromValueFunction([name](int v, int) { return juce::String(name(v)); });
    };
    layout.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{"rhythmOn", 4}, "Rhythm", false));
    layout.add(std::make_unique<juce::AudioParameterInt>(juce::ParameterID{"rhythmPattern", 4}, "Rhythm Pattern", 0, 127, 0, named([](int v) {
        const auto& list = getRhythms();
        return list[std::min(static_cast<size_t>(std::max(0, v)), list.size() - 1)].name;
    })));
    layout.add(std::make_unique<juce::AudioParameterInt>(juce::ParameterID{"rhythmVariation", 4}, "Rhythm Variation", 0, 1, 0,
                                                         named([](int v) { return v == 0 ? "A" : "B"; })));
    layout.add(std::make_unique<juce::AudioParameterInt>(juce::ParameterID{"rhythmKit", 4}, "Drum Kit", 0, 63, 0,
                                                         named([](int v) { return getDrumKitName(std::min(v, kNumDrumKits - 1)); })));
    layout.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{"rhythmLevel", 4}, "Rhythm Level",
                                                           juce::NormalisableRange<float>(0.0f, 1.0f, 0.01f), 0.6f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{"rhythmTempo", 4}, "Rhythm Tempo",
                                                           juce::NormalisableRange<float>(20.0f, 300.0f, 0.1f), 118.0f, "BPM"));
    layout.add(std::make_unique<juce::AudioParameterInt>(juce::ParameterID{"rhythmFillEvery", 4}, "Rhythm Fill Every", 0, 16, 0,
                                                         juce::AudioParameterIntAttributes().withStringFromValueFunction([](int v, int) {
                                                             return v == 0 ? juce::String("Off") : juce::String(v) + " bars";
                                                         })));

    return layout;
}

void OpenSynthProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    if (recorder_.isRecording() && recorder_.sampleRate() != sampleRate)
        recorder_.stop(); // a file has one sample rate; what was recorded is kept
    {
        const juce::SpinLock::ScopedLockType lock(modernLock_);
        synth_.prepare(sampleRate, samplesPerBlock);
    }
    updateEffectTypes(); // a rebuilt engine starts with empty slots
    uiMidiBuffer_.ensureSize(2048);
    {
        const juce::SpinLock::ScopedLockType lock(scopeLock_);
        scopeBuffer_.assign(static_cast<size_t>(std::max(1, samplesPerBlock)) * 2, 0.0f);
        scopeFrames_ = 0;
    }
    preparedSampleRate_ = sampleRate;
    preparedBlockSize_ = samplesPerBlock;
    rhythm_.prepare(sampleRate);
    for (auto* events : {&firstMidi_, &secondMidi_, &lateMidi_, &lateScratch_})
        events->ensureSize(8192);
    firstGain_ = secondGain_ = -1.0f;
    secondBuffer_.setSize(2, std::max(1, samplesPerBlock));
    if (second_ != nullptr)
    {
        second_->setPlayConfigDetails(0, 2, sampleRate, samplesPerBlock);
        second_->prepareToPlay(sampleRate, samplesPerBlock);
    }
    // A classic engine always starts as 2.2.0 did: created at prepare time.
    if (getEngineMode() == EngineMode::Classic220 || classic_ != nullptr)
        rebuildClassicEngine();

    juce::dsp::ProcessSpec spec;
    spec.sampleRate = sampleRate;
    spec.maximumBlockSize = static_cast<juce::uint32>(samplesPerBlock);
    spec.numChannels = 2;
    outputLimiter_.prepare(spec);
    outputLimiter_.setThreshold(-3.0f);
    outputLimiter_.setRelease(100.0f);
}

void OpenSynthProcessor::parameterChanged(const juce::String&, float)
{
    if (juce::MessageManager::existsAndIsCurrentThread())
        updateEffectTypes();
    else
        effectTypesPending_.store(true, std::memory_order_release);
}

void OpenSynthProcessor::timerCallback()
{
    if (effectTypesPending_.exchange(false, std::memory_order_acq_rel))
        updateEffectTypes();
}

void OpenSynthProcessor::updateEffectTypes()
{
    const juce::ScopedLock building(effectBuildLock_);
    for (int slot = 0; slot < 3; ++slot)
    {
        const int type = static_cast<int>(*params_->fxType[slot]);
        if (synth_.getEngine() == nullptr || synth_.getFxType(slot + 1) == type)
            continue;
        auto fx = synth_.buildFx(type);
        {
            const juce::SpinLock::ScopedLockType lock(modernLock_);
            fx = synth_.exchangeFx(slot + 1, std::move(fx));
        }
        // the previous effect (now in `fx`) is freed here, outside the lock
    }
}

void OpenSynthProcessor::releaseResources()
{
    synth_.reset();
    if (second_ != nullptr) second_->releaseResources();
}

template <typename Wrapper>
void OpenSynthProcessor::pushCommonParameters(Wrapper& w)
{
    const auto& p = *params_;
    w.setOsc1Waveform(static_cast<int>(*p.osc1Waveform));
    w.setOsc1Octave(static_cast<int>(*p.osc1Octave));
    w.setOsc1Detune(*p.osc1Detune);
    w.setOsc1Volume(*p.osc1Volume);

    w.setOsc2Waveform(static_cast<int>(*p.osc2Waveform));
    w.setOsc2Octave(static_cast<int>(*p.osc2Octave));
    w.setOsc2Detune(*p.osc2Detune);
    w.setOsc2Volume(*p.osc2Volume);
    w.setOscMix(*p.oscMix);

    w.setFilterCutoff(*p.filterCutoff);
    w.setFilterResonance(*p.filterResonance);
    w.setFilterEnvAmount(*p.filterEnvAmt);
    w.setFilterDrive(*p.filterDrive);

    w.setAmpAttack(*p.ampAttack);
    w.setAmpDecay(*p.ampDecay);
    w.setAmpSustain(*p.ampSustain);
    w.setAmpRelease(*p.ampRelease);

    w.setFilterAttack(*p.filterAttack);
    w.setFilterDecay(*p.filterDecay);
    w.setFilterSustain(*p.filterSustain);
    w.setFilterRelease(*p.filterRelease);

    w.setLfo1Rate(*p.lfo1Rate);
    w.setLfo1Depth(*p.lfo1Depth);

    w.setMasterVolume(*p.masterVolume);

    // Performance mode (split / layer / transpose)
    // With a second sound the keys are shared out in routeMidi() instead.
    const bool own = !isSecond_ && !hasSecond_.load(std::memory_order_acquire);
    w.setSplitEnabled(own && *p.perfSplitEnabled > 0.5f);
    w.setSplitPoint(static_cast<int>(*p.perfSplitPoint));
    w.setLayerEnabled(own && *p.perfLayerEnabled > 0.5f);
    w.setTranspose(isSecond_ ? 0 : static_cast<int>(*p.perfTranspose));

    // FX slots
    for (int slot = 0; slot < 3; ++slot)
    {
        if constexpr (std::is_same_v<Wrapper, SynthEngineWrapper>)
        {
            // A new type is built elsewhere; until it is in, the old effect
            // plays on with its own settings. Offline renders can wait.
            const int type = static_cast<int>(*p.fxType[slot]);
            if (w.getFxType(slot + 1) != type && !isNonRealtime())
            {
                effectTypesPending_.store(true, std::memory_order_release);
                continue;
            }
        }
        w.setFxEnabled(slot + 1, *p.fxEnabled[slot] > 0.5f);
        w.setFxType(slot + 1, static_cast<int>(*p.fxType[slot]));
        for (int i = 0; i < 4; ++i)
            w.setFxParam(slot + 1, i, *p.fxParam[slot][i]);
    }

    // Arpeggiator
    w.setArpEnabled(*p.arpEnabled > 0.5f);
    w.setArpPattern(static_cast<int>(*p.arpPattern));
    w.setArpTempo(tempo_ > 0.0f ? tempo_ : p.arpTempo->load());
    w.setArpGate(*p.arpGate);
    w.setArpSwing(*p.arpSwing);
    w.setArpOctaveRange(static_cast<int>(*p.arpOctave));

    // Instrument Realism
    w.setRealismBodyType(static_cast<int>(*p.realismBodyType));
    w.setRealismBodyMix(*p.realismBodyMix);
    w.setRealismClickMix(*p.realismClickMix);
    w.setRealismSympatheticMix(*p.realismSympatheticMix);
    w.setRealismAttackCurve(static_cast<int>(*p.realismAttackCurve));
    w.setRealismBrightnessSens(*p.realismBrightnessSens);

    // MPE
    w.setMpeEnabled(*p.mpeEnabled > 0.5f);
    w.setMpeZone(static_cast<int>(*p.mpeZone));
    w.setMpeBendRange(*p.mpeBendRange);
}

// Events of a block that is over: they are due at once.
void OpenSynthProcessor::moveToStart(juce::MidiBuffer& events)
{
    lateScratch_.clear();
    for (const auto event : events)
        lateScratch_.addEvent(event.data, event.numBytes, 0);
    events.swapWith(lateScratch_);
}

// Splits the block's events into firstMidi_ and secondMidi_. A key that is let
// go is let go where it was pressed, whatever was changed in between. Keys that
// are pressed while there is one sound are noted down for the same reason.
void OpenSynthProcessor::routeMidi(const juce::MidiBuffer& midi, bool two)
{
    enum : juce::uint8 { First = 1, Second = 2 };
    const auto& p = *params_;
    const bool layer = two && *p.perfLayerEnabled > 0.5f, split = two && *p.perfSplitEnabled > 0.5f;
    const int splitPoint = static_cast<int>(*p.perfSplitPoint);
    const int transpose = static_cast<int>(*p.perfTranspose);
    const int shift = transpose + 12 * static_cast<int>(*p.perfLowerOctave);

    firstMidi_.clear();
    if (two && secondMidiLate_)
        moveToStart(secondMidi_);
    else
        secondMidi_.clear();
    secondMidiLate_ = false;
    for (const auto event : midi)
    {
        if (event.numBytes > 3) continue; // system exclusive: no use for it here
        const auto message = event.getMessage();
        if (!message.isNoteOnOrOff())
        {
            firstMidi_.addEvent(event.data, event.numBytes, event.samplePosition);
            if (two) secondMidi_.addEvent(event.data, event.numBytes, event.samplePosition);
            if (message.isAllNotesOff() || message.isAllSoundOff())
                routes_ = {};
            continue;
        }

        const int note = message.getNoteNumber();
        auto& held = routes_[static_cast<size_t>(message.getChannel() - 1)][static_cast<size_t>(note)];
        if (message.isNoteOn())
        {
            // The octave can change while a key is held, so the note that the
            // second sound was given is kept with the key.
            const auto to = layer ? First | Second
                          : split && juce::jlimit(0, 127, note + transpose) < splitPoint ? Second : First;
            held.sounds = static_cast<juce::uint8>(to);
            held.note = static_cast<juce::uint8>(juce::jlimit(0, 127, note + shift));
        }
        // Pressed before the second sound was loaded: the first one has it.
        const auto to = held.sounds != 0 ? held.sounds : static_cast<juce::uint8>(First);
        if (to & First)
            firstMidi_.addEvent(event.data, event.numBytes, event.samplePosition);
        if (to & Second)
        {
            auto shifted = message;
            shifted.setNoteNumber(held.note);
            if (two) secondMidi_.addEvent(shifted, event.samplePosition);
        }
        if (message.isNoteOff())
            held = {};
    }
}

void OpenSynthProcessor::updateMeters(const juce::AudioBuffer<float>& buffer, int voices, float cpu)
{
    meterVoices_.store(voices, std::memory_order_relaxed);
    meterCpu_.store(cpu, std::memory_order_relaxed);

    // Never wait for the window: skip this block's picture instead.
    const juce::SpinLock::ScopedTryLockType lock(scopeLock_);
    if (!lock.isLocked() || buffer.getNumChannels() == 0)
        return;
    const int frames = std::min(buffer.getNumSamples(), static_cast<int>(scopeBuffer_.size() / 2));
    const float* left = buffer.getReadPointer(0);
    const float* right = buffer.getReadPointer(buffer.getNumChannels() > 1 ? 1 : 0);
    for (int i = 0; i < frames; ++i)
    {
        scopeBuffer_[static_cast<size_t>(i) * 2] = left[i];
        scopeBuffer_[static_cast<size_t>(i) * 2 + 1] = right[i];
    }
    scopeFrames_ = frames;
}

std::vector<float> OpenSynthProcessor::getScopeBuffer() const
{
    const juce::SpinLock::ScopedLockType lock(scopeLock_);
    return std::vector<float>(scopeBuffer_.begin(), scopeBuffer_.begin() + scopeFrames_ * 2);
}

// Leaves everything below 0.7 as it is and rounds off what is above, so that
// sounds and drums together never clip hard.
static void softCeiling(juce::AudioBuffer<float>& buffer)
{
    constexpr float knee = 0.7f, room = 1.0f - knee;
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
    {
        auto* data = buffer.getWritePointer(ch);
        for (int i = 0; i < buffer.getNumSamples(); ++i)
            if (const float level = std::abs(data[i]); level > knee)
                data[i] = std::copysign(knee + room * std::tanh((level - knee) / room), data[i]);
    }
}

void OpenSynthProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;

    auto totalNumInputChannels  = getTotalNumInputChannels();
    auto totalNumOutputChannels = getTotalNumOutputChannels();

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear(i, 0, buffer.getNumSamples());

    // Merge UI-injected MIDI (from on-screen keyboard) into host MIDI buffer
    {
        const juce::SpinLock::ScopedTryLockType lock(midiLock_);
        if (lock.isLocked() && !uiMidiBuffer_.isEmpty())
        {
            midiMessages.addEvents(uiMidiBuffer_, 0, buffer.getNumSamples(), 0);
            uiMidiBuffer_.clear();
        }
    }

    recorder_.addMidi(midiMessages);

    if (!isSecond_)
    {
        hostClock_ = {};
        if (auto* playHead = getPlayHead())
            if (const auto position = playHead->getPosition())
                if (position->getIsPlaying() && position->getPpqPosition().hasValue())
                    hostClock_ = {true, *position->getPpqPosition(), position->getBpm().orFallback(120.0)};
        hostTempo_.store(hostClock_.playing ? static_cast<float>(hostClock_.bpm) : 0.0f, std::memory_order_relaxed);
        // One tempo: the arpeggiator follows the rhythm while it runs.
        tempo_ = !rhythm_.isRunning() ? 0.0f
               : hostClock_.playing ? juce::jlimit(20.0f, 300.0f, static_cast<float>(hostClock_.bpm)) : params_->rhythmTempo->load();
    }

    // With a second sound loaded, each key goes to the sounds it belongs to.
    const juce::SpinLock::ScopedTryLockType secondLock(secondLock_);
    OpenSynthProcessor* const second = secondLock.isLocked() ? second_.get() : nullptr;
    if (!isSecond_)
    {
        // Being replaced right now, it misses this block but not its keys.
        const bool two = second != nullptr || hasSecond_.load(std::memory_order_acquire);
        routeMidi(midiMessages, two);
        secondMidiLate_ = two && second == nullptr;
    }
    const juce::MidiBuffer& midiNow = isSecond_ ? midiMessages : firstMidi_;
    const bool late = !lateMidi_.isEmpty();
    if (late) lateMidi_.addEvents(midiNow, 0, -1, 0);
    const juce::MidiBuffer& firstMidi = late ? lateMidi_ : midiNow;
    bool played = false;
    int voices = 0;
    float cpu = 0.0f;

    if (getEngineMode() == EngineMode::Classic220)
    {
        // 2.2.0 behaviour: same parameter order as that release, no pulse
        // width, effect values passed as they are, no sample layer.
        const juce::SpinLock::ScopedTryLockType lock(classicLock_);
        if (lock.isLocked() && classic_ != nullptr)
        {
            classicGrid_.render(*classic_, buffer, firstMidi, params_->changed(),
                                [this] { pushCommonParameters(*classic_); });
            played = true;
            voices = classic_->getActiveVoiceCount();
            cpu = classic_->getCpuLoad();
        }
        else
        {
            buffer.clear();
        }
    }
    else
    {
        const juce::SpinLock::ScopedTryLockType lock(modernLock_);
        if (lock.isLocked())
        {
            if (modernNeedsNotesOff_.exchange(false, std::memory_order_acq_rel))
                if (auto* engine = synth_.getEngine())
                {
                    // It has not heard the pedal and wheels since.
                    engine->allNotesOff();
                    engine->resetControllers();
                }

            synth_.setOsc1PulseWidth(*params_->osc1PulseWidth);
            synth_.setOsc2PulseWidth(*params_->osc2PulseWidth);
            synth_.setLfo1Waveform(static_cast<int>(*params_->lfo1Waveform));
            synth_.setLfo1Target(static_cast<int>(*params_->lfo1Target));
            pushCommonParameters(synth_);

            // Sample player mix + envelope
            if (auto* engine = synth_.getEngine())
            {
                if (auto* sp = engine->getSamplePlayer()) {
                    sp->setMixLevel(*params_->sampleMix);
                    sp->setAttack(*params_->sampleAttack);
                    sp->setDecay(*params_->sampleDecay);
                    sp->setSustain(*params_->sampleSustain);
                    sp->setRelease(*params_->sampleRelease);
                }
            }

            synth_.render(buffer, firstMidi);
            played = true;
            voices = synth_.getActiveVoiceCount();
            cpu = synth_.getCpuLoad();
        }
        else
        {
            buffer.clear(); // the sample set is being swapped: one silent block
        }
    }

    if (played)
        lateMidi_.clear();
    else
    {
        if (!late) lateMidi_.addEvents(midiNow, 0, -1, 0);
        moveToStart(lateMidi_);
    }

    // Output limiter. It belongs to one sound: the second has its own, so both
    // sound as they do alone, and drums do not push them down.
    if (limiterNeedsReset_.exchange(false, std::memory_order_acq_rel))
        outputLimiter_.reset();
    if (limiterEnabled_)
    {
        juce::dsp::AudioBlock<float> block(buffer);
        juce::dsp::ProcessContextReplacing<float> context(block);
        outputLimiter_.process(context);
    }

    if (second != nullptr)
    {
        const int n = buffer.getNumSamples();
        secondBuffer_.setSize(2, n, false, false, true);
        secondBuffer_.clear();
        second->setNonRealtime(isNonRealtime());
        second->limiterEnabled_ = limiterEnabled_;
        second->tempo_ = tempo_ > 0.0f ? tempo_ : params_->arpTempo->load(std::memory_order_relaxed);
        second->processBlock(secondBuffer_, secondMidi_);
        voices += second->getActiveVoiceCount();
        cpu += second->getCpuLoad();

        // The master volume belongs to the first sound's patch; 0.8 is its
        // normal setting. Following it here makes it the master of both.
        const float firstGain = *params_->perfUpperLevel;
        const float secondGain = *params_->perfLowerLevel * *params_->masterVolume / 0.8f;
        if (secondGain_ < 0.0f) // nothing to fade from
        {
            firstGain_ = firstGain;
            secondGain_ = secondGain;
        }
        for (int ch = 0; ch < std::min(2, buffer.getNumChannels()); ++ch)
        {
            buffer.applyGainRamp(ch, 0, n, firstGain_, firstGain);
            buffer.addFromWithRamp(ch, 0, secondBuffer_.getReadPointer(ch), n, secondGain_, secondGain);
        }
        firstGain_ = firstGain;
        secondGain_ = secondGain;
    }
    if (!isSecond_)
    {
        const bool drums = addRhythm(buffer);
        if (limiterEnabled_ && (drums || second != nullptr))
            softCeiling(buffer);
    }
    updateMeters(buffer, voices, cpu);

    // Push to waveform scope (lock-free, safe from audio thread)
    const juce::SpinLock::ScopedTryLockType waveformLock(waveformLock_);
    if (waveformLock.isLocked() && waveformDisplay_ != nullptr && totalNumOutputChannels >= 2)
    {
        auto* left  = buffer.getReadPointer(0);
        auto* right = buffer.getReadPointer(1);
        waveformDisplay_->pushSamples(left, right, buffer.getNumSamples());
    }

    // Phrase sampler mix-in. The editor swaps the buffer under phraseSample.lock;
    // if it holds the lock right now, skip the phrase for this block.
    const juce::SpinLock::ScopedTryLockType phraseLock(phraseSample.lock);
    if (phraseLock.isLocked() && phraseSample.playing.load(std::memory_order_acquire))
    {
        int pos = phraseSample.playPosition.load(std::memory_order_relaxed);
        int numBufSamples = phraseSample.getNumSamples();
        int numFrames = buffer.getNumSamples();
        float vol = phraseSample.volume;

        if (numBufSamples > 0 && pos < numBufSamples)
        {
            int samplesToPlay = std::min(numFrames, numBufSamples - pos);
            auto* outL = buffer.getWritePointer(0);
            auto* outR = totalNumOutputChannels >= 2 ? buffer.getWritePointer(1) : outL;

            if (phraseSample.buffer.getNumChannels() >= 2)
            {
                const float* srcL = phraseSample.buffer.getReadPointer(0);
                const float* srcR = phraseSample.buffer.getReadPointer(1);
                for (int i = 0; i < samplesToPlay; ++i)
                {
                    outL[i] += srcL[pos + i] * vol;
                    outR[i] += srcR[pos + i] * vol;
                }
            }
            else
            {
                const float* src = phraseSample.buffer.getReadPointer(0);
                for (int i = 0; i < samplesToPlay; ++i)
                {
                    outL[i] += src[pos + i] * vol;
                    outR[i] += src[pos + i] * vol;
                }
            }

            pos += samplesToPlay;
            if (pos >= numBufSamples)
            {
                if (phraseSample.looping.load(std::memory_order_relaxed))
                {
                    pos = 0;
                }
                else
                {
                    phraseSample.playing.store(false, std::memory_order_release);
                }
            }
            phraseSample.playPosition.store(pos, std::memory_order_release);
        }
        else
        {
            phraseSample.playing.store(false, std::memory_order_release);
        }
    }

    recorder_.process(buffer); // what is heard, so last
}

// Returns whether drums can be heard.
bool OpenSynthProcessor::addRhythm(juce::AudioBuffer<float>& buffer)
{
    if (buffer.getNumChannels() < 2 || buffer.getNumSamples() == 0) return false;
    const auto& p = *params_;
    RhythmMachine::Settings s;
    s.on = *p.rhythmOn > 0.5f;
    s.rhythm = static_cast<int>(*p.rhythmPattern);
    s.variation = static_cast<int>(*p.rhythmVariation);
    s.kit = static_cast<int>(*p.rhythmKit);
    s.autoFill = static_cast<int>(*p.rhythmFillEvery);
    s.level = *p.rhythmLevel;
    s.tempo = *p.rhythmTempo;
    return rhythm_.process(buffer.getWritePointer(0), buffer.getWritePointer(1), buffer.getNumSamples(), s, hostClock_);
}

bool OpenSynthProcessor::startRecording(const juce::File& folder)
{
    const float host = hostTempo_.load(std::memory_order_relaxed);
    return recorder_.start(folder, preparedSampleRate_,
                           host > 0.0f ? host : rhythm_.isRunning() ? params_->rhythmTempo->load() : params_->arpTempo->load());
}

void OpenSynthProcessor::handleMidiCC(int ccNumber, float value)
{
    // Route to editor if it exists for MIDI Learn
    if (auto* editor = dynamic_cast<OpenSynthEditor*>(getActiveEditor()))
    {
        // Editor will handle mapping and parameter updates
        juce::ignoreUnused(editor);
    }
    juce::ignoreUnused(ccNumber, value);
}

void OpenSynthProcessor::injectMidiMessage(const juce::MidiMessage& msg)
{
    const juce::SpinLock::ScopedLockType lock(midiLock_);
    uiMidiBuffer_.addEvent(msg, 0);
}

juce::AudioProcessorEditor* OpenSynthProcessor::createEditor()
{
    return new OpenSynthEditor(*this);
}

std::unique_ptr<juce::XmlElement> OpenSynthProcessor::soundToXml()
{
    auto state = apvts_.copyState();
    std::unique_ptr<juce::XmlElement> xml(state.createXml());
    xml->setAttribute("engine", engineModeName(getEngineMode()));
    xml->setAttribute("patchKind", patch_.kind == PatchInfo::Kind::Factory ? "factory"
                                 : patch_.kind == PatchInfo::Kind::User ? "user" : "none");
    xml->setAttribute("patchId", patch_.id);
    xml->setAttribute("patchName", patch_.name);
    xml->setAttribute("sample", patch_.sample);
    if (const auto zones = getZoneEdits(); zones.isNotEmpty())
        xml->setAttribute("zones", zones);
    return xml;
}

void OpenSynthProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto xml = soundToXml();
    if (const auto second = getSecondSound(); second.isNotEmpty())
        xml->setAttribute("second", second);
    if (windowWidth_ > 0)
        xml->setAttribute("windowWidth", windowWidth_);
    copyXmlToBinary(*xml, destData);
}

// Old host and .osj states predate pulse-width parameters. Insert their
// defaults before replacing the tree so a previously edited value cannot leak
// in. The same goes for the LFO waveform and target.
static juce::ValueTree stateWithNewParameterDefaults(const juce::XmlElement& xml)
{
    auto state = juce::ValueTree::fromXml(xml);
    for (const auto& [id, value] : {std::pair{"osc1PulseWidth", 0.5f}, std::pair{"osc2PulseWidth", 0.5f},
                                    std::pair{"lfo1Waveform", 0.0f}, std::pair{"lfo1Target", 0.0f},
                                    std::pair{"perfUpperLevel", 1.0f}, std::pair{"perfLowerLevel", 1.0f},
                                    std::pair{"perfLowerOctave", 0.0f}, std::pair{"rhythmOn", 0.0f},
                                    std::pair{"rhythmPattern", 0.0f}, std::pair{"rhythmVariation", 0.0f},
                                    std::pair{"rhythmKit", 0.0f}, std::pair{"rhythmLevel", 0.6f},
                                    std::pair{"rhythmTempo", 118.0f}, std::pair{"rhythmFillEvery", 0.0f}})
    {
        if (!state.getChildWithProperty("id", id).isValid())
        {
            juce::ValueTree param("PARAM");
            param.setProperty("id", id, nullptr);
            param.setProperty("value", value, nullptr);
            state.addChild(param, -1, nullptr);
        }
    }
    return state;
}

// States saved before the engine stamp existed (2.3.0 and older) play on the
// classic engine, unless they use the sample layer, which only the current
// engine has. Same rule as UserPreset::usesClassicEngine().
static EngineMode engineModeForState(const juce::XmlElement& xml)
{
    if (xml.hasAttribute("engine"))
        return engineModeFromName(xml.getStringAttribute("engine"));
    const auto* mix = xml.getChildByAttribute("id", "sampleMix");
    return mix != nullptr && mix->getDoubleAttribute("value") > 0.0 ? EngineMode::Modern
                                                                     : EngineMode::Classic220;
}

void OpenSynthProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState == nullptr || !xmlState->hasTagName(apvts_.state.getType()))
        return;

    if (getActiveEditor() == nullptr)
        windowWidth_ = xmlState->getIntAttribute("windowWidth", windowWidth_);
    setSecondSound(xmlState->getStringAttribute("second"));
    // An opened project does not start drumming by itself: the rhythm waits
    // for the host to play, or on its own for the button.
    if (wrapperType == wrapperType_Standalone)
        if (auto* on = xmlState->getChildByAttribute("id", "rhythmOn"))
            on->setAttribute("value", 0.0);
    rhythm_.waitForStart();
    soundFromXml(*xmlState);
    rhythm_.waitForStart();

    // Hosts keep their own copy of the values: have them read again.
    updateHostDisplay(ChangeDetails().withProgramChanged(true));
}

void OpenSynthProcessor::soundFromXml(juce::XmlElement& xml)
{
    auto* xmlState = &xml;
    setEngineMode(engineModeForState(*xmlState));

    PatchInfo patch;
    const auto kind = xmlState->getStringAttribute("patchKind");
    patch.kind = kind == "factory" ? PatchInfo::Kind::Factory
               : kind == "user" ? PatchInfo::Kind::User : PatchInfo::Kind::None;
    patch.id = xmlState->getStringAttribute("patchId");
    patch.name = xmlState->getStringAttribute("patchName");
    const auto sample = xmlState->getStringAttribute("sample");
    const auto zones = xmlState->getStringAttribute("zones");

    // The stamps describe the patch, they are not parameters.
    for (const auto* attribute : {"engine", "patchKind", "patchId", "patchName", "sample", "windowWidth", "zones", "second"})
        xmlState->removeAttribute(attribute);
    apvts_.replaceState(stateWithNewParameterDefaults(*xmlState));

    // The sample set belongs to the patch: load what the state was saved with.
    restoreSample(sample);
    applyZoneEdits(zones);
    patch.sample = patch_.sample;
    patch_ = patch;
    hasPatch_ = true;
}

// ── Second sound ─────────────────────────────────────────────────────────────

std::unique_ptr<OpenSynthProcessor> OpenSynthProcessor::makeSecondSound()
{
    std::unique_ptr<OpenSynthProcessor> sound(new OpenSynthProcessor(SecondSoundTag{}));
    if (preparedSampleRate_ > 0.0)
    {
        sound->setPlayConfigDetails(0, 2, preparedSampleRate_, preparedBlockSize_);
        sound->prepareToPlay(preparedSampleRate_, preparedBlockSize_);
    }
    return sound;
}

void OpenSynthProcessor::publishSecondSound(std::unique_ptr<OpenSynthProcessor> sound)
{
    const bool loaded = sound != nullptr;
    {
        const juce::SpinLock::ScopedLockType lock(secondLock_);
        std::swap(second_, sound);
        hasSecond_.store(loaded, std::memory_order_release);
    }
    // the previous sound (now in `sound`) is freed here, outside the lock

    // A sound that cannot be heard is no use: start with a split.
    if (loaded && *params_->perfSplitEnabled < 0.5f && *params_->perfLayerEnabled < 0.5f)
        if (auto* split = apvts_.getParameter("perfSplitEnabled"))
            split->setValueNotifyingHost(1.0f);
}

bool OpenSynthProcessor::loadSecondFactoryPreset(int index)
{
    auto fresh = second_ == nullptr ? makeSecondSound() : nullptr;
    if (!(fresh != nullptr ? *fresh : *second_).loadFactoryPreset(index))
        return false;
    if (fresh != nullptr)
        publishSecondSound(std::move(fresh));
    markProjectChanged();
    return true;
}

bool OpenSynthProcessor::applySecondUserPreset(const UserPreset& preset)
{
    auto fresh = second_ == nullptr ? makeSecondSound() : nullptr;
    auto first = preset; // of a preset with two sounds, its first
    first.second = {};
    if (!(fresh != nullptr ? *fresh : *second_).applyUserPreset(first))
        return false;
    if (fresh != nullptr)
        publishSecondSound(std::move(fresh));
    markProjectChanged();
    return true;
}

void OpenSynthProcessor::clearSecondSound()
{
    if (second_ == nullptr) return;
    publishSecondSound(nullptr);
    markProjectChanged();
}

juce::String OpenSynthProcessor::getSecondSound()
{
    return second_ != nullptr ? second_->soundToXml()->toString(juce::XmlElement::TextFormat().singleLine().withoutHeader())
                              : juce::String();
}

void OpenSynthProcessor::setSecondSound(const juce::String& text)
{
    auto xml = text.isNotEmpty() && !isSecond_ ? juce::parseXML(text) : nullptr;
    if (xml == nullptr || !xml->hasTagName(apvts_.state.getType()))
    {
        if (second_ != nullptr) publishSecondSound(nullptr);
        return;
    }
    auto sound = makeSecondSound();
    sound->soundFromXml(*xml);
    const juce::SpinLock::ScopedLockType lock(secondLock_);
    std::swap(second_, sound);
    hasSecond_.store(true, std::memory_order_release);
}

// How the two sounds are played together. Belongs to neither of them.
static const char* const performanceParameters[] = {
    "perfSplitPoint", "perfSplitEnabled", "perfLayerEnabled", "perfTranspose",
    "perfUpperLevel", "perfLowerLevel", "perfLowerOctave"};
// The rhythm keeps playing whatever sound is chosen.
static const char* const rhythmParameters[] = {
    "rhythmOn", "rhythmPattern", "rhythmVariation", "rhythmKit", "rhythmLevel", "rhythmTempo", "rhythmFillEvery"};

// Puts this project's performance settings into another sound's state.
void OpenSynthProcessor::keepPerformance(juce::XmlElement& sound) const
{
    std::vector<const char*> ids(std::begin(performanceParameters), std::end(performanceParameters));
    ids.insert(ids.end(), std::begin(rhythmParameters), std::end(rhythmParameters));
    for (const auto* id : ids)
    {
        auto* entry = sound.getChildByAttribute("id", id);
        if (entry == nullptr)
        {
            entry = sound.createNewChildElement("PARAM");
            entry->setAttribute("id", id);
        }
        entry->setAttribute("value", static_cast<double>(apvts_.getRawParameterValue(id)->load()));
    }
}

void OpenSynthProcessor::swapSounds()
{
    if (second_ == nullptr) return;
    auto first = soundToXml();
    auto second = second_->soundToXml();
    keepPerformance(*second);
    if (auto* tempo = second->getChildByAttribute("id", "arpTempo")) // one tempo for both
        tempo->setAttribute("value", static_cast<double>(params_->arpTempo->load()));
    soundFromXml(*second);
    second_->soundFromXml(*first);
    updateHostDisplay(ChangeDetails().withProgramChanged(true).withNonParameterStateChanged(true));
}

// ── Patch ───────────────────────────────────────────────────────────────────
OpenSynthProcessor::PatchInfo OpenSynthProcessor::getPatchInfo() const { return patch_; }

juce::String OpenSynthProcessor::getSampleSource() const { return patch_.sample; }

void OpenSynthProcessor::setSamplePlayer(std::unique_ptr<SamplePlayer> player, const juce::String& source)
{
    if (player != nullptr)
        for (size_t i = 0; i < player->getZones().size(); ++i)
            player->getZones()[i]->sourceIndex = static_cast<int>(i);
    zonesEdited_ = false;
    {
        const juce::SpinLock::ScopedLockType lock(modernLock_);
        player = synth_.swapSamplePlayer(std::move(player));
    }
    // the previous player (now in `player`) is freed here, outside the lock
    patch_.sample = source;
    sampleMissing_ = false;
}

void OpenSynthProcessor::withSamplePlayerLocked(const std::function<void(SamplePlayer*)>& fn)
{
    const juce::SpinLock::ScopedLockType lock(modernLock_);
    auto* engine = synth_.getEngine();
    fn(engine != nullptr ? engine->getSamplePlayer() : nullptr);
}

// One entry per zone that is left: [index in the loaded set, root, lowest,
// highest, velocity from, velocity to, loop].
juce::String OpenSynthProcessor::getZoneEdits()
{
    if (!zonesEdited_)
        return {};
    // No lock: zones only change on the message thread, the audio thread reads.
    juce::Array<juce::var> rows;
    const auto* player = synth_.getEngine() != nullptr ? synth_.getEngine()->getSamplePlayer() : nullptr;
    if (player != nullptr)
        for (const auto& zone : player->getZones())
            rows.add(juce::Array<juce::var>{zone->sourceIndex, zone->rootNote, zone->minNote, zone->maxNote,
                                            zone->minVelocity, zone->maxVelocity, zone->loopEnabled ? 1 : 0});
    return juce::JSON::toString(juce::var(rows), true);
}

void OpenSynthProcessor::applyZoneEdits(const juce::String& edits)
{
    if (edits.isEmpty())
        return;
    const auto parsed = juce::JSON::parse(edits);
    const auto* rows = parsed.getArray();
    if (rows == nullptr || sampleMissing_)
        return;

    withSamplePlayerLocked([this, rows](SamplePlayer* player) {
        if (player == nullptr) return;
        player->allSoundOff(); // no voice may keep pointing at a zone
        std::vector<std::unique_ptr<SampleZone>> kept;
        auto& zones = player->getZones();
        for (const auto& row : *rows)
        {
            const auto* v = row.getArray();
            if (v == nullptr || v->size() < 7) continue;
            const int index = (*v)[0];
            if (index < 0 || index >= static_cast<int>(zones.size()) || zones[static_cast<size_t>(index)] == nullptr) continue;
            auto zone = std::move(zones[static_cast<size_t>(index)]);
            zone->rootNote = juce::jlimit(0, 127, static_cast<int>((*v)[1]));
            zone->minNote = juce::jlimit(0, 127, static_cast<int>((*v)[2]));
            zone->maxNote = juce::jlimit(0, 127, static_cast<int>((*v)[3]));
            zone->minVelocity = juce::jlimit(0.0f, 1.0f, static_cast<float>((*v)[4]));
            zone->maxVelocity = juce::jlimit(0.0f, 1.0f, static_cast<float>((*v)[5]));
            zone->loopEnabled = static_cast<int>((*v)[6]) != 0;
            kept.push_back(std::move(zone));
        }
        std::swap(zones, kept);
        zonesEdited_ = true;
    });
}

void OpenSynthProcessor::restoreSample(const juce::String& source)
{
    if (synth_.getEngine() == nullptr)
        synth_.prepare(currentSampleRate(), preparedBlockSize_ > 0 ? preparedBlockSize_ : 512);

    std::unique_ptr<SamplePlayer> player;
    if (source.startsWith("factory:"))
    {
        if (const auto* preset = getFactoryPreset(findFactoryPresetIndex(source.fromFirstOccurrenceOf("factory:", false, false))))
            player = buildSamplePlayerForPreset(*preset, currentSampleRate());
    }
    else if (source.startsWith("file:"))
    {
        player = buildSamplePlayerForFile(juce::File(source.fromFirstOccurrenceOf("file:", false, false)), currentSampleRate());
    }

    const bool missing = source.isNotEmpty() && (player == nullptr || player->zoneCount() == 0);
    setSamplePlayer(std::move(player), source);
    sampleMissing_ = missing;
}

bool OpenSynthProcessor::loadFactoryPreset(int index)
{
    const auto* preset = getFactoryPreset(index);
    if (preset == nullptr)
        return false;

    // Sets the engine mode to modern and all parameters; the audio thread
    // picks the values up on its next block.
    applyPresetToAPVTS(*preset, apvts_);

    if (synth_.getEngine() == nullptr)
        synth_.prepare(currentSampleRate(), preparedBlockSize_ > 0 ? preparedBlockSize_ : 512);
    auto player = buildSamplePlayerForPreset(*preset, currentSampleRate());
    const bool hasSamples = player != nullptr;
    setSamplePlayer(std::move(player), hasSamples ? "factory:" + juce::String(preset->id) : juce::String());
    withSamplePlayerLocked([this, hasSamples](SamplePlayer* sp) {
        sampleMissing_ = hasSamples && (sp == nullptr || sp->zoneCount() == 0);
    });

    patch_.kind = PatchInfo::Kind::Factory;
    patch_.id = preset->id;
    patch_.name = preset->name;
    hasPatch_ = true;
    markProjectChanged();
    return true;
}

bool OpenSynthProcessor::loadFactoryPresetById(const juce::String& id)
{
    return loadFactoryPreset(findFactoryPresetIndex(id));
}

bool OpenSynthProcessor::applyUserPreset(const UserPreset& preset)
{
    // A preset with two sounds replaces everything. One with a single sound
    // becomes the first sound of a split or dual that is already set up.
    auto wanted = preset;
    if (preset.parameterValues.isObject())
    {
        wanted.parameterValues = preset.parameterValues.clone();
        const auto keep = [this, &wanted](const char* id) {
            if (auto* parameter = apvts_.getParameter(id))
                wanted.parameterValues.getDynamicObject()->setProperty(id, parameter->getValue());
        };
        for (const auto* id : rhythmParameters) keep(id);
        if (preset.second.isEmpty() && second_ != nullptr)
            for (const auto* id : performanceParameters) keep(id);
    }
    if (!UserPresetManager::applyPreset(wanted, apvts_))
        return false;
    if (preset.second.isNotEmpty())
        setSecondSound(preset.second);

    if (preset.sample.isNotEmpty())
    {
        if (preset.sample != patch_.sample || sampleMissing_ || zonesEdited_ || preset.zones.isNotEmpty())
            restoreSample(preset.sample);
        applyZoneEdits(preset.zones);
    }
    else if (preset.engine.isNotEmpty() || preset.usesClassicEngine())
    {
        // Saved by this version without samples, or for the classic engine,
        // which has no sample layer.
        setSamplePlayer(nullptr, {});
    }
    // else: a 2.3.0-or-older preset with a sample layer. It never said which
    // samples it wants, so whatever is loaded stays, as it did then.

    patch_.kind = PatchInfo::Kind::User;
    patch_.id = {};
    patch_.name = preset.name;
    hasPatch_ = true;
    markProjectChanged();
    return true;
}

void OpenSynthProcessor::patchSavedAs(const juce::String& name)
{
    patch_.kind = PatchInfo::Kind::User;
    patch_.id = {};
    patch_.name = name;
    hasPatch_ = true;
    markProjectChanged();
}

bool OpenSynthProcessor::loadSampleFile(const juce::File& file)
{
    if (synth_.getEngine() == nullptr)
        synth_.prepare(currentSampleRate(), preparedBlockSize_ > 0 ? preparedBlockSize_ : 512);
    auto player = buildSamplePlayerForFile(file, currentSampleRate());
    if (player == nullptr)
        return false;
    setSamplePlayer(std::move(player), "file:" + file.getFullPathName());
    markProjectChanged();
    return true;
}

void OpenSynthProcessor::clearSample()
{
    setSamplePlayer(nullptr, {});
    if (auto* mix = apvts_.getParameter("sampleMix"))
        mix->setValueNotifyingHost(0.0f);
    markProjectChanged();
}

juce::File OpenSynthProcessor::getUserPresetsDir() const
{
    auto dir = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                   .getChildFile("open-synth")
                   .getChildFile("presets");
    dir.createDirectory();
    return dir;
}

void OpenSynthProcessor::saveUserPreset(const juce::String& name, const juce::String& category)
{
    auto file = getUserPresetsDir().getChildFile(name + ".osj");
    auto state = apvts_.copyState();
    std::unique_ptr<juce::XmlElement> xml(state.createXml());
    xml->setAttribute("presetName", name);
    xml->setAttribute("presetCategory", category);
    xml->setAttribute("engine", engineModeName(getEngineMode()));
    xml->writeTo(file);
}

std::vector<juce::String> OpenSynthProcessor::getUserPresetNames() const
{
    std::vector<juce::String> names;
    auto dir = getUserPresetsDir();
    for (auto& f : dir.findChildFiles(juce::File::findFiles, false, "*.osj"))
        names.push_back(f.getFileNameWithoutExtension());
    return names;
}

bool OpenSynthProcessor::loadUserPreset(const juce::String& name)
{
    auto file = getUserPresetsDir().getChildFile(name + ".osj");
    if (!file.existsAsFile()) return false;
    auto xml = juce::XmlDocument::parse(file);
    if (xml != nullptr && xml->hasTagName(apvts_.state.getType()))
    {
        setEngineMode(engineModeForState(*xml));
        apvts_.replaceState(stateWithNewParameterDefaults(*xml));
        return true;
    }
    return false;
}

} // namespace opensynth

// ── Factory function ────────────────────────────────────────────────────────
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new opensynth::OpenSynthProcessor();
}
