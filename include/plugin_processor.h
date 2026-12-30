#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include "synth_engine_wrapper.h"
#include "waveform_display.h"
#include "engine_mode.h"
#include "user_preset_manager.h"
#include <functional>
#include <atomic>
#include <memory>

#include "classic_grid.h"
#include "take_recorder.h"
#include "rhythm_machine.h"
#include <array>

namespace opensynth_classic220 { class SynthEngineWrapper; }

namespace opensynth {

class SamplePlayer;

class OpenSynthProcessor : public juce::AudioProcessor, public EngineModeHost,
                           private juce::AudioProcessorValueTreeState::Listener,
                           private juce::Timer {
public:
    OpenSynthProcessor();
    ~OpenSynthProcessor() override;

    // Call from the message thread. Selecting Classic220 always starts from a
    // fresh classic engine, so nothing of the previous patch (effects left
    // switched on, held notes) carries into the next one.
    void setEngineMode(EngineMode mode) override;
    EngineMode getEngineMode() const override { return static_cast<EngineMode>(engineMode_.load(std::memory_order_acquire)); }

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Open Synth"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    // ── Patch: what is loaded, beyond the parameter values ─────────────
    // The processor owns this (not the window), so it is saved with the
    // project and is the same whether or not the window was ever opened.
    struct PatchInfo {
        enum class Kind { None, Factory, User };
        Kind kind = Kind::None;
        juce::String id;      // factory preset id
        juce::String name;    // shown in the window
        juce::String sample;  // "factory:<id>", "file:<path>" or empty
    };
    PatchInfo getPatchInfo() const;
    // The sound as it is now has been stored as a user preset.
    void patchSavedAs(const juce::String& name);
    // True once a preset was loaded or a saved state was restored. The window
    // only loads a start-up preset while this is false.
    bool hasPatch() const { return hasPatch_; }

    // All message thread only.
    bool loadFactoryPreset(int index);
    bool loadFactoryPresetById(const juce::String& id);
    bool applyUserPreset(const UserPreset& preset);
    bool loadSampleFile(const juce::File& file);
    void clearSample();

    // ── Rhythm ────────────────────────────────────────────────────────
    RhythmMachine& getRhythmMachine() { return rhythm_; }

    // ── Recording ─────────────────────────────────────────────────────
    // Records the output and the keys until stopped, with the window open or
    // not. Message thread only.
    bool startRecording(const juce::File& folder = TakeRecorder::defaultFolder());
    TakeRecorder::Take stopRecording() { return recorder_.stop(); }
    bool isRecording() const { return recorder_.isRecording(); }
    double getRecordedSeconds() const { return recorder_.seconds(); }

    // ── Second sound (split and dual) ─────────────────────────────────
    // A complete sound of its own: engine, effects, samples, arpeggiator.
    // With one loaded, Split plays it below the split point and Layer plays
    // it together with the first sound. Without one, both work as before:
    // a fixed bass, and a detuned copy. Message thread only.
    bool loadSecondFactoryPreset(int index);
    bool applySecondUserPreset(const UserPreset& preset);
    void clearSecondSound();
    void swapSounds();
    bool hasSecondSound() const { return second_ != nullptr; }
    PatchInfo getSecondPatchInfo() const { return second_ != nullptr ? second_->getPatchInfo() : PatchInfo{}; }
    juce::String getSecondSound() override;
    juce::String getSampleSource() const override;
    // Zone editor changes as text, saved with presets and projects.
    juce::String getZoneEdits() override;
    void markZonesEdited() { zonesEdited_ = true; markProjectChanged(); }
    // True when the patch names a sample set that could not be loaded. The
    // reference is kept, so the project still finds it once it is back.
    bool isSampleMissing() const { return sampleMissing_; }

    // Something that is saved with the project but is no parameter changed: the
    // host has to know that there is something to save.
    void markProjectChanged() { updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true)); }

    // Window width, kept with the project. 0 until a window was shown.
    int getWindowWidth() const { return windowWidth_; }
    void setWindowWidth(int width) { windowWidth_ = width; }

    // Meters for the window, from whichever engine is playing.
    int getActiveVoiceCount() const { return meterVoices_.load(std::memory_order_relaxed); }
    float getCpuLoad() const { return meterCpu_.load(std::memory_order_relaxed); }
    std::vector<float> getScopeBuffer() const; // last block, interleaved stereo

    // Run something that changes the sample player's zones while the audio
    // thread is kept out of the current engine.
    void withSamplePlayerLocked(const std::function<void(SamplePlayer*)>& fn);

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    // User preset management
    juce::File getUserPresetsDir() const;
    void saveUserPreset(const juce::String& name, const juce::String& category);
    std::vector<juce::String> getUserPresetNames() const;
    bool loadUserPreset(const juce::String& name);

    // Parameter access for editor
    juce::AudioProcessorValueTreeState& getParameters() { return apvts_; }
    SynthEngineWrapper& getSynth() { return synth_; }

    // Undo manager access
    juce::UndoManager& getUndoManager() { return undoManager_; }

    void handleMidiCC(int ccNumber, float value);

    // Offline measurement (preset_render_gate) reads the signal before the
    // output safety limiter so hot presets are not masked by it.
    // The effect that is in the current engine's slot (1-3) right now.
    int getLoadedEffectType(int slot) const { return synth_.getFxType(slot); }
    void setOutputLimiterEnabled(bool enabled) { limiterEnabled_ = enabled; }

    // Inject MIDI from on-screen keyboard or other UI sources
    void injectMidiMessage(const juce::MidiMessage& msg);

    // Waveform display — set by editor, read by processor (atomic-safe)
    // The window must pass nullptr before its display goes away.
    void setWaveformDisplay(WaveformDisplay* display)
    {
        const juce::SpinLock::ScopedLockType lock(waveformLock_);
        waveformDisplay_ = display;
    }

    // Phrase sampler — load a stereo buffer for one-shot playback
    struct PhraseSample {
        juce::AudioBuffer<float> buffer;
        std::atomic<int> playPosition{0};
        std::atomic<bool> playing{false};
        std::atomic<bool> looping{false};
        std::atomic<float> volume{0.8f};
        double sampleRate = 48000.0;
        // Held by the message thread while it swaps in a new buffer. The audio
        // thread only try-locks it and skips the phrase mix for that block.
        juce::SpinLock lock;

        void stop() { playing.store(false, std::memory_order_release); playPosition.store(0, std::memory_order_release); }
        void start() { playPosition.store(0, std::memory_order_release); playing.store(true, std::memory_order_release); }
        int getNumSamples() const { return buffer.getNumSamples(); }
    };

    PhraseSample phraseSample;

    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

private:
    // The second sound is a processor without a window, driven by this one.
    struct SecondSoundTag {};
    explicit OpenSynthProcessor(SecondSoundTag) : OpenSynthProcessor() { isSecond_ = true; }
    bool isSecond_ = false;
    float tempo_ = 0.0f; // of the arpeggiator when it follows the rhythm or the first sound
    std::unique_ptr<OpenSynthProcessor> second_; // replaced under secondLock_
    juce::SpinLock secondLock_;
    std::atomic<bool> hasSecond_{false};
    juce::AudioBuffer<float> secondBuffer_;
    juce::MidiBuffer firstMidi_, secondMidi_;
    // Keys of blocks that a swap has made silent: they are played with the next.
    juce::MidiBuffer lateMidi_, lateScratch_;
    bool secondMidiLate_ = false;
    void moveToStart(juce::MidiBuffer& events);
    struct Route { juce::uint8 sounds = 0, note = 0; };
    std::array<std::array<Route, 128>, 16> routes_{}; // where each held key went; audio thread only
    float firstGain_ = -1.0f, secondGain_ = -1.0f; // of the last block, below 0: none yet
    std::unique_ptr<OpenSynthProcessor> makeSecondSound();
    void publishSecondSound(std::unique_ptr<OpenSynthProcessor> sound);
    void setSecondSound(const juce::String& text);
    void routeMidi(const juce::MidiBuffer& midi, bool two);
    std::unique_ptr<juce::XmlElement> soundToXml();
    void soundFromXml(juce::XmlElement& xml);
    void keepPerformance(juce::XmlElement& sound) const;

    TakeRecorder recorder_;
    RhythmMachine rhythm_;
    RhythmMachine::Host hostClock_; // of this block
    std::atomic<float> hostTempo_{0.0f}; // 0 while it does not play
    bool addRhythm(juce::AudioBuffer<float>& buffer);

    juce::UndoManager undoManager_;
    juce::AudioProcessorValueTreeState apvts_;
    SynthEngineWrapper synth_;

    // Effects are built on the message thread and swapped in, because building
    // one allocates. Host automation arrives on the audio thread: the timer
    // picks that up.
    void parameterChanged(const juce::String& parameterID, float newValue) override;
    void timerCallback() override;
    void updateEffectTypes();
    juce::CriticalSection effectBuildLock_;
    std::atomic<bool> effectTypesPending_{false};

    void applyZoneEdits(const juce::String& edits);
    bool zonesEdited_ = false;

    // Frozen 2.2.0 engine. Replaced as a whole from the message thread; the
    // audio thread only try-locks and plays silence for a block that collides.
    std::unique_ptr<opensynth_classic220::SynthEngineWrapper> classic_;
    juce::SpinLock classicLock_;
    std::atomic<int> engineMode_{0};
    std::atomic<bool> modernNeedsNotesOff_{false};
    std::atomic<bool> limiterNeedsReset_{false};
    double preparedSampleRate_ = 0.0;
    int preparedBlockSize_ = 0;
    void rebuildClassicEngine();
    ClassicGrid classicGrid_; // guarded by classicLock_

    // Raw parameter values, looked up once.
    struct Params;
    std::unique_ptr<Params> params_;
    template <typename Wrapper> void pushCommonParameters(Wrapper& w);

    juce::dsp::Limiter<float> outputLimiter_;
    bool limiterEnabled_ = true;

    // Current engine: the audio thread try-locks this for every block; the
    // message thread holds it only to swap the sample player.
    juce::SpinLock modernLock_;
    PatchInfo patch_;
    bool hasPatch_ = false;
    bool sampleMissing_ = false;
    int windowWidth_ = 0;

    std::atomic<int> meterVoices_{0};
    std::atomic<float> meterCpu_{0.0f};
    std::vector<float> scopeBuffer_;
    int scopeFrames_ = 0;
    mutable juce::SpinLock scopeLock_;
    void updateMeters(const juce::AudioBuffer<float>& buffer, int voices, float cpu);
    void setSamplePlayer(std::unique_ptr<SamplePlayer> player, const juce::String& source);
    void restoreSample(const juce::String& source);
    double currentSampleRate() const { return preparedSampleRate_ > 0.0 ? preparedSampleRate_ : 48000.0; }

    // MIDI from the on-screen keyboard and the window's MIDI input. The
    // audio thread never waits for it: a busy queue is read on the next block.
    juce::MidiBuffer uiMidiBuffer_;
    juce::SpinLock midiLock_;

    // Waveform scope (set by editor, lock-free read in processBlock)
    WaveformDisplay* waveformDisplay_ = nullptr;
    juce::SpinLock waveformLock_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OpenSynthProcessor)
};

} // namespace opensynth
