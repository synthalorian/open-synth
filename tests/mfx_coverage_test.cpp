#include "mfx_test_util.h"

#include "fx_engine.h"
#include "synth_engine.h"

using namespace opensynth;

namespace {

void testModernFactoryConstruction() {
    mfx_test::runCase("factory/modern construction", [] {
        SynthEngine engine(48000.0, 256);
        for (int type = 8; type < NUM_FX_TYPES; ++type) {
            std::unique_ptr<FxProcessor> processor(engine.createFxProcessor(type));
            MFX_CHECK(processor != nullptr);
            if (processor) {
                MFX_CHECK(static_cast<int>(processor->type()) == type);
            }
            MFX_CHECK(FxProcessor::getDescriptor(type).name != nullptr);
        }
    });
}

} // namespace

int main() {
    std::srand(0x4d46);
    testModernFactoryConstruction();
    return mfx_test::finish();
}
