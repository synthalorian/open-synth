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
                // Processors store physical units and clamp to the descriptor bounds.
                // The plugin maps its 0-1 knobs through mapNormalized before calling
                // setParam, so a 0-1 host value is not an out-of-range physical input.
                processor->setParam(index, parameter.minValue - margin);
                {
                    const float got = processor->getParam(index);
                    MFX_CHECK(std::isfinite(got));
                    MFX_CHECK_NEAR(got, parameter.minValue, tolerance);
                }
                processor->setParam(index, parameter.maxValue + margin);
                {
                    const float got = processor->getParam(index);
                    MFX_CHECK(std::isfinite(got));
                    MFX_CHECK_NEAR(got, parameter.maxValue, tolerance);
                }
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

class AffineProcessor : public FxProcessor {
public:
    AffineProcessor(float gainLeft, float gainRight, float offsetLeft, float offsetRight,
                    int* calls = nullptr, int* resets = nullptr, int* destructions = nullptr)
        : FxProcessor(FxType::Equalizer), gainLeft_(gainLeft), gainRight_(gainRight),
          offsetLeft_(offsetLeft), offsetRight_(offsetRight), calls_(calls), resets_(resets),
          destructions_(destructions) {
        setEnabled(true);
    }

    ~AffineProcessor() override {
        if (destructions_) ++*destructions_;
    }

    void process(float& left, float& right, double) override {
        if (calls_) ++*calls_;
        left = gainLeft_ * left + offsetLeft_;
        right = gainRight_ * right + offsetRight_;
    }

    void reset() override {
        if (resets_) ++*resets_;
    }

    void setParam(int, float) override {}
    float getParam(int) const override { return 0.0f; }
    int paramCount() const override { return 0; }
    const char* paramName(int) const override { return ""; }

private:
    float gainLeft_;
    float gainRight_;
    float offsetLeft_;
    float offsetRight_;
    int* calls_;
    int* resets_;
    int* destructions_;
};

void testEmptyDisabledAndBypassedSlots() {
    mfx_test::runCase("engine/empty slots are bit-exact", [] {
        FxEngine engine;
        float left = 0.25f;
        float right = -0.75f;
        const float dryLeft = left;
        const float dryRight = right;
        engine.process(left, right, 48000.0);
        MFX_CHECK(std::memcmp(&left, &dryLeft, sizeof left) == 0);
        MFX_CHECK(std::memcmp(&right, &dryRight, sizeof right) == 0);
    });

    mfx_test::runCase("engine/disabled and bypassed slots are bit-exact", [] {
        FxEngine engine;
        int calls = 0;
        engine.setSlotProcessor(0, new AffineProcessor(1.0f, 1.0f, 1.0f, -1.0f, &calls));
        engine.setSlotEnabled(0, false);
        float left = 0.25f;
        float right = -0.75f;
        engine.process(left, right, 48000.0);
        MFX_CHECK_NEAR(left, 0.25, 0.0);
        MFX_CHECK_NEAR(right, -0.75, 0.0);
        MFX_CHECK(calls == 0);

        engine.setSlotEnabled(0, true);
        engine.setSlotBypassed(0, true);
        engine.process(left, right, 48000.0);
        MFX_CHECK_NEAR(left, 0.25, 0.0);
        MFX_CHECK_NEAR(right, -0.75, 0.0);
        MFX_CHECK(calls == 0);

        engine.setSlotBypassed(0, false);
        engine.process(left, right, 48000.0);
        MFX_CHECK_NEAR(left, 1.25, 0.0);
        MFX_CHECK_NEAR(right, -1.75, 0.0);
        MFX_CHECK(calls == 1);
        MFX_CHECK(engine.activeSlotCount() == 1);
    });
}

void testSeriesOrdering() {
    mfx_test::runCase("engine/series matches manual A then B", [] {
        FxEngine engine;
        engine.setSlotProcessor(0, new AffineProcessor(1.0f, 1.0f, 1.0f, 2.0f));
        engine.setSlotProcessor(1, new AffineProcessor(2.0f, 3.0f, 0.0f, 0.0f));
        AffineProcessor a(1.0f, 1.0f, 1.0f, 2.0f);
        AffineProcessor b(2.0f, 3.0f, 0.0f, 0.0f);
        float engineLeft = 1.0f;
        float engineRight = -2.0f;
        float manualLeft = engineLeft;
        float manualRight = engineRight;
        engine.process(engineLeft, engineRight, 48000.0);
        a.process(manualLeft, manualRight, 48000.0);
        b.process(manualLeft, manualRight, 48000.0);
        MFX_CHECK_NEAR(engineLeft, manualLeft, 0.0);
        MFX_CHECK_NEAR(engineRight, manualRight, 0.0);
        MFX_CHECK_NEAR(engineLeft, 4.0, 0.0);
        MFX_CHECK_NEAR(engineRight, 0.0, 0.0);
    });

    mfx_test::runCase("engine/series order is non-commuting", [] {
        FxEngine engine;
        engine.setSlotProcessor(0, new AffineProcessor(2.0f, 3.0f, 0.0f, 0.0f));
        engine.setSlotProcessor(1, new AffineProcessor(1.0f, 1.0f, 1.0f, 2.0f));
        float left = 1.0f;
        float right = -2.0f;
        engine.process(left, right, 48000.0);
        MFX_CHECK_NEAR(left, 3.0, 0.0);
        MFX_CHECK_NEAR(right, -4.0, 0.0);
    });
}

void testParallelMfxRouting() {
    mfx_test::runCase("engine/parallel MFX weighted sum and post chain", [] {
        FxEngine engine;
        engine.setRouting(FxRouting::PARALLEL_MFX);
        engine.setSlotProcessor(0, new AffineProcessor(0.0f, 0.0f, 0.2f, -0.4f));
        engine.setSlotProcessor(1, new AffineProcessor(2.0f, 2.0f, 0.0f, 0.0f));
        engine.setSlotProcessor(3, new AffineProcessor(1.0f, 1.0f, 0.1f, -0.2f));
        engine.setSlotProcessor(4, new AffineProcessor(2.0f, 3.0f, 0.0f, 0.0f));
        engine.setBusGain(0, 0.5f);
        engine.setBusGain(1, 1.0f);
        engine.setBusGain(2, 2.0f);
        engine.setBusGain(3, 17.0f);
        engine.setBusGain(4, 23.0f);
        float left = 0.4f;
        float right = -0.8f;
        engine.process(left, right, 48000.0);
        const double expectedLeft = ((0.2 * 0.5 + 0.8 + 0.4 * 2.0) / 3.5 + 0.1) * 2.0;
        const double expectedRight = ((-0.4 * 0.5 - 1.6 - 0.8 * 2.0) / 3.5 - 0.2) * 3.0;
        MFX_CHECK_NEAR(left, expectedLeft, 1.0e-6);
        MFX_CHECK_NEAR(right, expectedRight, 1.0e-6);
        for (int bus = 0; bus < MAX_FX_SLOTS; ++bus) {
            MFX_CHECK_NEAR(engine.busGain(bus), bus == 0 ? 0.5 : bus == 1 ? 1.0 : bus == 2 ? 2.0 : bus == 3 ? 17.0 : 23.0, 0.0);
        }
        MFX_CHECK_NEAR(engine.busGain(-1), 1.0, 0.0);
        MFX_CHECK_NEAR(engine.busGain(MAX_FX_SLOTS), 1.0, 0.0);
    });

    mfx_test::runCase("engine/parallel MFX zero gains", [] {
        FxEngine engine;
        engine.setRouting(FxRouting::PARALLEL_MFX);
        engine.setSlotProcessor(0, new AffineProcessor(0.0f, 0.0f, 1.0f, 1.0f));
        for (int bus = 0; bus < MAX_MFX_SLOTS; ++bus) engine.setBusGain(bus, 0.0f);
        float left = 0.25f;
        float right = -0.5f;
        engine.process(left, right, 48000.0);
        MFX_CHECK_NEAR(left, 0.0, 0.0);
        MFX_CHECK_NEAR(right, 0.0, 0.0);
    });
}

void testParallelFullRouting() {
    mfx_test::runCase("engine/parallel full weighted sum", [] {
        FxEngine engine;
        engine.setRouting(FxRouting::PARALLEL_FULL);
        const std::array<float, MAX_FX_SLOTS> gains{0.5f, 1.0f, 1.5f, 2.0f, 2.5f};
        for (int slot = 0; slot < MAX_FX_SLOTS; ++slot) {
            const float offset = static_cast<float>(slot + 1) * 0.1f;
            engine.setSlotProcessor(slot, new AffineProcessor(0.0f, 0.0f, offset, -offset));
            engine.setBusGain(slot, gains[static_cast<size_t>(slot)]);
        }
        float left = 9.0f;
        float right = -9.0f;
        engine.process(left, right, 48000.0);
        double expectedLeft = 0.0;
        double expectedRight = 0.0;
        double gainSum = 0.0;
        for (int slot = 0; slot < MAX_FX_SLOTS; ++slot) {
            const double offset = (slot + 1) * 0.1;
            expectedLeft += offset * gains[static_cast<size_t>(slot)];
            expectedRight -= offset * gains[static_cast<size_t>(slot)];
            gainSum += gains[static_cast<size_t>(slot)];
        }
        MFX_CHECK_NEAR(left, expectedLeft / gainSum, 1.0e-6);
        MFX_CHECK_NEAR(right, expectedRight / gainSum, 1.0e-6);
    });
}

void testMasterControls() {
    mfx_test::runCase("engine/master enable and mix", [] {
        FxEngine engine;
        int calls = 0;
        engine.setSlotProcessor(0, new AffineProcessor(1.0f, 1.0f, 1.0f, -1.0f, &calls));
        engine.setMasterMix(0.0f);
        float left = 0.25f;
        float right = -0.75f;
        engine.process(left, right, 48000.0);
        MFX_CHECK_NEAR(left, 0.25, 0.0);
        MFX_CHECK_NEAR(right, -0.75, 0.0);

        engine.setMasterMix(0.25f);
        engine.process(left, right, 48000.0);
        MFX_CHECK_NEAR(left, 0.5, 1.0e-6);
        MFX_CHECK_NEAR(right, -1.0, 1.0e-6);
        MFX_CHECK(calls == 2);

        engine.setMasterEnabled(false);
        engine.process(left, right, 48000.0);
        MFX_CHECK_NEAR(left, 0.5, 0.0);
        MFX_CHECK_NEAR(right, -1.0, 0.0);
        MFX_CHECK(calls == 2);
        MFX_CHECK(!engine.masterEnabled());
        MFX_CHECK_NEAR(engine.masterMix(), 0.25, 0.0);
    });
}

void testSlotLifetimeResetAndInvalidIndices() {
    mfx_test::runCase("engine/slot replacement and reset", [] {
        int destructions = 0;
        int resets = 0;
        {
            FxEngine engine;
            engine.setSlotProcessor(0, new AffineProcessor(1.0f, 1.0f, 0.0f, 0.0f,
                                                             nullptr, &resets, &destructions));
            engine.setSlotProcessor(0, new AffineProcessor(1.0f, 1.0f, 0.0f, 0.0f,
                                                             nullptr, &resets, &destructions));
            MFX_CHECK(destructions == 1);
            engine.reset();
            MFX_CHECK(resets == 1);
            auto invalid = std::make_unique<AffineProcessor>(1.0f, 1.0f, 0.0f, 0.0f);
            engine.setSlotProcessor(-1, invalid.get());
            engine.setSlotProcessor(MAX_FX_SLOTS, invalid.get());
            engine.setSlotEnabled(-1, true);
            engine.setSlotEnabled(MAX_FX_SLOTS, true);
            engine.setSlotBypassed(-1, true);
            engine.setSlotBypassed(MAX_FX_SLOTS, true);
            engine.setSlotParam(-1, 0, 1.0f);
            engine.setSlotParam(MAX_FX_SLOTS, 0, 1.0f);
            std::array<float, MAX_FX_PARAMS> values{};
            values.fill(0.75f);
            engine.getSlotParams(-1, values.data(), MAX_FX_PARAMS);
            MFX_CHECK_NEAR(values[0], 0.75, 0.0);
            engine.setBusGain(-1, 0.0f);
            engine.setBusGain(MAX_FX_SLOTS, 0.0f);
        }
        MFX_CHECK(destructions == 2);
    });
}

void testNormalizedParametersAndEngineState() {
    for (int type = 1; type < NUM_FX_TYPES; ++type) {
        mfx_test::runCase(effectCaseName(type, "normalized engine state").c_str(), [type] {
            const auto descriptor = FxProcessor::getDescriptor(type);
            for (int index = 0; index < descriptor.numParams; ++index) {
                const auto& parameter = descriptor.params[index];
                const float span = parameter.maxValue - parameter.minValue;
                const float tolerance = std::max(1.0e-5f, std::abs(span) * 1.0e-5f);
                MFX_CHECK_NEAR(FxProcessor::mapNormalized(type, index, 0.0f), parameter.minValue, tolerance);
                MFX_CHECK_NEAR(FxProcessor::mapNormalized(type, index, 1.0f), parameter.maxValue, tolerance);
                if (FxProcessor::usesLogTaper(parameter)) {
                    const float geometric = std::sqrt(parameter.minValue * parameter.maxValue);
                    MFX_CHECK_NEAR(FxProcessor::mapNormalized(type, index, 0.5f), geometric, tolerance);
                } else {
                    const float midpoint = parameter.minValue + 0.5f * span;
                    MFX_CHECK_NEAR(FxProcessor::mapNormalized(type, index, 0.5f), midpoint, tolerance);
                }
                MFX_CHECK_NEAR(FxProcessor::mapNormalized(type, index, -0.5f), parameter.minValue, tolerance);
                MFX_CHECK_NEAR(FxProcessor::mapNormalized(type, index, 1.5f), parameter.maxValue, tolerance);
                const float normalized = FxProcessor::unmapNormalized(type, index, parameter.defaultValue);
                MFX_CHECK_NEAR(FxProcessor::mapNormalized(type, index, normalized), parameter.defaultValue, tolerance);
                MFX_CHECK_NEAR(FxProcessor::unmapNormalized(type, index,
                    FxProcessor::mapNormalized(type, index, 0.37f)), 0.37f, 1.0e-5);
            }

            FxEngine engine;
            auto processor = createProcessor(type);
            MFX_CHECK(processor != nullptr);
            if (!processor) return;
            engine.setSlotProcessor(0, processor.release());
            engine.setSlotEnabled(0, true);
            std::array<float, MAX_FX_PARAMS> saved{};
            for (int index = 0; index < descriptor.numParams; ++index) {
                const float normalized = FxProcessor::unmapNormalized(type, index,
                                                                      descriptor.params[index].defaultValue);
                engine.setSlotParamNormalized(0, type, index, normalized);
            }
            engine.getSlotParams(0, saved.data(), MAX_FX_PARAMS);
            for (int index = 0; index < descriptor.numParams; ++index) {
                const float span = descriptor.params[index].maxValue - descriptor.params[index].minValue;
                MFX_CHECK_NEAR(saved[static_cast<size_t>(index)], descriptor.params[index].defaultValue,
                               std::max(1.0e-5f, std::abs(span) * 1.0e-5f));
            }

            auto reference = createProcessor(type);
            MFX_CHECK(reference != nullptr);
            if (!reference) return;
            for (int index = 0; index < descriptor.numParams; ++index) {
                engine.setSlotParam(0, index, index % 2 == 0
                    ? descriptor.params[index].minValue : descriptor.params[index].maxValue);
            }
            for (int index = 0; index < descriptor.numParams; ++index) {
                engine.setSlotParam(0, index, saved[static_cast<size_t>(index)]);
                reference->setParam(index, saved[static_cast<size_t>(index)]);
            }
            engine.reset();
            reference->reset();
            engine.slot(0).processor->setSampleRate(48000.0);
            reference->setSampleRate(48000.0);
            const auto input = mfx_test::noise(256, 0.5f);
            float difference = 0.0f;
            std::srand(0x4d46);
            std::vector<mfx_test::Stereo> referenceOutput;
            for (auto sample : input) {
                reference->process(sample.left, sample.right, 48000.0);
                referenceOutput.push_back(sample);
            }
            std::srand(0x4d46);
            for (size_t index = 0; index < input.size(); ++index) {
                auto sample = input[index];
                engine.process(sample.left, sample.right, 48000.0);
                difference = std::max({difference,
                                       std::abs(sample.left - referenceOutput[index].left),
                                       std::abs(sample.right - referenceOutput[index].right)});
            }
            MFX_CHECK_NEAR(difference, 0.0, 1.0e-6);
            MFX_CHECK(engine.activeSlotCount() == 1);
            engine.setSlotEnabled(0, false);
            engine.setSlotBypassed(0, true);
            MFX_CHECK(engine.activeSlotCount() == 1);
        });
    }
}

bool intentionalCrossfeed(int type) {
    switch (static_cast<FxType>(type)) {
    case FxType::Reverb:
    case FxType::Rotary:
    case FxType::PingPongDelay:
    case FxType::SpringReverb:
    case FxType::GatedReverb:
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
    case FxType::StereoImager:
    case FxType::GrainDelay:
        return true;
    default:
        return false;
    }
}

void testLeftOnlyStereoImages() {
    for (int type = 1; type < NUM_FX_TYPES; ++type) {
        mfx_test::runCase(effectCaseName(type, "left-only image").c_str(), [type] {
            auto processor = createProcessor(type);
            MFX_CHECK(processor != nullptr);
            if (!processor) return;
            setDescriptorDefaults(*processor, type);
            if (type == 52) processor->setParam(2, 0.0f);
            if (type == 53) {
                processor->setParam(0, 0.0f);
                processor->setParam(1, 0.0f);
            }
            if (type == 54) processor->setParam(1, 0.0f);
            auto input = mfx_test::sine(4096, 48000.0, 440.0, 0.75f);
            for (auto& sample : input) sample.right = 0.0f;
            const auto output = render(*processor, input, 48000.0, 48000);
            checkSignalStats(analyze(output, input.size()));
            if (!intentionalCrossfeed(type)) {
                float rightPeak = 0.0f;
                for (const auto& sample : output) rightPeak = std::max(rightPeak, std::abs(sample.right));
                MFX_CHECK(rightPeak < 1.0e-8f);
                if (rightPeak >= 1.0e-8f) std::fprintf(stderr, "    unexpected right-channel peak=%g\n", rightPeak);
            }
        });
    }
}

std::vector<mfx_test::Stereo> renderParameterStep(int type, int parameter, float target,
                                                   bool change, size_t& changeIndex) {
    auto processor = createProcessor(type);
    if (!processor) return {};
    setDescriptorDefaults(*processor, type);
    processor->setSampleRate(48000.0);
    const auto input = mfx_test::sine(1536, 48000.0, 440.0, 0.75f);
    changeIndex = 1024;
    std::srand(0x4d46);
    std::vector<mfx_test::Stereo> output;
    output.reserve(input.size());
    for (size_t index = 0; index < input.size(); ++index) {
        if (change && index == changeIndex) processor->setParam(parameter, target);
        auto sample = input[index];
        processor->process(sample.left, sample.right, 48000.0);
        output.push_back(sample);
    }
    return output;
}

void testParameterSteps() {
    for (int type = 1; type < NUM_FX_TYPES; ++type) {
        mfx_test::runCase(effectCaseName(type, "parameter steps").c_str(), [type] {
            const auto descriptor = FxProcessor::getDescriptor(type);
            for (int parameter = 0; parameter < descriptor.numParams; ++parameter) {
                const auto& range = descriptor.params[parameter];
                const float span = range.maxValue - range.minValue;
                const float target = range.defaultValue + (range.defaultValue <= (range.minValue + range.maxValue) * 0.5f ? 0.1f : -0.1f) * span;
                size_t changeIndex = 0;
                size_t baselineChangeIndex = 0;
                const auto changed = renderParameterStep(type, parameter, target, true, changeIndex);
                const auto baseline = renderParameterStep(type, parameter, target, false, baselineChangeIndex);
                MFX_CHECK(changed.size() == baseline.size() && changeIndex == baselineChangeIndex);
                if (changed.empty() || baseline.size() != changed.size()) return;
                const size_t begin = changeIndex > 0 ? changeIndex - 1 : 0;
                const size_t end = std::min(changed.size(), changeIndex + 64);
                float changedStep = 0.0f;
                float baselineStep = 0.0f;
                for (size_t index = begin + 1; index < end; ++index) {
                    changedStep = std::max({changedStep,
                        std::abs(changed[index].left - changed[index - 1].left),
                        std::abs(changed[index].right - changed[index - 1].right)});
                    baselineStep = std::max({baselineStep,
                        std::abs(baseline[index].left - baseline[index - 1].left),
                        std::abs(baseline[index].right - baseline[index - 1].right)});
                }
                const float bound = std::max(0.5f, baselineStep * 8.0f + 0.1f);
                MFX_CHECK(std::isfinite(changedStep) && changedStep <= bound);
                if (!(std::isfinite(changedStep) && changedStep <= bound)) {
                    std::fprintf(stderr, "    parameter %d (%s): step=%g baseline=%g bound=%g target=%g\n",
                                 parameter, range.name, changedStep, baselineStep, bound, target);
                }
            }
        });
    }
}

// Legacy Delay timing: the delay line is interleaved (L, R per frame), and the
// write position advances by two entries per frame. The requested delay in
// frames is delayTimeMs * sampleRate / 1000, so the read offset in buffer
// entries must be twice that. Checks the first echo of an impulse on both
// channels at three sample rates, including odd frame counts (44.1 kHz, 300 ms).
void testLegacyDelayTiming() {
    constexpr std::array<double, 3> sampleRates{44100.0, 48000.0, 96000.0};
    constexpr std::array<float, 3> delayTimesMs{100.0f, 250.0f, 300.0f};
    for (double sampleRate : sampleRates) {
        for (float delayMs : delayTimesMs) {
            char name[96];
            std::snprintf(name, sizeof name, "legacy delay/timing %.0f ms@%d",
                          delayMs, static_cast<int>(sampleRate));
            mfx_test::runCase(name, [sampleRate, delayMs] {
                auto processor = createProcessor(static_cast<int>(FxType::Delay));
                MFX_CHECK(processor != nullptr);
                if (!processor) return;
                processor->setSampleRate(sampleRate);
                processor->setParam(0, delayMs);  // Time, ms (physical units)
                processor->setParam(1, 0.0f);     // Feedback
                processor->setParam(2, 1.0f);     // Mix: fully wet
                processor->reset();
                const long expected = std::lround(delayMs * 0.001 * sampleRate);
                const long count = expected * 2 + 64;
                long firstLeft = -1;
                long firstRight = -1;
                for (long index = 0; index < count; ++index) {
                    float left = index == 0 ? 1.0f : 0.0f;
                    float right = index == 0 ? 0.5f : 0.0f;
                    processor->process(left, right, sampleRate);
                    if (index > 0 && firstLeft < 0 && std::fabs(left) > 1.0e-3f) firstLeft = index;
                    if (index > 0 && firstRight < 0 && std::fabs(right) > 1.0e-3f) firstRight = index;
                }
                MFX_CHECK(firstLeft >= 0 && std::labs(firstLeft - expected) <= 1);
                MFX_CHECK(firstRight >= 0 && std::labs(firstRight - expected) <= 1);
                if (!(firstLeft >= 0 && std::labs(firstLeft - expected) <= 1)
                    || !(firstRight >= 0 && std::labs(firstRight - expected) <= 1)) {
                    std::fprintf(stderr,
                                 "    legacy delay %.0f ms@%.0f: expected echo at %ld frames, got L=%ld R=%ld\n",
                                 delayMs, sampleRate, expected, firstLeft, firstRight);
                }
            });
        }
    }
}

} // namespace

int main() {
    // MSVC's setvbuf rejects _IOLBF with size 0 (invalid parameter, fast-fail
    // 0xc0000409), so request full buffering with an explicit size. runCase
    // flushes after every case, which keeps output ordered if a case crashes.
    std::setvbuf(stdout, nullptr, _IOFBF, 1 << 16);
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
    testLeftOnlyStereoImages();
    testParameterSteps();
    testEmptyDisabledAndBypassedSlots();
    testSeriesOrdering();
    testParallelMfxRouting();
    testParallelFullRouting();
    testMasterControls();
    testSlotLifetimeResetAndInvalidIndices();
    testNormalizedParametersAndEngineState();
    testLegacyDelayTiming();
    return mfx_test::finish();
}
