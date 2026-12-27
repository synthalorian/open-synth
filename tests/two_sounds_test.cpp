// Split and dual with two full sounds.
//
//   - each key plays the sound it belongs to, and only that one
//   - a held key is let go where it was pressed
//   - projects and user presets keep both sounds
//   - swapping, the levels, the octave and the master volume
//   - both sounds can be changed while audio is running
#include <juce_audio_processors/juce_audio_processors.h>
#include "message_loop.h"
#include "plugin_processor.h"
#include "preset_data.h"
#include "user_preset_manager.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <thread>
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

static float getParam(OpenSynthProcessor& proc, const char* id)
{
    return proc.getParameters().getRawParameterValue(id)->load();
}

static void prepare(OpenSynthProcessor& proc)
{
    proc.setOutputLimiterEnabled(false); // so that two sounds add up exactly
    proc.setPlayConfigDetails(0, 2, 48000.0, 256);
    proc.prepareToPlay(48000.0, 256);
}

// Starts fresh, plays the notes for 0.4 s, lets go, and returns 0.6 s.
static std::vector<float> play(OpenSynthProcessor& proc, std::vector<int> notes, float velocity = 0.8f)
{
    prepare(proc);
    std::vector<float> out;
    for (int block = 0; block < 112; ++block)
    {
        juce::AudioBuffer<float> buffer(2, 256);
        buffer.clear();
        juce::MidiBuffer midi;
        for (int note : notes)
        {
            if (block == 0) midi.addEvent(juce::MidiMessage::noteOn(1, note, velocity), 40);
            if (block == 75) midi.addEvent(juce::MidiMessage::noteOff(1, note), 10);
        }
        proc.processBlock(buffer, midi);
        out.insert(out.end(), buffer.getReadPointer(0), buffer.getReadPointer(0) + 256);
    }
    return out;
}

// The same from a new instance in the same state: an engine that has played
// before starts with other oscillator phases.
static std::vector<float> playFresh(OpenSynthProcessor& proc, std::vector<int> notes)
{
    juce::MemoryBlock state;
    proc.getStateInformation(state);
    OpenSynthProcessor copy;
    copy.setStateInformation(state.getData(), (int)state.getSize());
    return play(copy, std::move(notes));
}

static double difference(const std::vector<float>& a, const std::vector<float>& b)
{
    double worst = a.size() == b.size() ? 0.0 : 1.0e9;
    for (size_t i = 0; i < std::min(a.size(), b.size()); ++i)
        worst = std::max(worst, (double)std::abs(a[i] - b[i]));
    return worst;
}

static double peak(const std::vector<float>& a)
{
    double p = 0.0;
    for (float v : a) p = std::max(p, (double)std::abs(v));
    return p;
}

// Two factory sounds without samples or random parts.
static int pickPreset(const char* category, int skip = 0)
{
    for (int i = 0; i < getNumFactoryPresets(); ++i)
    {
        const auto& p = *getFactoryPreset(i);
        if (juce::String(p.category) == category && p.sampleMix <= 0.0f && p.osc1Waveform != 4 && p.osc2Waveform != 4 && skip-- == 0)
            return i;
    }
    return 0;
}

int main()
{
    juce::ScopedJuceInitialiser_GUI init;
    const int lead = pickPreset("synth_lead"), bass = pickPreset("synth_bass", 3);

    std::vector<float> leadHigh, bassLow, bassHigh;
    float bassMaster = 0.8f, leadMaster = 0.8f;
    {
        OpenSynthProcessor a, b, c;
        CHECK(a.loadFactoryPreset(lead) && b.loadFactoryPreset(bass) && c.loadFactoryPreset(bass));
        leadMaster = getParam(a, "masterVolume");
        bassMaster = getParam(b, "masterVolume");
        leadHigh = play(a, {72});
        bassLow = play(b, {40});
        bassHigh = play(c, {72});
    }
    CHECK(peak(leadHigh) > 0.01 && peak(bassLow) > 0.01 && peak(bassHigh) > 0.01);
    const auto scaled = [](std::vector<float> v, float gain) { for (auto& x : v) x *= gain; return v; };
    const auto sum = [](std::vector<float> a, const std::vector<float>& b) { for (size_t i = 0; i < a.size(); ++i) a[i] += b[i]; return a; };
    const float master = leadMaster / 0.8f; // the master volume of the first sound moves both

    const auto setUp = [&](OpenSynthProcessor& proc) {
        CHECK(proc.loadFactoryPreset(lead));
        CHECK(!proc.hasSecondSound());
        CHECK(proc.loadSecondFactoryPreset(bass));
        CHECK(proc.hasSecondSound());
        CHECK(getParam(proc, "perfSplitEnabled") > 0.5f); // starts as a split
        CHECK(proc.getSecondPatchInfo().name == getFactoryPreset(bass)->name);
        CHECK(proc.getPatchInfo().name == getFactoryPreset(lead)->name);
    };

    // ── Split and dual ─────────────────────────────────────────────────
    {
        OpenSynthProcessor proc;
        setUp(proc);
        const double high = difference(playFresh(proc, {72}), leadHigh);
        const double low = difference(playFresh(proc, {40}), scaled(bassLow, master));
        const double both = difference(playFresh(proc, {40, 72}), sum(leadHigh, scaled(bassLow, master)));
        std::printf("split: upper key %g, lower key %g, both %g away from the sounds on their own\n", high, low, both);
        CHECK(high < 1.0e-6 && low < 1.0e-6 && both < 1.0e-6);

        setParam(proc, "perfLowerLevel", 0.5f);
        CHECK(difference(playFresh(proc, {40}), scaled(bassLow, master)) > 0.001);
        CHECK(difference(playFresh(proc, {40}), scaled(bassLow, master * 0.5f)) < 1.0e-6);
        setParam(proc, "perfLowerLevel", 1.0f);

        setParam(proc, "perfLayerEnabled", 1.0f);
        const double dual = difference(playFresh(proc, {72}), sum(leadHigh, scaled(bassHigh, master)));
        std::printf("dual: %g away from both sounds added up\n", dual);
        CHECK(dual < 1.0e-6);
        setParam(proc, "perfLayerEnabled", 0.0f);

        setParam(proc, "perfLowerOctave", 1.0f); // key 28 now plays note 40
        CHECK(difference(playFresh(proc, {28}), scaled(bassLow, master)) < 1.0e-6);
        setParam(proc, "perfLowerOctave", 0.0f);

        setParam(proc, "perfSplitEnabled", 0.0f); // neither: the first sound alone
        CHECK(difference(playFresh(proc, {72}), leadHigh) < 1.0e-6);
        setParam(proc, "perfSplitEnabled", 1.0f);

        // Swap: the bass is above the split point now, and back again.
        proc.swapSounds();
        CHECK(proc.getPatchInfo().name == getFactoryPreset(bass)->name && proc.getSecondPatchInfo().name == getFactoryPreset(lead)->name);
        CHECK(getParam(proc, "perfSplitEnabled") > 0.5f);
        CHECK(difference(playFresh(proc, {72}), bassHigh) < 1.0e-6);
        CHECK(std::abs(getParam(proc, "masterVolume") - bassMaster) < 1.0e-4f);
        proc.swapSounds();
        CHECK(difference(playFresh(proc, {40, 72}), sum(leadHigh, scaled(bassLow, master))) < 1.0e-6);

        proc.clearSecondSound();
        CHECK(!proc.hasSecondSound());
    }

    // ── A loud chord on both sounds, with drums, does not clip ─────────
    {
        OpenSynthProcessor proc;
        setUp(proc);
        setParam(proc, "perfLayerEnabled", 1.0f);
        setParam(proc, "rhythmOn", 1.0f);
        proc.setPlayConfigDetails(0, 2, 48000.0, 256);
        proc.prepareToPlay(48000.0, 256); // with the limiter, as it ships
        float loudest = 0.0f;
        for (int block = 0; block < 400; ++block)
        {
            juce::AudioBuffer<float> buffer(2, 256);
            buffer.clear();
            juce::MidiBuffer midi;
            if (block == 0) for (int note : {48, 55, 60, 64, 67, 72}) midi.addEvent(juce::MidiMessage::noteOn(1, note, 1.0f), 0);
            proc.processBlock(buffer, midi);
            loudest = std::max(loudest, buffer.getMagnitude(0, 256));
        }
        std::printf("six keys on both sounds with drums: peak %.3f\n", loudest);
        CHECK(loudest > 0.5f && loudest < 0.9999f);
    }

    // ── A held key is let go where it was pressed ──────────────────────
    {
        OpenSynthProcessor proc;
        setUp(proc);
        prepare(proc);
        const auto run = [&proc](juce::MidiBuffer midi, int blocks) {
            for (int i = 0; i < blocks; ++i)
            {
                juce::AudioBuffer<float> buffer(2, 256);
                buffer.clear();
                proc.processBlock(buffer, midi);
                midi.clear();
            }
        };
        const auto on = [](int note) { juce::MidiBuffer m; m.addEvent(juce::MidiMessage::noteOn(1, note, 0.8f), 0); return m; };
        const auto off = [](int note) { juce::MidiBuffer m; m.addEvent(juce::MidiMessage::noteOff(1, note), 0); return m; };
        run(on(50), 4);
        CHECK(proc.getActiveVoiceCount() > 0);
        setParam(proc, "perfSplitPoint", 30.0f);   // key 50 now belongs to the first sound
        setParam(proc, "perfLowerOctave", 2.0f);
        setParam(proc, "perfLayerEnabled", 1.0f);
        run(off(50), 4000);
        std::printf("voices left after letting go across a changed split: %d\n", proc.getActiveVoiceCount());
        CHECK(proc.getActiveVoiceCount() == 0);
    }

    // ── Projects and user presets keep both sounds ─────────────────────
    {
        auto dir = juce::File::createTempFile("open-synth-two-sounds");
        dir.createDirectory();
        UserPresetManager mgr(dir);

        OpenSynthProcessor src;
        setUp(src);
        setParam(src, "perfSplitPoint", 55.0f);
        setParam(src, "perfLowerLevel", 0.7f);
        const auto expected = playFresh(src, {40, 72});
        juce::MemoryBlock state;
        src.getStateInformation(state);
        CHECK(mgr.savePreset("Bass and Lead", "Custom", {}, src.getParameters()));

        OpenSynthProcessor dst;
        dst.setStateInformation(state.getData(), (int)state.getSize());
        CHECK(dst.getSecondPatchInfo().name == getFactoryPreset(bass)->name && getParam(dst, "perfSplitPoint") == 55.0f);
        CHECK(difference(play(dst, {40, 72}), expected) < 1.0e-6);

        const auto presets = mgr.getUserPresets();
        CHECK(presets.size() == 1 && presets.front().second.isNotEmpty());
        OpenSynthProcessor other;
        CHECK(other.applyUserPreset(presets.front()));
        CHECK(other.hasSecondSound() && difference(play(other, {40, 72}), expected) < 1.0e-6);

        // A preset with one sound takes the first place, the split stays.
        OpenSynthProcessor plain;
        CHECK(plain.loadFactoryPreset(lead) && mgr.savePreset("Lead", "Custom", {}, plain.getParameters()));
        const auto single = mgr.getUserPresets().back();
        CHECK(single.name == "Lead" && single.second.isEmpty());
        CHECK(other.applyUserPreset(single));
        CHECK(other.hasSecondSound() && getParam(other, "perfSplitEnabled") > 0.5f && getParam(other, "perfSplitPoint") == 55.0f);

        // A project with one sound removes the second one.
        juce::MemoryBlock one;
        plain.getStateInformation(one);
        dst.setStateInformation(one.getData(), (int)one.getSize());
        CHECK(!dst.hasSecondSound());

        // A preset without an engine mark plays on the 2.2.0 engine here too.
        auto classic = single;
        classic.engine = {};
        OpenSynthProcessor alone, pair;
        CHECK(alone.applyUserPreset(classic) && alone.getEngineMode() == EngineMode::Classic220);
        CHECK(pair.loadFactoryPreset(lead) && pair.applySecondUserPreset(classic));
        CHECK(difference(play(pair, {40}), scaled(play(alone, {40}), master)) < 1.0e-6);
        dir.deleteRecursively();
    }

    // ── Changes while audio is running ─────────────────────────────────
    {
        OpenSynthProcessor proc;
        CHECK(proc.loadFactoryPreset(lead));
        prepare(proc);
        std::atomic<bool> stop{false}, bad{false};
        std::thread audio([&] {
            juce::AudioBuffer<float> buffer(2, 256);
            for (int block = 0; !stop.load(); ++block)
            {
                juce::MidiBuffer midi;
                midi.addEvent(block % 8 < 4 ? juce::MidiMessage::noteOn(1, 40 + block % 40, 0.8f)
                                            : juce::MidiMessage::noteOff(1, 40 + (block - 4) % 40), 100);
                buffer.clear();
                proc.processBlock(buffer, midi);
                if (!std::isfinite(buffer.getMagnitude(0, 256))) bad.store(true);
            }
        });
        std::vector<std::function<void()>> steps;
        for (int i = 0; i < 4; ++i)
        {
            steps.push_back([&proc, i, bass] { CHECK(proc.loadSecondFactoryPreset(bass + i * 40)); });
            steps.push_back([&proc] { proc.swapSounds(); });
            steps.push_back([&proc] { juce::MemoryBlock s; proc.getStateInformation(s); proc.setStateInformation(s.getData(), (int)s.getSize()); });
            steps.push_back([&proc] { proc.clearSecondSound(); });
        }
        CHECK(runSteps(std::move(steps), 30));
        stop.store(true);
        audio.join();
        CHECK(!bad.load());
    }

    std::printf(g_failures == 0 ? "two_sounds_test: OK\n" : "two_sounds_test: %d FAILED\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
