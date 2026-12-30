#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <functional>
#include <memory>

namespace opensynth_classic220 { class SynthEngineWrapper; }

namespace opensynth {

// Runs the frozen 2.2.0 engine so that it sounds the same at every host buffer
// size, without added latency.
//
// That engine does part of its work once per call: it starts notes, moves the
// arpeggiator ahead, steps the LFOs, counts voices for the headroom and takes
// over parameter values. The pack previews were made with calls of 512
// samples. This class keeps all of that on a 512-sample grid, however the host
// slices the audio, and starts each note at its own position.
class ClassicGrid {
public:
    static constexpr int kBlock = 512; // prepare the engine with this size

    ClassicGrid();
    ~ClassicGrid();

    // Makes the engine's wavetables. It would do that itself, but at the first
    // block, and it does not expect two threads. Not on the audio thread.
    static void warmUp();

    // Call when the engine is replaced.
    void reset();

    // `push` hands the current parameter values to the engine. It is called on
    // every grid start, and at once when `parametersChanged` is set.
    void render(opensynth_classic220::SynthEngineWrapper& engine, juce::AudioBuffer<float>& buffer,
                const juce::MidiBuffer& midi, bool parametersChanged, const std::function<void()>& push);

private:
    struct State;
    std::unique_ptr<State> s_;
};

} // namespace opensynth
