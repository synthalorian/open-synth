#include "lfo.h"
#include <algorithm>
#include <cstdlib>

namespace opensynth {

void LFO::setWaveform(int w) {
    waveform_ = static_cast<Waveform>(std::clamp(w, 0, 6));
}

void LFO::setRate(float hz) {
    rate_ = std::clamp(hz, 0.01f, 50.0f);
}

void LFO::setDepth(float depth) {
    depth_ = std::clamp(depth, 0.0f, 1.0f);
}

void LFO::setTarget(int target) {
    target_ = static_cast<Target>(std::clamp(target, -1, 3));
}

void LFO::setFadeIn(float seconds) {
    fadeIn_ = std::clamp(seconds, 0.0f, 10.0f);
}

void LFO::setTempoSync(bool enabled) {
    tempoSync_ = enabled;
}

void LFO::setTempoNoteDivision(int div) {
    tempoNoteDivision_ = std::clamp(div, 1, 64);
}

void LFO::setTempoRateBpm(float bpm, int division) {
    // Convert BPM + note division to Hz
    // division: 1=whole, 2=half, 4=quarter, 8=eighth, 16=16th
    float beatsPerSecond = bpm / 60.0f;
    float notesPerBeat = static_cast<float>(division) / 4.0f; // quarter=1, eighth=2, etc.
    rate_ = beatsPerSecond * notesPerBeat;
    tempoNoteDivision_ = division;
}

void LFO::prepare(double sampleRate) {
    sampleRate_ = sampleRate;
    phaseIncrement_ = rate_ / sampleRate_;
}

void LFO::reset() {
    phase_ = 0.0;
    value_ = 0.0f;
    currentTarget_ = 0.0f;
    previousTarget_ = 0.0f;
    walkTarget_ = 0.0f;
    shaped_ = 0.0f;
    shapedPrimed_ = false;
    fadeInPhase_ = 0.0f;
    fadeInComplete_ = (fadeIn_ <= 0.0f);
}

void LFO::restart() {
    reset();
    if (target_ == Target::AMPLITUDE && waveform_ == Waveform::SINE)
        phase_ = 0.25;
}

float LFO::randomValue() {
    return 2.0f * static_cast<float>(std::rand()) / static_cast<float>(RAND_MAX) - 1.0f;
}

float LFO::process() {
    // The rate can change at any time, so follow it here.
    phaseIncrement_ = rate_ / sampleRate_;

    // Advance phase
    phase_ += phaseIncrement_;
    if (phase_ >= 1.0) phase_ -= 1.0;

    // Generate waveform
    float v = 0.0f;
    switch (waveform_) {
    case Waveform::SINE:
        v = static_cast<float>(std::sin(2.0 * M_PI * phase_));
        break;
    case Waveform::TRIANGLE:
        v = 4.0f * std::abs(static_cast<float>(phase_) - 0.5f) - 1.0f;
        break;
    case Waveform::SAW:
        v = 2.0f * static_cast<float>(phase_) - 1.0f;
        break;
    case Waveform::SQUARE:
        v = phase_ < 0.5f ? 1.0f : -1.0f;
        break;
    case Waveform::RANDOM_SH:
        // Sample-and-hold: pick a new random target when phase wraps
        if (phase_ < phaseIncrement_) {
            currentTarget_ = randomValue();
        }
        v = currentTarget_;
        break;
    case Waveform::SMOOTHED_SH:
        // Smoothed S&H: glide from one random value to the next over a cycle
        if (phase_ < phaseIncrement_) {
            previousTarget_ = currentTarget_;
            currentTarget_ = randomValue();
        }
        v = previousTarget_ + (currentTarget_ - previousTarget_) * static_cast<float>(phase_);
        break;
    case Waveform::RANDOM_WALK:
        // Drift towards a new small random step every cycle
        if (phase_ < phaseIncrement_) {
            walkTarget_ = std::clamp(walkTarget_ + randomValue() * 0.5f, -1.0f, 1.0f);
        }
        currentTarget_ += (walkTarget_ - currentTarget_) * static_cast<float>(std::min(1.0, phaseIncrement_ * 4.0));
        v = currentTarget_;
        break;
    }

    // Round off the jumps of square, saw and S&H (1 ms), they would click.
    if (!shapedPrimed_) { shaped_ = v; shapedPrimed_ = true; }
    shaped_ += (v - shaped_) * static_cast<float>(std::min(1.0, 1000.0 / sampleRate_));
    v = shaped_;

    // Apply fade-in
    float fadeGain = 1.0f;
    if (!fadeInComplete_) {
        fadeInPhase_ += static_cast<float>(phaseIncrement_);
        float fadeDuration = fadeIn_ * static_cast<float>(rate_);
        if (fadeDuration > 0.0f) {
            fadeGain = std::min(fadeInPhase_ / fadeDuration, 1.0f);
        } else {
            fadeGain = 1.0f;
        }
        if (fadeGain >= 1.0f) {
            fadeInComplete_ = true;
        }
    }

    // Scale by depth (0..1) and fade-in
    value_ = v * depth_ * fadeGain;
    return value_;
}

} // namespace opensynth
