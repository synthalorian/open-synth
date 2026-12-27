// Engine mode tests: which sound engine a patch plays on, and that the choice
// survives saving and restoring.
//
//   - a fresh instance and factory presets use the current engine
//   - presets and host states without an engine stamp (2.3.0 and older, the
//     preset packs) use the frozen 2.2.0 engine
//   - saving stamps the preset / state with the engine it was heard on
//   - loading a classic preset starts from a clean engine: nothing of the
//     preset before it (an effect left switched on) leaks into the sound
#include <juce_audio_processors/juce_audio_processors.h>
#include "plugin_processor.h"
#include "preset_library_full.h"
#include "preset_data.h"
#include "user_preset_manager.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace opensynth;

static int g_failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                               \
        }                                                               \
    } while (0)

static void setParam(OpenSynthProcessor& proc, const char* id, float plainValue)
{
    auto* p = proc.getParameters().getParameter(id);
    if (p == nullptr) { std::printf("FAIL: no parameter %s\n", id); ++g_failures; return; }
    p->setValueNotifyingHost(p->convertTo0to1(plainValue));
}

// One second: a note held for half of it, then its release.
static std::vector<float> renderNote(OpenSynthProcessor& proc)
{
    const int block = 512;
    const int blocks = 94;
    std::vector<float> out;
    out.reserve((size_t)(block * blocks));
    juce::AudioBuffer<float> buffer(2, block);
    for (int b = 0; b < blocks; ++b)
    {
        juce::MidiBuffer midi;
        if (b == 0)  midi.addEvent(juce::MidiMessage::noteOn(1, 48, 0.8f), 0);
        if (b == 47) midi.addEvent(juce::MidiMessage::noteOff(1, 48), 0);
        buffer.clear();
        proc.processBlock(buffer, midi);
        for (int i = 0; i < block; ++i)
            out.push_back(buffer.getSample(0, i));
    }
    return out;
}

static void prepare(OpenSynthProcessor& proc)
{
    proc.setPlayConfigDetails(0, 2, 48000.0, 512);
    proc.prepareToPlay(48000.0, 512);
}

static double rms(const std::vector<float>& v)
{
    double sum = 0.0;
    for (float s : v) sum += (double)s * s;
    return v.empty() ? 0.0 : std::sqrt(sum / (double)v.size());
}

static double maxDifference(const std::vector<float>& a, const std::vector<float>& b)
{
    if (a.size() != b.size()) return 1.0e9;
    double worst = 0.0;
    for (size_t i = 0; i < a.size(); ++i)
        worst = std::max(worst, (double)std::abs(a[i] - b[i]));
    return worst;
}

// A dry saw bass and the same bass through the phaser, as unstamped presets.
static UserPreset unstampedPreset(OpenSynthProcessor& scratch, const juce::String& name, bool phaser)
{
    setParam(scratch, "osc1Waveform", 1.0f);
    setParam(scratch, "osc2Volume", 0.0f);
    setParam(scratch, "filterCutoff", 2500.0f);
    setParam(scratch, "ampSustain", 0.8f);
    setParam(scratch, "sampleMix", 0.0f);
    setParam(scratch, "fx1Enabled", phaser ? 1.0f : 0.0f);
    setParam(scratch, "fx1Type", phaser ? 4.0f : 0.0f);

    UserPreset preset;
    preset.name = name;
    preset.category = "Test";
    preset.parameterValues = UserPresetManager::captureParameters(scratch.getParameters().processor.getParameters());
    return preset; // no engine stamp, like a pack preset
}

int main()
{
    juce::ScopedJuceInitialiser_GUI init;
    auto dir = juce::File::createTempFile("open-synth-engine-mode-test");
    dir.createDirectory();
    UserPresetManager mgr(dir);

    // ── Names ────────────────────────────────────────────────────────
    CHECK(engineModeFromName("modern") == EngineMode::Modern);
    CHECK(engineModeFromName("classic220") == EngineMode::Classic220);
    CHECK(engineModeFromName("") == EngineMode::Classic220);
    CHECK(engineModeFromName(engineModeName(EngineMode::Modern)) == EngineMode::Modern);
    CHECK(engineModeFromName(engineModeName(EngineMode::Classic220)) == EngineMode::Classic220);

    // ── Fresh instance is modern; unstamped preset selects classic ────
    OpenSynthProcessor scratch;
    CHECK(scratch.getEngineMode() == EngineMode::Modern);
    const auto dry = unstampedPreset(scratch, "Dry Bass", false);
    const auto wet = unstampedPreset(scratch, "Phaser Bass", true);
    CHECK(scratch.getEngineMode() == EngineMode::Modern);

    {
        OpenSynthProcessor proc;
        CHECK(mgr.loadPreset(dry, proc.getParameters()));
        CHECK(proc.getEngineMode() == EngineMode::Classic220);

        // Saving keeps the engine the preset was heard on
        CHECK(mgr.savePreset("Dry Bass Copy", "Custom", {}, proc.getParameters()));
        bool found = false;
        for (const auto& p : mgr.getUserPresets())
            if (p.name == "Dry Bass Copy") { found = true; CHECK(p.engine == "classic220"); }
        CHECK(found);

        // A factory preset moves the instance back to the current engine
        applyPresetToAPVTS(kFullPresets[0], proc.getParameters());
        CHECK(proc.getEngineMode() == EngineMode::Modern);
        CHECK(mgr.savePreset("Factory Copy", "Custom", {}, proc.getParameters()));
        for (const auto& p : mgr.getUserPresets())
            if (p.name == "Factory Copy")
            {
                CHECK(p.engine == "modern");
                OpenSynthProcessor other;
                mgr.loadPreset(dry, other.getParameters());
                CHECK(mgr.loadPreset(p, other.getParameters()));
                CHECK(other.getEngineMode() == EngineMode::Modern);
            }
    }

    // ── Host state keeps the engine; a state without a stamp is classic ─
    {
        OpenSynthProcessor src;
        juce::MemoryBlock modernState;
        src.getStateInformation(modernState);

        mgr.loadPreset(dry, src.getParameters());
        juce::MemoryBlock classicState;
        src.getStateInformation(classicState);

        OpenSynthProcessor a;
        a.setStateInformation(classicState.getData(), (int)classicState.getSize());
        CHECK(a.getEngineMode() == EngineMode::Classic220);
        a.setStateInformation(modernState.getData(), (int)modernState.getSize());
        CHECK(a.getEngineMode() == EngineMode::Modern);

        // What 2.3.0 and older wrote: the parameter tree only
        auto xml = src.getParameters().copyState().createXml();
        CHECK(!xml->hasAttribute("engine"));
        juce::MemoryBlock oldState;
        juce::AudioProcessor::copyXmlToBinary(*xml, oldState);
        OpenSynthProcessor b;
        b.setStateInformation(oldState.getData(), (int)oldState.getSize());
        CHECK(b.getEngineMode() == EngineMode::Classic220);
    }

    // ── Classic renders sound, repeatably, and differently from modern ─
    std::vector<float> dryFresh;
    {
        OpenSynthProcessor proc;
        mgr.loadPreset(dry, proc.getParameters());
        prepare(proc);
        dryFresh = renderNote(proc);
        CHECK(rms(dryFresh) > 1.0e-3);

        OpenSynthProcessor again;
        mgr.loadPreset(dry, again.getParameters());
        prepare(again);
        CHECK(maxDifference(dryFresh, renderNote(again)) == 0.0);
    }

    // ── No leak from the preset before: phaser preset, then the dry one ─
    {
        OpenSynthProcessor proc;
        prepare(proc);
        mgr.loadPreset(wet, proc.getParameters());
        const auto wetRender = renderNote(proc);
        CHECK(rms(wetRender) > 1.0e-3);
        CHECK(maxDifference(wetRender, dryFresh) > 1.0e-3); // the phaser is audible

        mgr.loadPreset(dry, proc.getParameters());
        const auto dryAfterWet = renderNote(proc);
        const double diff = maxDifference(dryAfterWet, dryFresh);
        std::printf("dry after phaser vs fresh: max difference %g\n", diff);
        CHECK(diff == 0.0);
    }

    // ── Switching engines while prepared keeps both usable ────────────
    {
        OpenSynthProcessor proc;
        prepare(proc);
        applyPresetToAPVTS(kFullPresets[0], proc.getParameters());
        setParam(proc, "sampleMix", 0.0f);
        const auto modern = renderNote(proc);
        for (float s : modern) if (!std::isfinite(s)) { CHECK(false); break; }

        mgr.loadPreset(dry, proc.getParameters());
        CHECK(maxDifference(renderNote(proc), dryFresh) == 0.0);

        proc.setEngineMode(EngineMode::Modern);
        const auto back = renderNote(proc);
        for (float s : back) if (!std::isfinite(s)) { CHECK(false); break; }
    }

    // ── Classic timing does not depend on the host's buffer size ───────
    for (const bool arpeggio : {false, true})
    {
        const auto play = [&](std::vector<int> blocks) {
            OpenSynthProcessor proc;
            mgr.loadPreset(dry, proc.getParameters());
            if (arpeggio) { setParam(proc, "arpEnabled", 1.0f); setParam(proc, "arpTempo", 137.0f); }
            const int largest = *std::max_element(blocks.begin(), blocks.end());
            proc.setPlayConfigDetails(0, 2, 48000.0, largest);
            proc.prepareToPlay(48000.0, largest);
            const std::vector<std::pair<int, juce::MidiMessage>> notes {
                {700, juce::MidiMessage::noteOn(1, 45, 0.8f)}, {9001, juce::MidiMessage::noteOn(1, 52, 0.7f)},
                {23456, juce::MidiMessage::noteOff(1, 45)}, {30011, juce::MidiMessage::noteOff(1, 52)},
                {33333, juce::MidiMessage::noteOn(1, 40, 0.9f)}};
            std::vector<float> out;
            for (size_t b = 0; (int)out.size() < 48000; ++b)
            {
                const int pos = (int)out.size(), n = std::min(blocks[b % blocks.size()], 48000 - pos);
                juce::AudioBuffer<float> buffer(2, n);
                buffer.clear();
                juce::MidiBuffer midi;
                for (const auto& [at, message] : notes)
                    if (at >= pos && at < pos + n) midi.addEvent(message, at - pos);
                proc.processBlock(buffer, midi);
                out.insert(out.end(), buffer.getReadPointer(0), buffer.getReadPointer(0) + n);
            }
            return out;
        };
        const auto reference = play({512});
        CHECK(rms(reference) > 1.0e-3);
        for (const auto& blocks : std::vector<std::vector<int>>{{1}, {32}, {441}, {1024}, {4096}, {17, 960, 3, 512, 2000}})
        {
            const double diff = maxDifference(reference, play(blocks));
            std::printf("classic%s, blocks of %d vs 512: max difference %g\n", arpeggio ? " arpeggio" : "", blocks.front(), diff);
            CHECK(diff < 1.0e-6);
        }
        if (!arpeggio)
        {
            int first = 0;
            while (first < (int)reference.size() && reference[(size_t)first] == 0.0f) ++first;
            std::printf("classic: note sent at 700, first sound at %d\n", first);
            CHECK(first >= 700 && first < 710);
        }
    }

    CHECK(mgr.hasPreset("Dry Bass Copy") && !mgr.hasPreset("No Such Preset"));

    dir.deleteRecursively();
    std::printf(g_failures == 0 ? "engine_mode_test: OK\n" : "engine_mode_test: %d FAILED\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
