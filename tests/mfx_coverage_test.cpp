#include "mfx_test_util.h"

#include "fx_engine.h"
#include "synth_engine.h"

using namespace opensynth;

namespace {

SynthEngine& factoryEngine() {
    static SynthEngine engine(48000.0, 256);
    return engine;
}

std::unique_ptr<FxProcessor> createProcessor(int type) {
    return std::unique_ptr<FxProcessor>(factoryEngine().createFxProcessor(type));
}

std::string effectCaseName(int type, const char* category) {
    const auto descriptor = FxProcessor::getDescriptor(type);
    char number[8];
    std::snprintf(number, sizeof number, "%02d", type);
    return std::string(number) + " " + descriptor.name + "/" + category;
}

void testFactoryConstruction() {
    for (int type = 1; type < NUM_FX_TYPES; ++type) {
        mfx_test::runCase(effectCaseName(type, "factory").c_str(), [type] {
            auto processor = createProcessor(type);
            MFX_CHECK(processor != nullptr);
            if (processor) {
                MFX_CHECK(static_cast<int>(processor->type()) == type);
            }
        });
    }
}

void testDescriptors() {
    for (int type = 1; type < NUM_FX_TYPES; ++type) {
        mfx_test::runCase(effectCaseName(type, "descriptors").c_str(), [type] {
            const auto descriptor = FxProcessor::getDescriptor(type);
            MFX_CHECK(descriptor.name != nullptr);
            MFX_CHECK(descriptor.name[0] != '\0');
            MFX_CHECK(descriptor.numParams >= 0 && descriptor.numParams <= MAX_FX_PARAMS);
            for (int index = 0; index < descriptor.numParams; ++index) {
                const auto& parameter = descriptor.params[index];
                MFX_CHECK(parameter.name != nullptr);
                MFX_CHECK(parameter.name[0] != '\0');
                MFX_CHECK(std::isfinite(parameter.minValue));
                MFX_CHECK(std::isfinite(parameter.maxValue));
                MFX_CHECK(std::isfinite(parameter.defaultValue));
                MFX_CHECK(parameter.minValue <= parameter.maxValue);
                MFX_CHECK(parameter.defaultValue >= parameter.minValue
                          && parameter.defaultValue <= parameter.maxValue);
            }
            auto processor = createProcessor(type);
            MFX_CHECK(processor != nullptr);
            if (processor) {
                MFX_CHECK(processor->paramCount() == descriptor.numParams);
                for (int index = 0; index < processor->paramCount(); ++index) {
                    MFX_CHECK(processor->paramName(index) != nullptr);
                }
            }
        });
    }
}

void testParameterRanges() {
    for (int type = 1; type < NUM_FX_TYPES; ++type) {
        mfx_test::runCase(effectCaseName(type, "parameter ranges").c_str(), [type] {
            auto processor = createProcessor(type);
            MFX_CHECK(processor != nullptr);
            if (!processor) {
                return;
            }
            const auto descriptor = FxProcessor::getDescriptor(type);
            for (int index = 0; index < descriptor.numParams; ++index) {
                const auto& parameter = descriptor.params[index];
                const float span = parameter.maxValue - parameter.minValue;
                const float margin = std::max(0.001f, std::abs(span) * 0.01f);
                const float tolerance = std::max(0.00001f, std::abs(span) * 0.00001f);
                processor->setParam(index, parameter.minValue - margin);
                MFX_CHECK_NEAR(processor->getParam(index), parameter.minValue, tolerance);
                processor->setParam(index, parameter.maxValue + margin);
                MFX_CHECK_NEAR(processor->getParam(index), parameter.maxValue, tolerance);
                processor->setParam(index, parameter.minValue);
                MFX_CHECK_NEAR(processor->getParam(index), parameter.minValue, tolerance);
                processor->setParam(index, parameter.maxValue);
                MFX_CHECK_NEAR(processor->getParam(index), parameter.maxValue, tolerance);
                processor->setParam(index, parameter.defaultValue);
                MFX_CHECK_NEAR(processor->getParam(index), parameter.defaultValue, tolerance);
            }
        });
    }
}

struct SignalStats {
    bool finite = true;
    bool denormalTail = false;
    float peak = 0.0f;
    float firstInvalid = 0.0f;
};

bool isDenormal(float value) {
    return std::fpclassify(value) == FP_SUBNORMAL
        || (value != 0.0f && std::abs(value) < 1.0e-30f);
}

SignalStats analyze(const std::vector<mfx_test::Stereo>& output, size_t tailBegin) {
    SignalStats stats;
    for (size_t index = 0; index < output.size(); ++index) {
        for (float value : {output[index].left, output[index].right}) {
            if (!std::isfinite(value)) {
                if (stats.finite) stats.firstInvalid = value;
                stats.finite = false;
                continue;
            }
            stats.peak = std::max(stats.peak, std::abs(value));
            if (index >= tailBegin && isDenormal(value)) stats.denormalTail = true;
        }
    }
    return stats;
}

std::vector<mfx_test::Stereo> render(FxProcessor& processor,
                                     const std::vector<mfx_test::Stereo>& input,
                                     double sampleRate, int tailCount = 0, int chunkSize = 1) {
    processor.setSampleRate(sampleRate);
    std::srand(0x4d46);
    std::vector<mfx_test::Stereo> output;
    output.reserve(input.size() + static_cast<size_t>(tailCount));
    size_t position = 0;
    const size_t total = input.size() + static_cast<size_t>(tailCount);
    while (position < total) {
        const size_t end = std::min(total, position + static_cast<size_t>(chunkSize));
        while (position < end) {
            mfx_test::Stereo sample = position < input.size() ? input[position] : mfx_test::Stereo{};
            processor.process(sample.left, sample.right, sampleRate);
            output.push_back(sample);
            ++position;
        }
    }
    return output;
}

void checkSignalStats(const SignalStats& stats, bool bounded = true) {
    MFX_CHECK(stats.finite);
    MFX_CHECK(!stats.denormalTail);
    if (bounded) MFX_CHECK(stats.peak < 100.0f);
    if (!stats.finite || stats.denormalTail || (bounded && stats.peak >= 100.0f)) {
        std::fprintf(stderr, "    signal stats: peak=%g invalid=%g denormalTail=%d\n",
                     stats.peak, stats.firstInvalid, stats.denormalTail);
    }
}

bool generatesSilenceOutput(int type) {
    switch (static_cast<FxType>(type)) {
    case FxType::LoFi:             // Deliberate independent hiss generator.
    case FxType::VinylSimulator:   // Deliberate dust and scratch generator.
    case FxType::RadioSimulator:   // Deliberate static/hiss generator.
        return true;
    default:
        return false;
    }
}

void testSilence() {
    constexpr std::array<double, 3> sampleRates{44100.0, 48000.0, 96000.0};
    for (int type = 1; type < NUM_FX_TYPES; ++type) {
        for (double sampleRate : sampleRates) {
            const auto name = effectCaseName(type, "silence") + "@" + std::to_string(static_cast<int>(sampleRate));
            mfx_test::runCase(name.c_str(), [type, sampleRate] {
                auto processor = createProcessor(type);
                MFX_CHECK(processor != nullptr);
                if (!processor) return;
                const auto output = render(*processor, std::vector<mfx_test::Stereo>(4096), sampleRate);
                const auto stats = analyze(output, 256);
                MFX_CHECK(stats.finite);
                MFX_CHECK(!stats.denormalTail);
                if (!generatesSilenceOutput(type)) {
                    float tailPeak = 0.0f;
                    for (size_t index = 256; index < output.size(); ++index) {
                        tailPeak = std::max({tailPeak, std::abs(output[index].left), std::abs(output[index].right)});
                    }
                    MFX_CHECK(tailPeak < 1.0e-8f);
                    if (tailPeak >= 1.0e-8f) std::fprintf(stderr, "    silence tail peak=%g\n", tailPeak);
                }
            });
        }
    }
}

std::vector<mfx_test::Stereo> stressInput(int pattern, int count, double sampleRate) {
    switch (pattern) {
    case 0: return mfx_test::impulse(count);
    case 1: return mfx_test::sine(count, sampleRate, 30.0);
    case 2: return mfx_test::sine(count, sampleRate, 1000.0);
    case 3: return mfx_test::sine(count, sampleRate, 12000.0);
    case 4: return mfx_test::noise(count);
    case 5: return mfx_test::dc(count);
    default: return {};
    }
}

void testDefaultSignalSafety() {
    constexpr std::array<double, 3> sampleRates{44100.0, 48000.0, 96000.0};
    for (int type = 1; type < NUM_FX_TYPES; ++type) {
        for (double sampleRate : sampleRates) {
            const auto name = effectCaseName(type, "signal safety") + "@" + std::to_string(static_cast<int>(sampleRate));
            mfx_test::runCase(name.c_str(), [type, sampleRate] {
                for (int pattern = 0; pattern < 6; ++pattern) {
                    auto processor = createProcessor(type);
                    MFX_CHECK(processor != nullptr);
                    if (!processor) return;
                    const auto input = stressInput(pattern, 4096, sampleRate);
                    const auto output = render(*processor, input, sampleRate, 8192);
                    const auto stats = analyze(output, input.size());
                    checkSignalStats(stats);
                    if (!stats.finite || stats.denormalTail || stats.peak >= 100.0f) {
                        std::fprintf(stderr, "    pattern=%d\n", pattern);
                    }
                }
            });
        }
    }
}

void testExtremeParameterSignals() {
    constexpr std::array<double, 3> sampleRates{44100.0, 48000.0, 96000.0};
    for (int type = 1; type < NUM_FX_TYPES; ++type) {
        mfx_test::runCase(effectCaseName(type, "extreme parameter signals").c_str(), [type, sampleRates] {
            const auto descriptor = FxProcessor::getDescriptor(type);
            for (double sampleRate : sampleRates) {
                for (int index = 0; index < descriptor.numParams; ++index) {
                    const auto& parameter = descriptor.params[index];
                    const float margin = std::max(0.001f, (parameter.maxValue - parameter.minValue) * 0.01f);
                    const std::array<float, 5> values{
                        parameter.minValue, parameter.maxValue, parameter.defaultValue,
                        parameter.minValue - margin, parameter.maxValue + margin};
                    for (float value : values) {
                        auto processor = createProcessor(type);
                        MFX_CHECK(processor != nullptr);
                        if (!processor) return;
                        processor->setParam(index, value);
                        const auto input = mfx_test::noise(512);
                        const auto output = render(*processor, input, sampleRate, 4096);
                        checkSignalStats(analyze(output, input.size()));
                    }
                }
            }
        });
    }
}

void testBlockIndependence() {
    constexpr std::array<int, 5> chunkSizes{1, 7, 64, 512, 4096};
    for (int type = 1; type < NUM_FX_TYPES; ++type) {
        mfx_test::runCase(effectCaseName(type, "block independence").c_str(), [type, chunkSizes] {
            const auto input = mfx_test::noise(4096);
            std::vector<mfx_test::Stereo> reference;
            for (int chunkSize : chunkSizes) {
                auto processor = createProcessor(type);
                MFX_CHECK(processor != nullptr);
                if (!processor) return;
                auto output = render(*processor, input, 48000.0, 0, chunkSize);
                if (reference.empty()) {
                    reference = std::move(output);
                } else {
                    MFX_CHECK(output.size() == reference.size());
                    MFX_CHECK(std::memcmp(output.data(), reference.data(),
                                          output.size() * sizeof(mfx_test::Stereo)) == 0);
                }
            }
        });
    }
}

void testMidRunSampleRateChange() {
    for (int type = 1; type < NUM_FX_TYPES; ++type) {
        mfx_test::runCase(effectCaseName(type, "mid-run sample rate").c_str(), [type] {
            auto processor = createProcessor(type);
            MFX_CHECK(processor != nullptr);
            if (!processor) return;
            processor->setSampleRate(44100.0);
            std::srand(0x4d46);
            auto input = mfx_test::noise(512);
            for (const auto sample : input) {
                mfx_test::Stereo value = sample;
                processor->process(value.left, value.right, 44100.0);
                MFX_CHECK(std::isfinite(value.left) && std::isfinite(value.right));
            }
            processor->setSampleRate(96000.0);
            float peak = 0.0f;
            bool finite = true;
            bool denormal = false;
            input = mfx_test::noise(2048, 2.0f, 0x4d465832u);
            for (size_t index = 0; index < input.size() + 4096; ++index) {
                mfx_test::Stereo value = index < input.size() ? input[index] : mfx_test::Stereo{};
                processor->process(value.left, value.right, 96000.0);
                finite = finite && std::isfinite(value.left) && std::isfinite(value.right);
                peak = std::max({peak, std::abs(value.left), std::abs(value.right)});
                if (index >= input.size()) {
                    denormal = denormal || isDenormal(value.left) || isDenormal(value.right);
                }
            }
            MFX_CHECK(finite);
            MFX_CHECK(!denormal);
            MFX_CHECK(peak < 100.0f);
        });
    }
}

void setDescriptorDefaults(FxProcessor& processor, int type) {
    const auto descriptor = FxProcessor::getDescriptor(type);
    for (int index = 0; index < descriptor.numParams; ++index) {
        processor.setParam(index, descriptor.params[index].defaultValue);
    }
}

float maxDifference(const std::vector<mfx_test::Stereo>& a,
                    const std::vector<mfx_test::Stereo>& b) {
    if (a.size() != b.size()) return std::numeric_limits<float>::infinity();
    float difference = 0.0f;
    for (size_t index = 0; index < a.size(); ++index) {
        difference = std::max({difference,
                               std::abs(a[index].left - b[index].left),
                               std::abs(a[index].right - b[index].right)});
    }
    return difference;
}

void testResetAndStateRestore() {
    for (int type = 1; type < NUM_FX_TYPES; ++type) {
        mfx_test::runCase(effectCaseName(type, "reset and state restore").c_str(), [type] {
            auto processor = createProcessor(type);
            MFX_CHECK(processor != nullptr);
            if (!processor) return;
            setDescriptorDefaults(*processor, type);
            std::array<float, MAX_FX_PARAMS> saved{};
            for (int index = 0; index < processor->paramCount(); ++index) {
                saved[static_cast<size_t>(index)] = processor->getParam(index);
            }
            const auto input = mfx_test::noise(1024);
            const auto beforeReset = render(*processor, input, 48000.0);
            processor->reset();
            const auto afterReset = render(*processor, input, 48000.0);

            auto fresh = createProcessor(type);
            MFX_CHECK(fresh != nullptr);
            if (!fresh) return;
            setDescriptorDefaults(*fresh, type);
            const auto freshOutput = render(*fresh, input, 48000.0);
            MFX_CHECK_NEAR(maxDifference(afterReset, freshOutput), 0.0, 1.0e-6);
            MFX_CHECK_NEAR(maxDifference(beforeReset, freshOutput), 0.0, 1.0e-6);

            const auto descriptor = FxProcessor::getDescriptor(type);
            for (int index = 0; index < descriptor.numParams; ++index) {
                processor->setParam(index, index % 2 == 0
                    ? descriptor.params[index].minValue : descriptor.params[index].maxValue);
            }
            for (int index = 0; index < descriptor.numParams; ++index) {
                processor->setParam(index, saved[static_cast<size_t>(index)]);
            }
            processor->reset();
            const auto restored = render(*processor, input, 48000.0);
            MFX_CHECK_NEAR(maxDifference(restored, freshOutput), 0.0, 1.0e-6);

            const auto loud = render(*processor, mfx_test::noise(2048), 48000.0);
            MFX_CHECK(analyze(loud, loud.size()).finite);
            processor->reset();
            const auto cleared = render(*processor, std::vector<mfx_test::Stereo>(8192), 48000.0);
            if (!generatesSilenceOutput(type)) {
                const auto stats = analyze(cleared, 0);
                MFX_CHECK(stats.finite);
                MFX_CHECK(!stats.denormalTail);
                MFX_CHECK(stats.peak < 1.0e-8f);
                if (stats.peak >= 1.0e-8f) std::fprintf(stderr, "    post-reset peak=%g\n", stats.peak);
            }
        });
    }
}

bool ignoresBaseMix(int type) {
    switch (static_cast<FxType>(type)) {
    case FxType::Chorus:
    case FxType::Delay:
    case FxType::Reverb:
    case FxType::Phaser:
    case FxType::Flanger:
    case FxType::Compressor:
    case FxType::Drive:
    case FxType::Equalizer:
    case FxType::Limiter:
    case FxType::Tremolo:
    case FxType::AutoPan:
    case FxType::NoiseGate:
    case FxType::GraphicEQ:
        return true;
    default:
        return false;
    }
}

void testZeroMix() {
    for (int type = 1; type < NUM_FX_TYPES; ++type) {
        if (ignoresBaseMix(type)) continue;
        mfx_test::runCase(effectCaseName(type, "zero mix").c_str(), [type] {
            auto processor = createProcessor(type);
            MFX_CHECK(processor != nullptr);
            if (!processor) return;
            processor->setMix(0.0f);
            const auto input = mfx_test::noise(1024);
            const auto output = render(*processor, input, 48000.0);
            MFX_CHECK_NEAR(maxDifference(output, input), 0.0, 1.0e-6);
        });
    }
}

bool intentionallyAsymmetric(int type) {
    switch (static_cast<FxType>(type)) {
    case FxType::Chorus:
    case FxType::Reverb:
    case FxType::Rotary:
    case FxType::RingMod:
    case FxType::StereoWidener:
    case FxType::UniVibe:
    case FxType::ChorusEnsemble:
    case FxType::DimensionD:
    case FxType::RoomReverb:
    case FxType::HallReverb:
    case FxType::PlateReverb:
    case FxType::ShimmerReverb:
    case FxType::NonLinearReverb:
    case FxType::Detune:
    case FxType::LoFi:
    case FxType::RadioSimulator:
    case FxType::GrainDelay:
        return true;
    default:
        return false;
    }
}

void testMonoSymmetry() {
    for (int type = 1; type < NUM_FX_TYPES; ++type) {
        if (intentionallyAsymmetric(type)) continue;
        mfx_test::runCase(effectCaseName(type, "mono symmetry").c_str(), [type] {
            auto processor = createProcessor(type);
            MFX_CHECK(processor != nullptr);
            if (!processor) return;
            auto input = mfx_test::sine(2048, 48000.0, 440.0, 0.5f);
            for (auto& sample : input) sample.right = sample.left;
            const auto output = render(*processor, input, 48000.0, 512);
            float difference = 0.0f;
            for (const auto& sample : output) {
                difference = std::max(difference, std::abs(sample.left - sample.right));
            }
            MFX_CHECK_NEAR(difference, 0.0, 1.0e-6);
        });
    }
}

void testLinearUnityUtilities() {
    for (int type : {8, 57, 58}) {
        mfx_test::runCase(effectCaseName(type, "flat unity").c_str(), [type] {
            auto processor = createProcessor(type);
            MFX_CHECK(processor != nullptr);
            if (!processor) return;
            setDescriptorDefaults(*processor, type);
            processor->setMix(1.0f);
            const auto input = mfx_test::noise(2048, 0.5f);
            const auto output = render(*processor, input, 48000.0);
            MFX_CHECK_NEAR(maxDifference(output, input), 0.0, 2.0e-4);
        });
    }
    for (int type : {21, 62}) {
        mfx_test::runCase(effectCaseName(type, "unity stereo").c_str(), [type] {
            auto processor = createProcessor(type);
            MFX_CHECK(processor != nullptr);
            if (!processor) return;
            setDescriptorDefaults(*processor, type);
            processor->setParam(0, 1.0f);
            if (type == 21) {
                processor->setParam(1, 0.0f);
                processor->setParam(2, 0.0f);
            }
            processor->setParam(3, 1.0f);
            processor->setMix(1.0f);
            const auto input = mfx_test::noise(2048, 0.5f);
            const auto output = render(*processor, input, 48000.0);
            MFX_CHECK_NEAR(maxDifference(output, input), 0.0, 2.0e-5);
        });
    }
}

} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::srand(0x4d46);
    testFactoryConstruction();
    testDescriptors();
    testParameterRanges();
    testSilence();
    testDefaultSignalSafety();
    testExtremeParameterSignals();
    testBlockIndependence();
    testMidRunSampleRateChange();
    testResetAndStateRestore();
    testZeroMix();
    testMonoSymmetry();
    testLinearUnityUtilities();
    return mfx_test::finish();
}
