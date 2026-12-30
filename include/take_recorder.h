#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <atomic>
#include <memory>
#include <vector>

namespace opensynth {

// Records what is played: the sound as a 24-bit WAV file and the keys as a
// MIDI file next to it. The audio thread only copies into memory that is
// already there; a thread of its own writes to the disk.
class TakeRecorder
{
public:
    TakeRecorder();
    ~TakeRecorder();

    struct Take
    {
        juce::File audio, midi; // midi is empty when no key was played
        double seconds = 0.0;
        bool complete = true;   // false when the disk could not keep up or is full
    };

    // Message thread. Creates the folder if needed. False when the file
    // cannot be made.
    bool start(const juce::File& folder, double sampleRate, double bpm);
    // Finishes the files. Not on the audio thread.
    Take stop();

    bool isRecording() const { return recording_.load(std::memory_order_acquire); }
    double seconds() const;
    double sampleRate() const { return sampleRate_; }

    // Audio thread.
    void process(const juce::AudioBuffer<float>& audio);
    void addMidi(const juce::MidiBuffer& midi); // before process() of the same block

    static juce::File defaultFolder();

private:
    struct Event { juce::int64 time; juce::uint8 bytes[3]; juce::uint8 size; };

    juce::CriticalSection control_; // start and stop
    juce::SpinLock lock_;           // the audio thread only tries it
    juce::TimeSliceThread thread_{"Open Synth recorder"};
    class Writer;
    std::unique_ptr<Writer> writer_;
    std::vector<Event> events_;
    size_t numEvents_ = 0;
    juce::int64 eventsEnd_ = -1; // when the last room was gone, or -1
    juce::File audioFile_;
    double sampleRate_ = 48000.0, bpm_ = 120.0;
    std::atomic<juce::int64> samples_{0};
    std::atomic<bool> recording_{false}, complete_{true};

    bool writeMidi(const juce::File& file) const;
};

} // namespace opensynth
