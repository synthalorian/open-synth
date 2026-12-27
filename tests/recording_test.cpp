// Recording: the WAV file holds exactly what was heard, the MIDI file the
// keys at their times, and starting and stopping is safe while audio runs.
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include "plugin_processor.h"
#include "take_recorder.h"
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

static juce::AudioBuffer<float> readWav(const juce::File& file, double* rate = nullptr)
{
    juce::WavAudioFormat format;
    std::unique_ptr<juce::AudioFormatReader> reader(format.createReaderFor(file.createInputStream().release(), true));
    if (reader == nullptr) return {};
    if (rate != nullptr) *rate = reader->sampleRate;
    CHECK(reader->numChannels == 2 && reader->bitsPerSample == 24);
    juce::AudioBuffer<float> audio(2, (int)reader->lengthInSamples);
    reader->read(&audio, 0, audio.getNumSamples(), 0, true, true);
    return audio;
}

int main()
{
    juce::ScopedJuceInitialiser_GUI init;
    const auto folder = juce::File::createTempFile("open-synth-recording");

    // ── What was heard, and the keys ───────────────────────────────────
    {
        OpenSynthProcessor proc;
        CHECK(!proc.startRecording(folder)); // not running yet
        proc.setPlayConfigDetails(0, 2, 44100.0, 300);
        proc.prepareToPlay(44100.0, 300);
        CHECK(proc.loadFactoryPreset(200));
        CHECK(!proc.isRecording() && proc.startRecording(folder) && proc.isRecording());
        CHECK(!proc.startRecording(folder)); // one at a time

        std::vector<float> heard[2];
        for (int block = 0; block < 300; ++block)
        {
            juce::MidiBuffer midi;
            if (block == 10) midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 123);
            if (block == 100) midi.addEvent(juce::MidiMessage::noteOff(1, 60), 7);
            if (block == 150) midi.addEvent(juce::MidiMessage::noteOn(1, 64, 0.5f), 0); // held to the end
            juce::AudioBuffer<float> buffer(2, 300);
            buffer.clear();
            proc.processBlock(buffer, midi);
            for (int ch = 0; ch < 2; ++ch)
                heard[ch].insert(heard[ch].end(), buffer.getReadPointer(ch), buffer.getReadPointer(ch) + 300);
            if (block % 20 == 0) juce::Thread::sleep(1);
        }
        const auto take = proc.stopRecording();
        CHECK(!proc.isRecording() && take.complete && std::abs(take.seconds - 90000.0 / 44100.0) < 1.0e-9);

        double rate = 0.0;
        const auto audio = readWav(take.audio, &rate);
        CHECK(rate == 44100.0 && audio.getNumSamples() == 90000);
        double worst = 0.0, loudest = 0.0;
        for (int ch = 0; ch < 2 && audio.getNumSamples() == 90000; ++ch)
            for (int i = 0; i < 90000; ++i)
            {
                worst = std::max(worst, (double)std::abs(audio.getSample(ch, i) - heard[ch][(size_t)i]));
                loudest = std::max(loudest, (double)std::abs(heard[ch][(size_t)i]));
            }
        std::printf("the file is %g away from what was heard (peak %g)\n", worst, loudest);
        CHECK(loudest > 0.01 && worst < 3.0e-7); // 24 bits

        juce::MidiFile midi;
        auto stream = take.midi.createInputStream();
        CHECK(stream != nullptr && midi.readFrom(*stream) && midi.getNumTracks() == 1);
        midi.convertTimestampTicksToSeconds();
        std::vector<juce::MidiMessage> notes;
        if (midi.getNumTracks() == 1)
            for (auto* e : *midi.getTrack(0))
                if (e->message.isNoteOnOrOff()) notes.push_back(e->message);
        CHECK(notes.size() == 4);
        if (notes.size() == 4)
        {
            const auto near = [](double a, double b) { return std::abs(a - b) < 0.001; };
            CHECK(notes[0].isNoteOn() && notes[0].getNoteNumber() == 60 && near(notes[0].getTimeStamp(), 3123 / 44100.0));
            CHECK(notes[1].isNoteOff() && notes[1].getNoteNumber() == 60 && near(notes[1].getTimeStamp(), 30007 / 44100.0));
            CHECK(notes[2].isNoteOn() && notes[2].getNoteNumber() == 64 && near(notes[2].getTimeStamp(), 45000 / 44100.0));
            CHECK(notes[3].isNoteOff() && notes[3].getNoteNumber() == 64 && near(notes[3].getTimeStamp(), 90000 / 44100.0));
        }

        // Another take in the same second gets its own name, no keys no MIDI.
        CHECK(proc.startRecording(folder));
        juce::AudioBuffer<float> buffer(2, 300);
        juce::MidiBuffer none;
        proc.processBlock(buffer, none);
        proc.prepareToPlay(48000.0, 300); // another rate ends the take
        CHECK(!proc.isRecording());
        CHECK(folder.getNumberOfChildFiles(juce::File::findFiles, "*.wav") == 2);
        CHECK(folder.getNumberOfChildFiles(juce::File::findFiles, "*.mid") == 1);
    }

    // ── Nowhere to write ───────────────────────────────────────────────
    {
        const auto blocked = folder.getChildFile("a file");
        CHECK(blocked.replaceWithText("x"));
        TakeRecorder recorder;
        CHECK(!recorder.start(blocked, 48000.0, 120.0) && !recorder.isRecording());
        CHECK(recorder.stop().audio == juce::File());
    }

    // ── Starting and stopping while audio runs ─────────────────────────
    {
        TakeRecorder recorder;
        std::atomic<bool> stop{false};
        std::thread audio([&] {
            juce::AudioBuffer<float> buffer(2, 64);
            juce::MidiBuffer midi;
            midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.5f), 3);
            while (!stop.load())
            {
                recorder.addMidi(midi);
                recorder.process(buffer);
                juce::Thread::sleep(1);
            }
        });
        for (int i = 0; i < 12; ++i)
        {
            CHECK(recorder.start(folder.getChildFile("live"), 48000.0, 120.0));
            juce::Thread::sleep(15);
            const auto take = recorder.stop();
            CHECK(take.complete && readWav(take.audio).getNumSamples() == juce::roundToInt(take.seconds * 48000.0));
        }
        stop.store(true);
        audio.join();
    }

    folder.deleteRecursively();
    std::printf(g_failures == 0 ? "recording_test: OK\n" : "recording_test: %d FAILED\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
