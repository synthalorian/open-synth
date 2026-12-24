// Plugin core tests: the processor owns the patch (preset identity, engine,
// samples) and the audio path behaves the same however the host drives it.
//
//   - a project restores the whole patch, including its samples
//   - a preset saved over a sample set brings that sample set back
//   - a MIDI event sounds at its own position inside the block
//   - blocks larger than announced, and sample rate changes, are handled
//   - an effect that is deselected is switched off
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "plugin_processor.h"
#include "preset_data.h"
#include "sample_player.h"
#include "synth_engine.h"
#include "user_preset_manager.h"
#include <cmath>
#include <cstdio>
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

static void prepare(OpenSynthProcessor& proc, double rate = 48000.0, int block = 512)
{
    proc.setPlayConfigDetails(0, 2, rate, block);
    proc.prepareToPlay(rate, block);
}

// A plain saw patch on the current engine, no samples, no effects.
static void sawPatch(OpenSynthProcessor& proc)
{
    proc.setEngineMode(EngineMode::Modern);
    setParam(proc, "osc1Waveform", 1.0f);
    setParam(proc, "osc2Volume", 0.0f);
    setParam(proc, "filterCutoff", 8000.0f);
    setParam(proc, "ampAttack", 1.0f);
    setParam(proc, "ampSustain", 0.8f);
    setParam(proc, "sampleMix", 0.0f);
    for (const char* id : {"fx1Enabled", "fx2Enabled", "fx3Enabled", "fx1Type", "fx2Type", "fx3Type", "arpEnabled", "lfo1Depth"})
        setParam(proc, id, 0.0f);
}

static std::vector<float> renderBlocks(OpenSynthProcessor& proc, int blockSize, int blocks,
                                       int noteOnBlock, int noteOnOffset, int noteOffBlock = -1, int note = 69)
{
    std::vector<float> out;
    juce::AudioBuffer<float> buffer(2, blockSize);
    for (int b = 0; b < blocks; ++b)
    {
        juce::MidiBuffer midi;
        if (b == noteOnBlock)  midi.addEvent(juce::MidiMessage::noteOn(1, note, 0.8f), noteOnOffset);
        if (b == noteOffBlock) midi.addEvent(juce::MidiMessage::noteOff(1, note), 0);
        buffer.clear();
        proc.processBlock(buffer, midi);
        for (int i = 0; i < blockSize; ++i)
            out.push_back(buffer.getSample(0, i));
    }
    return out;
}

static double rms(const std::vector<float>& v, size_t from = 0, size_t to = (size_t)-1)
{
    to = std::min(to, v.size());
    double sum = 0.0;
    for (size_t i = from; i < to; ++i) sum += (double)v[i] * v[i];
    return to > from ? std::sqrt(sum / (double)(to - from)) : 0.0;
}

static int firstSound(const std::vector<float>& v)
{
    for (size_t i = 0; i < v.size(); ++i)
        if (std::abs(v[i]) > 1.0e-6f) return (int)i;
    return -1;
}

static int upwardCrossings(const std::vector<float>& v, size_t from, size_t to)
{
    int n = 0;
    for (size_t i = from + 1; i < to && i < v.size(); ++i)
        if (v[i - 1] < 0.0f && v[i] >= 0.0f) ++n;
    return n;
}

static int zoneCount(OpenSynthProcessor& proc)
{
    auto* engine = proc.getSynth().getEngine();
    auto* player = engine ? engine->getSamplePlayer() : nullptr;
    return player ? player->zoneCount() : 0;
}

static juce::File writeTestWav(const juce::File& dir)
{
    auto file = dir.getChildFile("tone.wav");
    juce::AudioBuffer<float> tone(1, 24000);
    for (int i = 0; i < tone.getNumSamples(); ++i)
        tone.setSample(0, i, 0.5f * std::sin(2.0f * juce::MathConstants<float>::pi * 261.63f * (float)i / 48000.0f));
    juce::WavAudioFormat wav;
    if (auto stream = file.createOutputStream())
    {
        std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(stream.get(), 48000.0, 1, 16, {}, 0));
        if (writer != nullptr)
        {
            stream.release(); // the writer owns it now
            writer->writeFromAudioSampleBuffer(tone, 0, tone.getNumSamples());
        }
    }
    return file;
}

int main()
{
    juce::ScopedJuceInitialiser_GUI init;
    auto dir = juce::File::createTempFile("open-synth-patch-test");
    dir.createDirectory();
    UserPresetManager mgr(dir);
    const auto wavFile = writeTestWav(dir);
    CHECK(wavFile.existsAsFile());

    // ── Nothing loaded yet ────────────────────────────────────────────
    {
        OpenSynthProcessor proc;
        CHECK(!proc.hasPatch());
        CHECK(proc.getPatchInfo().kind == OpenSynthProcessor::PatchInfo::Kind::None);
        CHECK(proc.getSampleSource().isEmpty());
    }

    // ── Factory preset: identity lives in the processor and the project ─
    {
        OpenSynthProcessor src;
        CHECK(src.loadFactoryPreset(0));
        CHECK(!src.loadFactoryPreset(-1));
        CHECK(!src.loadFactoryPreset(getNumFactoryPresets()));
        CHECK(src.hasPatch());
        const auto patch = src.getPatchInfo();
        CHECK(patch.kind == OpenSynthProcessor::PatchInfo::Kind::Factory);
        CHECK(patch.id == getFactoryPreset(0)->id);
        CHECK(patch.name == getFactoryPreset(0)->name);
        CHECK(src.getEngineMode() == EngineMode::Modern);
        CHECK(findFactoryPresetIndex(patch.id) == 0);
        CHECK(findFactoryPresetIndex("no-such-preset") == -1);

        juce::MemoryBlock state;
        src.getStateInformation(state);

        OpenSynthProcessor dst;
        dst.setStateInformation(state.getData(), (int)state.getSize());
        CHECK(dst.hasPatch()); // so the window leaves it alone
        const auto restored = dst.getPatchInfo();
        CHECK(restored.kind == patch.kind);
        CHECK(restored.id == patch.id);
        CHECK(restored.name == patch.name);
        CHECK(dst.getEngineMode() == EngineMode::Modern);

        // every parameter comes back as saved
        const auto& a = src.getParameters().processor.getParameters();
        const auto& b = dst.getParameters().processor.getParameters();
        int moved = 0;
        for (int i = 0; i < a.size(); ++i)
            if (std::abs(a[i]->getValue() - b[i]->getValue()) > 1.0e-6f) ++moved;
        CHECK(moved == 0);

        // a second save is the same project
        juce::MemoryBlock again;
        dst.getStateInformation(again);
        CHECK(again == state);
    }

    // ── Samples are part of the project ────────────────────────────────
    {
        OpenSynthProcessor src;
        sawPatch(src);
        CHECK(!src.loadSampleFile(dir.getChildFile("missing.wav")));
        CHECK(zoneCount(src) == 0);
        CHECK(src.loadSampleFile(wavFile));
        CHECK(zoneCount(src) == 1);
        CHECK(src.getSampleSource() == "file:" + wavFile.getFullPathName());
        setParam(src, "sampleMix", 0.7f);

        juce::MemoryBlock state;
        src.getStateInformation(state);
        OpenSynthProcessor dst;
        dst.setStateInformation(state.getData(), (int)state.getSize());
        CHECK(zoneCount(dst) == 1);
        CHECK(dst.getSampleSource() == src.getSampleSource());

        // the sample layer is audible after restoring
        setParam(dst, "osc1Volume", 0.0f);
        prepare(dst);
        CHECK(zoneCount(dst) == 1); // survives prepareToPlay
        const auto audio = renderBlocks(dst, 512, 40, 0, 0, -1, 60);
        CHECK(rms(audio) > 1.0e-3);

        // a preset saved over the sample set brings it back
        CHECK(mgr.savePreset("With Sample", "Custom", {}, src.getParameters()));
        for (const auto& p : mgr.getUserPresets())
            if (p.name == "With Sample")
            {
                CHECK(p.sample == src.getSampleSource());
                CHECK(p.engine == "modern");
                OpenSynthProcessor other;
                CHECK(other.applyUserPreset(p));
                CHECK(zoneCount(other) == 1);
                CHECK(other.getPatchInfo().kind == OpenSynthProcessor::PatchInfo::Kind::User);
                CHECK(other.getPatchInfo().name == "With Sample");
            }

        // a pack-style preset (no stamp, no sample layer) lets the samples go
        {
            UserPreset plain;
            plain.name = "Plain";
            OpenSynthProcessor scratch;
            sawPatch(scratch);
            plain.parameterValues = UserPresetManager::captureParameters(scratch.getParameters().processor.getParameters());
            CHECK(dst.applyUserPreset(plain));
            CHECK(dst.getEngineMode() == EngineMode::Classic220);
            CHECK(zoneCount(dst) == 0);
            CHECK(dst.getSampleSource().isEmpty());
        }

        // clearing removes it from the patch and the project
        src.clearSample();
        CHECK(zoneCount(src) == 0);
        CHECK(src.getSampleSource().isEmpty());
        juce::MemoryBlock cleared;
        src.getStateInformation(cleared);
        dst.setStateInformation(cleared.getData(), (int)cleared.getSize());
        CHECK(zoneCount(dst) == 0);
    }

    // ── A missing sample file keeps its reference in the project ───────
    {
        const auto moved = dir.getChildFile("moved.wav");
        const auto gone = dir.getChildFile("gone.wav");
        CHECK(wavFile.copyFileTo(gone));
        OpenSynthProcessor src;
        sawPatch(src);
        CHECK(src.loadSampleFile(gone));
        juce::MemoryBlock state;
        src.getStateInformation(state);
        CHECK(gone.moveFileTo(moved));

        OpenSynthProcessor without;
        without.setStateInformation(state.getData(), (int)state.getSize());
        CHECK(without.isSampleMissing());
        CHECK(zoneCount(without) == 0);
        juce::MemoryBlock resaved;
        without.getStateInformation(resaved);

        CHECK(moved.moveFileTo(gone)); // the file is back
        OpenSynthProcessor again;
        again.setStateInformation(resaved.getData(), (int)resaved.getSize());
        CHECK(!again.isSampleMissing());
        CHECK(zoneCount(again) == 1);
    }

    // ── 2.3.0 projects: samples need the current engine, others classic ─
    {
        auto oldState = [](OpenSynthProcessor& proc)
        {
            juce::MemoryBlock block; // what 2.3.0 wrote: parameters only
            juce::AudioProcessor::copyXmlToBinary(*proc.getParameters().copyState().createXml(), block);
            return block;
        };
        OpenSynthProcessor src;
        sawPatch(src);
        const auto synthOnly = oldState(src);
        setParam(src, "sampleMix", 0.7f);
        const auto sampled = oldState(src);

        OpenSynthProcessor dst;
        dst.setStateInformation(synthOnly.getData(), (int)synthOnly.getSize());
        CHECK(dst.getEngineMode() == EngineMode::Classic220);
        dst.setStateInformation(sampled.getData(), (int)sampled.getSize());
        CHECK(dst.getEngineMode() == EngineMode::Modern);
    }

    // ── The host hears about loaded values and unsaved changes ─────────
    {
        struct Host final : juce::AudioProcessorListener
        {
            void audioProcessorParameterChanged(juce::AudioProcessor*, int, float) override {}
            void audioProcessorChanged(juce::AudioProcessor*, const ChangeDetails& d) override
            {
                values += d.programChanged ? 1 : 0;
                unsaved += d.nonParameterStateChanged ? 1 : 0;
            }
            int values = 0, unsaved = 0;
        } host;
        OpenSynthProcessor proc;
        juce::MemoryBlock block;
        proc.getStateInformation(block);
        proc.addListener(&host);
        proc.setStateInformation(block.getData(), (int)block.getSize());
        CHECK(host.values == 1 && host.unsaved == 0); // loading leaves nothing to save
        proc.markZonesEdited();
        CHECK(host.unsaved == 1);
        proc.clearSample();
        CHECK(host.unsaved == 2);
        CHECK(proc.loadFactoryPreset(3));
        CHECK(host.unsaved == 3);
        proc.removeListener(&host);
    }

    // ── Meters and scope follow the engine that is playing ─────────────
    for (const auto mode : {EngineMode::Modern, EngineMode::Classic220})
    {
        OpenSynthProcessor proc;
        sawPatch(proc);
        proc.setEngineMode(mode);
        prepare(proc);
        renderBlocks(proc, 512, 8, 0, 0);
        CHECK(proc.getActiveVoiceCount() == 1);
        const auto scope = proc.getScopeBuffer();
        CHECK(scope.size() == 1024);
        CHECK(rms(scope) > 1.0e-3);
    }

    // ── A MIDI event sounds at its own position in the block ───────────
    {
        OpenSynthProcessor proc;
        sawPatch(proc);
        prepare(proc);
        renderBlocks(proc, 512, 4, -1, 0); // settle
        const auto audio = renderBlocks(proc, 512, 2, 0, 300);
        const int start = firstSound(audio);
        std::printf("note-on at sample 300 first sounds at sample %d\n", start);
        CHECK(start >= 300 && start < 300 + 64);
    }

    // ── A block larger than announced is rendered completely ──────────
    {
        OpenSynthProcessor proc;
        sawPatch(proc);
        prepare(proc, 48000.0, 128);
        const auto audio = renderBlocks(proc, 1024, 8, 0, 0);
        bool finite = true;
        for (float s : audio) finite = finite && std::isfinite(s);
        CHECK(finite);
        CHECK(rms(audio, 0, 1024) > 1.0e-3);
        CHECK(rms(audio, 7 * 1024, 8 * 1024) > 1.0e-3);
    }

    // ── A new sample rate keeps the pitch ──────────────────────────────
    {
        OpenSynthProcessor fresh;
        sawPatch(fresh);
        prepare(fresh, 96000.0, 512);
        const auto expected = renderBlocks(fresh, 512, 200, 0, 0);

        OpenSynthProcessor changed;
        sawPatch(changed);
        prepare(changed, 48000.0, 512);
        renderBlocks(changed, 512, 10, 0, 0, 5);
        prepare(changed, 96000.0, 512);
        const auto actual = renderBlocks(changed, 512, 200, 0, 0);

        const int want = upwardCrossings(expected, 9600, 96000);
        const int got = upwardCrossings(actual, 9600, 96000);
        std::printf("A4 at 96 kHz: %d cycles in 0.9 s, after a rate change: %d\n", want, got);
        CHECK(want > 380 && want < 410);
        CHECK(std::abs(want - got) <= 2);
    }

    // ── Deselecting an effect switches it off ──────────────────────────
    {
        auto playTwoNotes = [](OpenSynthProcessor& proc, bool phaserOnFirst)
        {
            // The limiter is one stage later and takes 100 ms to recover from
            // a loud effect; leave it out to look at the effect alone.
            proc.setOutputLimiterEnabled(false);
            sawPatch(proc);
            prepare(proc);
            setParam(proc, "fx1Type", phaserOnFirst ? 4.0f : 0.0f);
            setParam(proc, "fx1Enabled", 1.0f);
            renderBlocks(proc, 512, 60, 0, 0, 30);
            setParam(proc, "fx1Type", 0.0f);
            return renderBlocks(proc, 512, 60, 0, 0, 30);
        };
        OpenSynthProcessor a, b, c;
        const auto dry = playTwoNotes(a, false);
        const auto afterPhaser = playTwoNotes(b, true);

        // what the phaser does while it is on, for scale
        c.setOutputLimiterEnabled(false);
        sawPatch(c);
        prepare(c);
        setParam(c, "fx1Type", 4.0f);
        setParam(c, "fx1Enabled", 1.0f);
        renderBlocks(c, 512, 60, 0, 0, 30);
        const auto wet = renderBlocks(c, 512, 60, 0, 0, 30);

        auto difference = [&dry](const std::vector<float>& other)
        {
            double sum = 0.0;
            for (size_t i = 0; i < dry.size(); ++i) { const double d = dry[i] - other[i]; sum += d * d; }
            return std::sqrt(sum / (double)dry.size()) / std::max(1.0e-9, rms(dry));
        };
        const double leak = difference(afterPhaser);
        const double effect = difference(wet);
        std::printf("phaser on: differs from dry by %.3f; after deselecting it: %.6f\n", effect, leak);
        CHECK(effect > 0.05);
        CHECK(leak < 1.0e-4);

        // chosen but not switched on: silent effect
        OpenSynthProcessor d;
        d.setOutputLimiterEnabled(false);
        sawPatch(d);
        prepare(d);
        setParam(d, "fx1Type", 4.0f);
        renderBlocks(d, 512, 60, 0, 0, 30);
        CHECK(difference(renderBlocks(d, 512, 60, 0, 0, 30)) < 1.0e-4);

        // the basic effects follow their knobs, and two can run together
        auto chain = [](float phaserMix, bool withDelay)
        {
            OpenSynthProcessor proc;
            sawPatch(proc);
            prepare(proc);
            setParam(proc, "fx1Type", 4.0f);
            setParam(proc, "fx1Enabled", 1.0f);
            for (const char* id : {"fx1Param0", "fx1Param1", "fx1Param2", "fx1Param3"}) setParam(proc, id, phaserMix);
            if (withDelay) { setParam(proc, "fx2Type", 2.0f); setParam(proc, "fx2Enabled", 1.0f); }
            return renderBlocks(proc, 512, 120, 0, 0, 30);
        };
        const auto low = chain(0.2f, false), high = chain(0.8f, false), both = chain(0.2f, true);
        double knob = 0.0, second = 0.0;
        for (size_t i = 0; i < low.size(); ++i)
        {
            knob = std::max(knob, (double)std::abs(low[i] - high[i]));
            second = std::max(second, (double)std::abs(low[i] - both[i]));
        }
        CHECK(knob > 1.0e-3);
        CHECK(second > 1.0e-3);
    }

    dir.deleteRecursively();
    std::printf(g_failures == 0 ? "patch_state_test: OK\n" : "patch_state_test: %d FAILED\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
