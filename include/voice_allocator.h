#pragma once
#include <array>
#include "voice.h"

namespace opensynth {

/// Voice stealing priority mode.
enum class VoicePriorityMode : int {
    LAST_NOTE = 0,     // Steal the oldest note (default, natural)
    LOWEST_NOTE = 1,   // Steal the lowest note
    HIGHEST_NOTE = 2,  // Steal the highest note
    ROUND_ROBIN = 3,   // Cycle through voices evenly
    QUIETEST = 4,      // Steal the quietest voice (lowest velocity * amp level)
};

class VoiceAllocator {
public:
    static constexpr int MAX_VOICES = 128;

    VoiceAllocator();

    Voice* noteOn(int midiNote, float velocity, int partIndex = 0, int mpeChannel = -1);
    void noteOff(int midiNote, int partIndex = -1, int mpeChannel = -1);
    void allNotesOff(int partIndex = -1);
    void sustain(bool on);
    bool sustaining() const { return sustain_; }
    int activeVoiceCount() const;
    Voice* voice(int index) { return &voices_[static_cast<size_t>(index)]; }
    const Voice* voice(int index) const { return &voices_[static_cast<size_t>(index)]; }

    /// Set voice stealing priority mode.
    void setPriorityMode(VoicePriorityMode mode) { priorityMode_ = mode; }

    /// Sets the steal fade length (about 3 ms at the given rate).
    void setSampleRate(double sampleRate);
    int stealFadeSamples() const { return stealFadeSamples_; }

    /// Starts the note queued on a voice whose steal fade has finished.
    void startPendingNote(Voice& v);
    VoicePriorityMode priorityMode() const { return priorityMode_; }

private:
    std::array<Voice, MAX_VOICES> voices_;
    bool sustain_ = false;
    VoicePriorityMode priorityMode_ = VoicePriorityMode::LAST_NOTE;
    int roundRobinNext_ = 0;  // For ROUND_ROBIN mode
    uint64_t noteCounter_ = 0;
    int stealFadeSamples_ = 144;  // 3 ms at 48 kHz

    static bool stealable(const Voice& v) { return v.active && !v.hasPending; }
    static bool releasing(const Voice& v) { return stealable(v) && v.ampEnv.state() == Envelope::RELEASE; }
    Voice* firstPendingOrZero();

    int findFreeVoice() const;
    Voice* stealVoice();
    Voice* stealOldestVoice();     // LAST_NOTE: steal oldest active
    Voice* stealLowestVoice();     // LOWEST_NOTE
    Voice* stealHighestVoice();    // HIGHEST_NOTE
    Voice* stealRoundRobin();      // ROUND_ROBIN
    Voice* stealQuietestVoice();   // QUIETEST
};

} // namespace opensynth
