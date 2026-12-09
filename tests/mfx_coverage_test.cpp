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

} // namespace

int main() {
    std::srand(0x4d46);
    testFactoryConstruction();
    testDescriptors();
    testParameterRanges();
    return mfx_test::finish();
}
