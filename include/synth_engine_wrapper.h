#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <vector>
#include <memory>

// Forward declarations for our existing C++ engine
namespace opensynth {
class SynthEngine;
class FxProcessor;
class SamplePlayer;
}

namespace opensynth {

/// Bridges the existing OpenSynth C++ engine to JUCE's audio pipeline.
/// Owns a SynthEngine instance and feeds it MIDI + pulls audio blocks.
class SynthEngineWrapper {
public:
    SynthEngineWrapper();
    ~SynthEngineWrapper();

    void prepare(double sampleRate, int maxBlockSize);
    void render(juce::AudioBuffer<float>& output, const juce::MidiBuffer& midi);
    void reset();

    // Put a sample player (or none) into the engine and get the previous one
    // back. The caller must keep the audio thread out while this runs.
    std::unique_ptr<SamplePlayer> swapSamplePlayer(std::unique_ptr<SamplePlayer> player);

    // Parameter setters (called from editor -> processor -> here)
    void setOsc1Waveform(int w);
    void setOsc1Octave(int oct);
    void setOsc1Detune(float cents);
    void setOsc1Volume(float vol);
    void setOsc1PulseWidth(float pw);

    void setOsc2Waveform(int w);
    void setOsc2Octave(int oct);
    void setOsc2Detune(float cents);
    void setOsc2Volume(float vol);
    void setOsc2PulseWidth(float pw);
    void setOscMix(float mix);

    void setFilterCutoff(float hz);
    void setFilterResonance(float q);
    void setFilterEnvAmount(float amt);
    void setFilterDrive(float d);

    void setAmpAttack(float ms);
    void setAmpDecay(float ms);
    void setAmpSustain(float level);
    void setAmpRelease(float ms);

    void setFilterAttack(float ms);
    void setFilterDecay(float ms);
    void setFilterSustain(float level);
    void setFilterRelease(float ms);

    void setLfo1Rate(float hz);
    void setLfo1Depth(float d);
    void setLfo1Waveform(int waveform); // 0-6, see LFO::Waveform
    void setLfo1Target(int target);     // 0=none, 1=pitch, 2=filter, 3=amp

    void setMasterVolume(float vol);

    void setFxEnabled(int slot, bool e);
    void setFxType(int slot, int type); // allocates: not for the audio thread
    // The same in two steps: build an effect anywhere, then swap it in while
    // the audio thread is held off. The previous one comes back to be freed.
    int getFxType(int slot) const;
    std::unique_ptr<FxProcessor> buildFx(int type);
    std::unique_ptr<FxProcessor> exchangeFx(int slot, std::unique_ptr<FxProcessor> fx);
    void setFxParam(int slot, int param, float value);

    // Arpeggiator
    void setArpEnabled(bool e);
    void setArpPattern(int p);
    void setArpTempo(float bpm);
    void setArpGate(float g);

    // Performance mode (split / layer / transpose)
    void setSplitEnabled(bool e);
    void setSplitPoint(int note);
    void setLayerEnabled(bool e);
    void setTranspose(int semitones);
    void setArpSwing(float s);
    void setArpOctaveRange(int o);

    // Instrument realism
    void setRealismBodyType(int t);
    void setRealismBodyMix(float m);
    void setRealismClickMix(float m);
    void setRealismSympatheticMix(float m);
    void setRealismAttackCurve(int c);
    void setRealismBrightnessSens(float s);

    // MPE
    void setMpeEnabled(bool e);
    void setMpeZone(int z);
    void setMpeBendRange(float semitones);

    int getActiveVoiceCount() const;
    float getCpuLoad() const;

    // Engine access (for sample player configuration)
    SynthEngine* getEngine() const { return engine_.get(); }

private:
    std::unique_ptr<SynthEngine> engine_;
    std::vector<float> tempBuffer_;
    bool fxSlotEnabled_[4] = {false, false, false, false}; // index 1-3
    void handleMidi(const juce::MidiMessage& message);
    double sampleRate_ = 48000.0;
    int blockSize_ = 512;
};

} // namespace opensynth
