// Every note ends when its key goes up, whatever was changed in between.
//
//   - the arpeggiator switched on or off, sounds added, removed and swapped
//   - blocks that fall on a change of the patch
//   - the sustain pedal across engines and with samples
//   - "all notes off" reaches both parts of split and dual
//   - the arpeggiator with one key, on every pattern and octave range
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include "plugin_processor.h"
#include "preset_data.h"
#include "sample_player.h"
#include "synth_engine.h"
#include <cmath>
#include <cstdio>
#include <functional>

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

struct Player
{
    OpenSynthProcessor proc;

    explicit Player(int preset = 10)
    {
        proc.setPlayConfigDetails(0, 2, 48000.0, 256);
        proc.prepareToPlay(48000.0, 256);
        CHECK(proc.loadFactoryPreset(preset));
        shortRelease();
    }
    void shortRelease()
    {
        setParam(proc, "ampSustain", 0.8f);
        setParam(proc, "ampRelease", 20.0f);
    }
    float send(const juce::MidiMessage& message, int blocks = 4)
    {
        juce::MidiBuffer midi;
        midi.addEvent(message, 0);
        return run(blocks, midi);
    }
    float run(int blocks, juce::MidiBuffer midi = {})
    {
        float peak = 0.0f;
        juce::AudioBuffer<float> buffer(2, 256);
        for (int i = 0; i < blocks; ++i)
        {
            buffer.clear();
            proc.processBlock(buffer, midi);
            midi.clear();
            peak = buffer.getMagnitude(0, 256);
        }
        return peak;
    }
    float on(int note, int blocks = 4) { return send(juce::MidiMessage::noteOn(1, note, 0.8f), blocks); }
    float off(int note, int blocks = 4) { return send(juce::MidiMessage::noteOff(1, note), blocks); }
    float pedal(bool down) { return send(juce::MidiMessage::controllerEvent(1, 64, down ? 127 : 0)); }
    int voices() { return proc.getActiveVoiceCount(); }
    void silent(const char* what)
    {
        run(200);
        if (voices() != 0) { std::printf("FAIL: %s: %d voices keep sounding\n", what, voices()); ++g_failures; }
    }
};

int main()
{
    juce::ScopedJuceInitialiser_GUI init;
    constexpr int second = 1500;

    // ── The arpeggiator ────────────────────────────────────────────────
    {
        Player p;
        p.on(60);
        CHECK(p.voices() > 0);
        setParam(p.proc, "arpEnabled", 1.0f);
        p.run(40);
        p.off(60);
        p.silent("arpeggiator switched on while a key is down");
        p.on(60, 40);
        setParam(p.proc, "arpEnabled", 0.0f);
        p.off(60);
        p.silent("arpeggiator switched off while a key is down");
    }
    for (const bool classic : {false, true})
        for (int pattern = 0; pattern < 24; ++pattern)
            for (int octaves = 1; octaves <= 4; ++octaves)
            {
                Player p;
                if (classic) p.proc.setEngineMode(EngineMode::Classic220);
                setParam(p.proc, "arpEnabled", 1.0f);
                setParam(p.proc, "arpTempo", 300.0f);
                setParam(p.proc, "arpPattern", (float)pattern);
                setParam(p.proc, "arpOctave", (float)octaves);
                p.on(60, 60); // two keys, then one, at the shortest length
                p.on(64, 60);
                p.off(60, 60);
                p.off(64);
                p.silent("arpeggiator pattern");
            }

    // ── Two sounds ─────────────────────────────────────────────────────
    {
        // The key last belonged to a sound that is gone.
        Player p;
        CHECK(p.proc.loadSecondFactoryPreset(second)); // split at 60
        p.on(40);
        p.proc.clearSecondSound();
        p.off(40);
        p.on(40);
        CHECK(p.voices() > 0);
        CHECK(p.proc.loadSecondFactoryPreset(second));
        p.off(40);
        p.silent("sound 2 removed, key pressed again, sound 2 loaded");

        p.on(40);
        p.on(72);
        p.proc.swapSounds();
        p.off(40);
        p.off(72);
        p.shortRelease();
        p.silent("sounds swapped under two keys");

        setParam(p.proc, "perfLayerEnabled", 1.0f);
        p.pedal(true);
        p.on(50);
        p.off(50);
        CHECK(p.voices() > 0);
        CHECK(p.proc.loadSecondFactoryPreset(second + 1));
        CHECK(p.proc.loadFactoryPreset(11));
        p.shortRelease();
        p.pedal(false);
        p.silent("pedal held across two new presets");
    }
    for (const char* mode : {"perfSplitEnabled", "perfLayerEnabled"}) // without a sound 2
    {
        Player p;
        setParam(p.proc, mode, 1.0f);
        p.on(40);
        CHECK(p.voices() > 0);
        p.send(juce::MidiMessage::allNotesOff(1));
        p.silent("all notes off");
        p.on(40);
        p.send(juce::MidiMessage::allSoundOff(1));
        p.silent("all sound off");
        p.on(40);
        CHECK(p.proc.loadSecondFactoryPreset(second));
        p.off(40);
        p.silent("sound 2 loaded while a split or dual key is down");
    }

    // ── A block that falls on a change of the patch ────────────────────
    // It is silent, but its keys count.
    {
        Player p;
        p.on(60);
        p.proc.withSamplePlayerLocked([&p](SamplePlayer*) { p.off(60, 1); });
        p.silent("key let go in a block that was skipped");
        p.proc.withSamplePlayerLocked([&p](SamplePlayer*) { p.on(62, 1); p.on(64, 1); });
        p.run(4);
        CHECK(p.voices() == 2);
        p.off(62);
        p.off(64);
        p.silent("keys pressed in blocks that were skipped");
    }

    // ── The pedal ──────────────────────────────────────────────────────
    {
        // Let go while the other engine plays.
        Player p;
        p.pedal(true);
        p.send(juce::MidiMessage::pitchWheel(1, 16383));
        p.proc.setEngineMode(EngineMode::Classic220);
        p.pedal(false);
        p.send(juce::MidiMessage::pitchWheel(1, 8192));
        p.proc.setEngineMode(EngineMode::Modern);
        p.run(4);
        p.on(60);
        CHECK(std::abs(p.proc.getSynth().getEngine()->part(0).pitchBend) < 0.001f);
        p.off(60);
        p.silent("pedal let go on the 2.2.0 engine");

        p.pedal(true);
        p.on(60);
        p.send(juce::MidiMessage::controllerEvent(1, 121, 0)); // reset all controllers
        p.on(62);
        p.off(62);
        p.off(60);
        p.silent("pedal down at reset all controllers");
    }

    // ── The pedal holds samples too ────────────────────────────────────
    {
        const auto file = juce::File::createTempFile("wav");
        {
            juce::AudioBuffer<float> tone(1, 96000);
            for (int i = 0; i < tone.getNumSamples(); ++i)
                tone.setSample(0, i, 0.5f * std::sin((float)i * 0.03f));
            juce::WavAudioFormat format;
            std::unique_ptr<juce::OutputStream> out = file.createOutputStream();
            auto writer = format.createWriterFor(out, juce::AudioFormatWriterOptions{}.withSampleRate(48000.0).withNumChannels(1).withBitsPerSample(16));
            CHECK(writer != nullptr && writer->writeFromAudioSampleBuffer(tone, 0, tone.getNumSamples()));
        }
        Player p;
        CHECK(p.proc.loadSampleFile(file));
        setParam(p.proc, "sampleMix", 1.0f);
        setParam(p.proc, "sampleRelease", 5.0f);
        setParam(p.proc, "osc1Volume", 0.0f);
        setParam(p.proc, "osc2Volume", 0.0f);
        p.run(10);
        CHECK(p.on(60, 20) > 0.05f);
        CHECK(p.off(60, 20) < 0.01f);
        p.pedal(true);
        p.on(60, 10);
        CHECK(p.off(60, 20) > 0.05f);  // held by the pedal
        CHECK(p.on(60, 10) > 0.05f);   // and pressed again
        p.pedal(false);
        CHECK(p.run(10) > 0.05f);      // the key is down
        CHECK(p.off(60, 20) < 0.01f);
        p.pedal(true);
        p.on(64, 10);
        p.off(64, 10);
        p.pedal(false);
        CHECK(p.run(20) < 0.01f);
        file.deleteFile();
    }

    std::printf(g_failures == 0 ? "stuck_notes_test: OK\n" : "stuck_notes_test: %d FAILED\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
