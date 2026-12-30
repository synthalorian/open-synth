#include "classic_grid.h"
#include "../classic220/synth_engine_wrapper.h"
#include "../classic220/synth_engine.h"
#include "../classic220/wavetable_bank.h"
#include <algorithm>
#include <array>
#include <bitset>
#include <utility>

namespace opensynth {

namespace classic = opensynth_classic220;

struct ClassicGrid::State {
    static constexpr int kVoices = classic::VoiceAllocator::MAX_VOICES;

    int gridPos = 0;        // position in the current 512 samples
    bool newSegment = true; // a segment runs from a grid start or a MIDI event to the next one

    // Values of the engine that hold for a whole grid or segment
    classic::LFO lfo1, lfo2;       // before their one step per grid
    std::bitset<kVoices> counted;  // voices sounding when the segment began

    // The arpeggiator plays the steps of a whole grid at its start
    classic::Arpeggiator idleArp;  // stands in while the engine renders
    std::bitset<128> held;         // keys the arpeggiator has
    std::bitset<128> direct;       // keys pressed while it was off
    int arpAhead = 0;              // samples its clock is ahead of the audio

    struct Envelopes { classic::Envelope filter, pitch; };
    std::array<Envelopes, kVoices> ended;

    juce::MidiBuffer events; // waiting for the next piece

    void trackKeys(const juce::MidiMessage& m)
    {
        if (m.isNoteOn()) held.set((size_t) m.getNoteNumber());
        else if (m.isNoteOff()) held.reset((size_t) m.getNoteNumber());
        else if (m.isAllSoundOff() || m.isAllNotesOff() || m.isResetAllControllers()) held.reset();
    }

    // The ping-pong patterns of 2.2.0 divide by zero with one key on one
    // octave. Up plays the same single note. Returns the pattern to put back,
    // or -1.
    int avoidDivisionByZero(classic::Arpeggiator& arp) const
    {
        const int pattern = arp.pattern();
        if ((pattern != classic::Arpeggiator::PING_PONG && pattern != classic::Arpeggiator::PING_PONG_REV)
            || arp.octaveRange() != 1 || held.count() != 1)
            return -1;
        arp.setPattern(classic::Arpeggiator::UP);
        return pattern;
    }

    // One call into the engine. Continues the segment unless newSegment is set.
    void call(classic::SynthEngineWrapper& wrapper, juce::AudioBuffer<float>& piece, bool parkArp)
    {
        auto& engine = *wrapper.getEngine();
        auto& voices = engine.allocator();
        engine.part(0).lfo1 = lfo1;
        engine.part(0).lfo2 = lfo2;

        // A voice that ended inside this segment still counts for the headroom.
        // It is silent: the engine drops it again on its first sample.
        std::bitset<kVoices> before, revived;
        for (int v = 0; v < kVoices; ++v)
        {
            auto* voice = voices.voice(v);
            if (voice->active)
                before.set((size_t) v);
            else if (!newSegment && counted[(size_t) v])
            {
                ended[(size_t) v] = { voice->filterEnv, voice->pitchEnv };
                voice->active = true;
                revived.set((size_t) v);
            }
        }

        const int pattern = parkArp ? -1 : avoidDivisionByZero(engine.arpeggiator());
        if (parkArp) std::swap(engine.arpeggiator(), idleArp);
        wrapper.render(piece, events);
        if (parkArp) std::swap(engine.arpeggiator(), idleArp);
        if (pattern >= 0) engine.arpeggiator().setPattern(pattern);
        events.clear();

        for (int v = 0; v < kVoices; ++v)
        {
            auto* voice = voices.voice(v);
            if (revived[(size_t) v])
            {
                voice->filterEnv = ended[(size_t) v].filter;
                voice->pitchEnv = ended[(size_t) v].pitch;
            }
            if (newSegment)
                counted[(size_t) v] = before[(size_t) v] || voice->active;
        }
        newSegment = false;
    }
};

ClassicGrid::ClassicGrid() : s_(std::make_unique<State>()) { s_->events.ensureSize(2048); }
ClassicGrid::~ClassicGrid() = default;

void ClassicGrid::warmUp()
{
    static const bool ready = classic::getBuiltinWavetable(0) != nullptr;
    juce::ignoreUnused(ready);
}

void ClassicGrid::reset()
{
    s_->gridPos = 0;
    s_->newSegment = true;
    s_->counted.reset();
    s_->held.reset();
    s_->direct.reset();
    s_->arpAhead = 0;
    s_->events.clear();
}

void ClassicGrid::render(classic::SynthEngineWrapper& wrapper, juce::AudioBuffer<float>& buffer,
                         const juce::MidiBuffer& midi, bool parametersChanged, const std::function<void()>& push)
{
    auto& s = *s_;
    const int numSamples = buffer.getNumSamples();
    if (numSamples == 0 || wrapper.getEngine() == nullptr) return;
    auto& engine = *wrapper.getEngine();

    auto takeParameters = [&]
    {
        push();
        s.lfo1 = engine.part(0).lfo1;
        s.lfo2 = engine.part(0).lfo2;
    };
    if (parametersChanged && s.gridPos != 0)
    {
        engine.part(0).lfo1 = s.lfo1; // the step of this grid is not taken twice
        engine.part(0).lfo2 = s.lfo2;
        takeParameters();
    }

    auto renderPiece = [&](int from, int n, bool parkArp)
    {
        juce::AudioBuffer<float> piece(buffer.getArrayOfWritePointers(), buffer.getNumChannels(), from, n);
        s.call(wrapper, piece, parkArp);
        s.gridPos = (s.gridPos + n) % kBlock;
    };

    // Renders [from, to); waiting events take effect at `from`.
    auto renderSpan = [&](int from, int to)
    {
        while (from < to)
        {
            if (s.gridPos == 0)
            {
                // The engine has taken its LFO step of the last grid by now.
                takeParameters();
                s.newSegment = true;
            }
            auto& arp = engine.arpeggiator();
            if (!s.events.isEmpty())
            {
                s.newSegment = true;
                if (arp.enabled())
                {
                    // The arpeggiator has to see the event before its steps are
                    // played: one sample with the arpeggiator in place.
                    renderPiece(from, 1, false);
                    if (s.held.none()) s.arpAhead = std::max(0, s.arpAhead - 1);
                    s.newSegment = true;
                    ++from;
                    continue;
                }
            }

            const int left = kBlock - s.gridPos;
            const int n = std::min(to - from, left);
            const bool arpOn = arp.enabled();
            if (!arpOn)
                s.arpAhead = 0;
            else if (s.newSegment)
            {
                const int steps = s.held.any() ? std::max(0, left - s.arpAhead) : 0;
                const int pattern = s.avoidDivisionByZero(arp);
                arp.process((uint32_t) steps, engine.getSampleRate(), engine.allocator());
                if (pattern >= 0) arp.setPattern(pattern);
                s.arpAhead += steps;
            }
            renderPiece(from, n, arpOn);
            s.arpAhead = std::max(0, s.arpAhead - n);
            from += n;
        }
    };

    int position = 0;
    for (const auto event : midi)
    {
        if (event.numBytes > 3) continue; // SysEx: the engine has no use for it
        const int at = juce::jlimit(position, numSamples - 1, event.samplePosition);
        renderSpan(position, at);
        position = at;
        const auto message = event.getMessage();
        s.trackKeys(message);
        auto& arp = engine.arpeggiator();
        if (message.isNoteOn())
            s.direct.set((size_t) message.getNoteNumber(), !arp.enabled());
        else if (message.isNoteOff() && arp.enabled() && s.direct.test((size_t) message.getNoteNumber()))
        {
            // 2.2.0 forgets a key that was down when the arpeggiator was
            // switched on, and its note never ends.
            s.direct.reset((size_t) message.getNoteNumber());
            arp.setEnabled(false);
            engine.noteOff(message.getNoteNumber(), message.getChannel() - 1);
            arp.setEnabled(true);
            s.newSegment = true;
            continue;
        }
        s.events.addEvent(event.data, event.numBytes, 0);
    }
    renderSpan(position, numSamples);
}

} // namespace opensynth
