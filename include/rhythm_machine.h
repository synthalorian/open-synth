#pragma once
#include "drum_synth.h"
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace opensynth {

// One drum pattern set: two variations and two fills.
struct Rhythm
{
    struct Hit { int step; int note; float velocity; };
    struct Part { int steps = 0; std::vector<Hit> hits; }; // hits sorted by step

    const char* name;
    const char* category;
    int beats;        // per bar
    int stepsPerBeat; // 4: sixteenths, 3: triplets
    float tempo;      // what it was written for
    float swing;      // how late every second sixteenth is, 0..1 of half a step
    Part a, b, fill1, fill2; // a and b: one bar or two; fills: one bar

    int stepsPerBar() const { return beats * stepsPerBeat; }
};

const std::vector<Rhythm>& getRhythms(); // built on first use: not on the audio thread
constexpr int kNumDrumKits = 18;
const char* getDrumKitName(int index);

// Plays the rhythms on a drum kit, each hit at its own sample. Follows the
// host's position while the host plays, and runs on its own otherwise.
class RhythmMachine
{
public:
    struct Settings
    {
        bool on = false;
        int rhythm = 0, variation = 0, kit = 0;
        int autoFill = 0; // a fill every so many bars, 0 for never
        float level = 0.8f, tempo = 120.0f;
    };
    struct Host { bool playing = false; double beat = 0.0, bpm = 120.0; };

    RhythmMachine();
    void prepare(double sampleRate);

    // Audio thread. Adds the drums to the buffers; returns whether there were any.
    bool process(float* left, float* right, int numSamples, const Settings& settings, const Host& host);

    // Any thread: play a fill now, up to the next bar.
    void requestFill() { fillRequested_.store(true, std::memory_order_release); }
    // Any thread: a rhythm that waits for the host starts on its own.
    void startNow() { start_.store(true, std::memory_order_release); }
    // Any thread: settings that were just loaded from a project do not start
    // the rhythm by themselves. It waits for the host, or for a new start.
    void waitForStart() { wait_.store(true, std::memory_order_release); }

    bool isRunning() const { return running_.load(std::memory_order_relaxed); }
    int currentBeat() const { return beat_.load(std::memory_order_relaxed); } // in the bar
    bool isFilling() const { return filling_.load(std::memory_order_relaxed); }

private:
    std::unique_ptr<DrumKit> kit_;
    std::vector<float> scratchLeft_, scratchRight_;
    double sampleRate_ = 48000.0;

    bool wasOn_ = false, wasHostPlaying_ = false, freeRun_ = false;
    int rhythm_ = 0, variation_ = 0, fillNumber_ = 0;
    bool crashNext_ = false;
    double origin_ = 0.0;   // the beat of step 0
    double position_ = 0.0; // the beat expected at the start of the next block
    int64_t step_ = 0;      // next to play
    // On its own the position is counted in samples from a beat, which gives
    // the same result however the audio is cut into blocks.
    double base_ = 0.0, baseTempo_ = 0.0;
    int64_t samples_ = 0;

    std::atomic<bool> fillRequested_{false}, wait_{false}, start_{false}, running_{false}, filling_{false};
    std::atomic<int> beat_{0};

    bool renderKit(float* left, float* right, int from, int to);
    void goTo(double beat);
    void playStep(const Settings& settings);
    double timeOf(int64_t step) const;
};

} // namespace opensynth
