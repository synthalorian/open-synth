#include "synth_engine_wrapper.h"
#include "synth_engine.h"
#include "legacy_fx.h"
#include "fx_engine.h"
#include "audio_buffer.h"
#include "voice_allocator.h"
#include "sample_player.h"
#include <algorithm>
#include <cstring>

namespace opensynth {

SynthEngineWrapper::SynthEngineWrapper() = default;
SynthEngineWrapper::~SynthEngineWrapper() = default;

void SynthEngineWrapper::prepare(double sampleRate, int maxBlockSize)
{
    maxBlockSize = std::max(1, maxBlockSize);
    const bool formatChanged = engine_ != nullptr
        && (sampleRate != sampleRate_ || maxBlockSize != blockSize_);
    sampleRate_ = sampleRate;
    blockSize_ = maxBlockSize;
    if (!engine_) {
        engine_ = std::make_unique<SynthEngine>(sampleRate, static_cast<uint32_t>(maxBlockSize));
    } else if (formatChanged) {
        // The engine fixes its sample rate and block size when it is built,
        // so a new format needs a new engine. Everything it plays comes from
        // the parameters again on the next block; only the loaded samples
        // have to be carried over.
        auto samples = engine_->takeSamplePlayer();
        engine_ = std::make_unique<SynthEngine>(sampleRate, static_cast<uint32_t>(maxBlockSize));
        if (samples) {
            samples->allSoundOff();
            samples->prepare(sampleRate);
            engine_->setSamplePlayer(std::move(samples));
        }
    } else {
        engine_->reset();
    }
    tempBuffer_.assign(static_cast<size_t>(maxBlockSize) * 2, 0.0f);
}

std::unique_ptr<SamplePlayer> SynthEngineWrapper::swapSamplePlayer(std::unique_ptr<SamplePlayer> player)
{
    if (!engine_) return player;
    auto old = engine_->takeSamplePlayer();
    engine_->setSamplePlayer(std::move(player));
    return old;
}

void SynthEngineWrapper::handleMidi(const juce::MidiMessage& midiMsg)
{
    if (midiMsg.isNoteOn())
    {
        engine_->noteOn(midiMsg.getNoteNumber(), midiMsg.getFloatVelocity(), midiMsg.getChannel() - 1);
    }
    else if (midiMsg.isNoteOff())
    {
        engine_->noteOff(midiMsg.getNoteNumber(), midiMsg.getChannel() - 1);
    }
    else if (midiMsg.isAllSoundOff())
    {
        engine_->allSoundOff(midiMsg.getChannel() - 1);
    }
    else if (midiMsg.isAllNotesOff() || midiMsg.isResetAllControllers())
    {
        engine_->allNotesOff();
    }
    else if (midiMsg.isSustainPedalOn())
    {
        engine_->allocator().sustain(true);
    }
    else if (midiMsg.isSustainPedalOff())
    {
        engine_->allocator().sustain(false);
    }
    else if (midiMsg.isPitchWheel())
    {
        int channel = midiMsg.getChannel() - 1;
        if (engine_->mpeController().enabled() && engine_->mpeController().isMemberChannel(channel)) {
            // Per-note pitch bend in MPE mode
            float semitones = engine_->mpeController().pitchWheelToSemitones(midiMsg.getPitchWheelValue());
            // Find the voice on this channel and update its per-note pitch
            for (int v = 0; v < VoiceAllocator::MAX_VOICES; ++v) {
                Voice* voice = engine_->allocator().voice(v);
                if (voice->active && voice->mpe.mpeNoteChannel == channel) {
                    voice->mpe.perNotePitchBend = semitones;
                }
            }
        } else {
            engine_->setPitchBend(midiMsg.getPitchWheelValue());
        }
    }
    else if (midiMsg.isController())
    {
        int cc = midiMsg.getControllerNumber();
        float value = midiMsg.getControllerValue() / 127.0f;
        int channel = midiMsg.getChannel() - 1;
        if (cc == 1)       // Modulation wheel
            engine_->setModWheel(value);
        else if (cc == 64) // Sustain pedal
            engine_->allocator().sustain(value >= 0.5f);
        else if (cc == 74 && engine_->mpeController().enabled() && engine_->mpeController().isMemberChannel(channel)) {
            // MPE per-note slide (CC74)
            for (int v = 0; v < VoiceAllocator::MAX_VOICES; ++v) {
                Voice* voice = engine_->allocator().voice(v);
                if (voice->active && voice->mpe.mpeNoteChannel == channel) {
                    voice->mpe.perNoteSlide = value;
                }
            }
        }
    }
    else if (midiMsg.isChannelPressure())
    {
        int channel = midiMsg.getChannel() - 1;
        float pressure = midiMsg.getChannelPressureValue() / 127.0f;
        if (engine_->mpeController().enabled() && engine_->mpeController().isMemberChannel(channel)) {
            // MPE per-note pressure
            for (int v = 0; v < VoiceAllocator::MAX_VOICES; ++v) {
                Voice* voice = engine_->allocator().voice(v);
                if (voice->active && voice->mpe.mpeNoteChannel == channel) {
                    voice->mpe.perNotePressure = pressure;
                }
            }
        } else {
            engine_->setAftertouch(pressure);
        }
    }
    else if (midiMsg.isAftertouch())
    {
        engine_->setPolyAftertouch(midiMsg.getNoteNumber(), midiMsg.getAfterTouchValue() / 127.0f);
    }
}

void SynthEngineWrapper::render(juce::AudioBuffer<float>& output, const juce::MidiBuffer& midi)
{
    if (!engine_) return;

    const int numSamples = output.getNumSamples();
    const int numChannels = std::min(output.getNumChannels(), 2);

    // Render [from, to) in pieces the engine was sized for.
    auto renderSpan = [&](int from, int to)
    {
        while (from < to)
        {
            const int n = std::min(to - from, blockSize_);
            std::fill(tempBuffer_.begin(), tempBuffer_.begin() + n * 2, 0.0f);

            AudioBuffer engineBuf;
            engineBuf.numChannels = 2;
            engineBuf.numFrames = static_cast<uint32_t>(n);
            engineBuf.data = tempBuffer_.data();
            engine_->process(engineBuf);

            for (int ch = 0; ch < numChannels; ++ch)
            {
                float* dest = output.getWritePointer(ch) + from;
                for (int i = 0; i < n; ++i)
                    dest[i] = tempBuffer_[static_cast<size_t>(i * 2 + ch)];
            }
            from += n;
        }
    };

    // Each MIDI event takes effect at its own position in the block.
    int position = 0;
    for (const auto meta : midi)
    {
        const int at = juce::jlimit(0, numSamples, meta.samplePosition);
        if (at > position)
        {
            renderSpan(position, at);
            position = at;
        }
        handleMidi(meta.getMessage());
    }
    renderSpan(position, numSamples);
}

void SynthEngineWrapper::reset()
{
    if (engine_) engine_->reset();
}

// Parameter setters
void SynthEngineWrapper::setOsc1Waveform(int w) { if (engine_) engine_->setOsc1Waveform(w); }
void SynthEngineWrapper::setOsc1Octave(int oct) { if (engine_) engine_->setOsc1Octave(oct); }
void SynthEngineWrapper::setOsc1Detune(float cents) { if (engine_) engine_->setOsc1Detune(cents); }
void SynthEngineWrapper::setOsc1Volume(float vol) { if (engine_) engine_->setOsc1Volume(vol); }
void SynthEngineWrapper::setOsc1PulseWidth(float pw) { if (engine_) engine_->setOsc1PulseWidth(pw); }

void SynthEngineWrapper::setOsc2Waveform(int w) { if (engine_) engine_->setOsc2Waveform(w); }
void SynthEngineWrapper::setOsc2Octave(int oct) { if (engine_) engine_->setOsc2Octave(oct); }
void SynthEngineWrapper::setOsc2Detune(float cents) { if (engine_) engine_->setOsc2Detune(cents); }
void SynthEngineWrapper::setOsc2Volume(float vol) { if (engine_) engine_->setOsc2Volume(vol); }
void SynthEngineWrapper::setOsc2PulseWidth(float pw) { if (engine_) engine_->setOsc2PulseWidth(pw); }
void SynthEngineWrapper::setOscMix(float mix) { if (engine_) engine_->setOscMix(mix); }

void SynthEngineWrapper::setFilterCutoff(float hz) { if (engine_) engine_->setFilterCutoff(hz); }
void SynthEngineWrapper::setFilterResonance(float q) { if (engine_) engine_->setFilterResonance(q); }
void SynthEngineWrapper::setFilterEnvAmount(float amt) { if (engine_) engine_->setFilterEnvAmount(amt); }
void SynthEngineWrapper::setFilterDrive(float d) { if (engine_) engine_->setFilterDrive(d); }

void SynthEngineWrapper::setAmpAttack(float ms) { if (engine_) engine_->setAmpAttack(ms); }
void SynthEngineWrapper::setAmpDecay(float ms) { if (engine_) engine_->setAmpDecay(ms); }
void SynthEngineWrapper::setAmpSustain(float level) { if (engine_) engine_->setAmpSustain(level); }
void SynthEngineWrapper::setAmpRelease(float ms) { if (engine_) engine_->setAmpRelease(ms); }

void SynthEngineWrapper::setFilterAttack(float ms) { if (engine_) engine_->setFilterAttack(ms); }
void SynthEngineWrapper::setFilterDecay(float ms) { if (engine_) engine_->setFilterDecay(ms); }
void SynthEngineWrapper::setFilterSustain(float level) { if (engine_) engine_->setFilterSustain(level); }
void SynthEngineWrapper::setFilterRelease(float ms) { if (engine_) engine_->setFilterRelease(ms); }

void SynthEngineWrapper::setLfo1Rate(float hz) { if (engine_) engine_->part(0).lfo1.setRate(hz); }
void SynthEngineWrapper::setLfo1Depth(float d) { if (engine_) engine_->part(0).lfo1.setDepth(d); }
void SynthEngineWrapper::setLfo1Waveform(int waveform) { if (engine_) engine_->part(0).lfo1.setWaveform(waveform); }
void SynthEngineWrapper::setLfo1Target(int target) { if (engine_) engine_->part(0).lfo1.setTarget(target - 1); }

void SynthEngineWrapper::setMasterVolume(float vol) { if (engine_) engine_->setMasterVolume(vol); }

void SynthEngineWrapper::setFxEnabled(int slot, bool e)
{
    if (!engine_ || slot < 1 || slot > 3) return;
    fxSlotEnabled_[slot] = e;
    engine_->fxEngine().setSlotEnabled(slot, e);
}

void SynthEngineWrapper::setFxType(int slot, int type)
{
    if (!engine_ || slot < 1 || slot > 3 || type < 0 || type > 65) return;
    if (static_cast<int>(engine_->fxEngine().slotType(slot)) == type) return;

    // Every effect, basic ones (1-7) included, is a processor of its own in
    // the slot it was chosen for. "None" empties the slot.
    engine_->fxEngine().setSlotProcessor(slot, type == 0 ? nullptr : engine_->createFxProcessor(type));
    engine_->fxEngine().setSlotEnabled(slot, fxSlotEnabled_[slot]);
}

int SynthEngineWrapper::getFxType(int slot) const
{
    if (!engine_ || slot < 1 || slot > 3) return 0;
    return static_cast<int>(engine_->fxEngine().slotType(slot));
}

std::unique_ptr<FxProcessor> SynthEngineWrapper::buildFx(int type)
{
    if (!engine_ || type <= 0) return nullptr;
    return std::unique_ptr<FxProcessor>(engine_->createFxProcessor(type));
}

std::unique_ptr<FxProcessor> SynthEngineWrapper::exchangeFx(int slot, std::unique_ptr<FxProcessor> fx)
{
    if (!engine_ || slot < 1 || slot > 3) return fx;
    std::unique_ptr<FxProcessor> old(engine_->fxEngine().slot(slot).exchange(fx.release()));
    engine_->fxEngine().setSlotEnabled(slot, fxSlotEnabled_[slot]);
    return old;
}

void SynthEngineWrapper::setFxParam(int slot, int param, float value)
{
    if (!engine_) return;
    // Host knobs and preset/APVTS values are normalized 0-1. Convert through
    // the slot's descriptor (log taper for positive ms/Hz ranges) so the
    // processor receives physical units. Direct FxEngine::setSlotParam stays
    // in physical units for callers that already pass them.
    if (slot >= 0 && slot < MAX_FX_SLOTS) {
        const int typeId = static_cast<int>(engine_->fxEngine().slotType(slot));
        value = FxProcessor::mapNormalized(typeId, param, value);
    }
    engine_->fxEngine().setSlotParam(slot, param, value);
}

void SynthEngineWrapper::setArpEnabled(bool e) { if (engine_) engine_->setArpEnabled(e); }
void SynthEngineWrapper::setArpPattern(int p) { if (engine_) engine_->setArpPattern(p); }
void SynthEngineWrapper::setArpTempo(float bpm) { if (engine_) engine_->setArpTempo(bpm); }
void SynthEngineWrapper::setArpGate(float g) { if (engine_) engine_->setArpGate(g); }
void SynthEngineWrapper::setArpSwing(float s) { if (engine_) engine_->setArpSwing(s); }
void SynthEngineWrapper::setArpOctaveRange(int o) { if (engine_) engine_->setArpOctaveRange(o); }

void SynthEngineWrapper::setSplitEnabled(bool e) { if (engine_) engine_->setSplitEnabled(e); }
void SynthEngineWrapper::setSplitPoint(int note) { if (engine_) engine_->setSplitPoint(note); }
void SynthEngineWrapper::setLayerEnabled(bool e) { if (engine_) engine_->setLayerEnabled(e); }
void SynthEngineWrapper::setTranspose(int semitones) { if (engine_) engine_->setTranspose(semitones); }

void SynthEngineWrapper::setRealismBodyType(int t) { if (engine_) engine_->part(0).realismBodyType = t; }
void SynthEngineWrapper::setRealismBodyMix(float m) { if (engine_) engine_->part(0).realismBodyMix = m; }
void SynthEngineWrapper::setRealismClickMix(float m) { if (engine_) engine_->part(0).realismClickMix = m; }
void SynthEngineWrapper::setRealismSympatheticMix(float m) { if (engine_) engine_->part(0).realismSympatheticMix = m; }
void SynthEngineWrapper::setRealismAttackCurve(int c) { if (engine_) engine_->part(0).realismAttackCurve = c; }
void SynthEngineWrapper::setRealismBrightnessSens(float s) { if (engine_) engine_->part(0).realismBrightnessSens = s; }

void SynthEngineWrapper::setMpeEnabled(bool e) { if (engine_) engine_->mpeController().setEnabled(e); }
void SynthEngineWrapper::setMpeZone(int z) { if (engine_) engine_->mpeController().setLowerZone(z == 0); }
void SynthEngineWrapper::setMpeBendRange(float semitones) { if (engine_) engine_->mpeController().setPitchBendRange(semitones); }

int SynthEngineWrapper::getActiveVoiceCount() const
{
    return engine_ ? engine_->getActiveVoiceCount() : 0;
}

float SynthEngineWrapper::getCpuLoad() const
{
    return engine_ ? engine_->getCpuLoad() : 0.0f;
}

} // namespace opensynth
