// What the controls promise, measured on the processor:
//   - the LFO wobbles pitch, filter or volume at its own rate, whatever the
//     block size, and does nothing when its target is "none"
//   - the phaser does not raise the level
//   - an effect chosen from the audio thread arrives without being built there
//   - zone edits survive saving, in projects and in user presets
//   - a factory preset brings its LFO target and drops old realism settings
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include "plugin_processor.h"
#include "fx_engine.h"
#include "preset_data.h"
#include "sample_player.h"
#include "synth_engine.h"
#include "user_preset_manager.h"
#include <cmath>
#include <cstdio>
#include <memory>
#include <thread>

using namespace opensynth;

static int g_failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                               \
        }                                                               \
    } while (0)

static void set(OpenSynthProcessor& proc, const char* id, float value)
{
    auto* p = proc.getParameters().getParameter(id);
    CHECK(p != nullptr);
    if (p != nullptr) p->setValueNotifyingHost(p->convertTo0to1(value));
}
static float get(OpenSynthProcessor& proc, const char* id) { return *proc.getParameters().getRawParameterValue(id); }

static void plainPatch(OpenSynthProcessor& proc, float waveform)
{
    proc.setOutputLimiterEnabled(false);
    set(proc, "osc1Waveform", waveform);
    set(proc, "osc1Volume", 0.5f);
    set(proc, "osc2Volume", 0.0f);
    set(proc, "sampleMix", 0.0f);
    set(proc, "filterCutoff", 1000.0f);
    set(proc, "filterResonance", 0.0f);
    set(proc, "filterEnvAmt", 0.0f);
    set(proc, "ampAttack", 1.0f);
    set(proc, "ampSustain", 1.0f);
    for (const char* id : {"fx1Type", "fx2Type", "fx3Type"}) set(proc, id, 0.0f);
}

static std::vector<float> render(OpenSynthProcessor& proc, int note, int numBlocks, int blockSize)
{
    std::vector<float> out;
    juce::AudioBuffer<float> buffer(2, blockSize);
    for (int b = 0; b < numBlocks; ++b)
    {
        juce::MidiBuffer midi;
        if (b == 0) midi.addEvent(juce::MidiMessage::noteOn(1, note, 0.8f), 0);
        buffer.clear();
        proc.processBlock(buffer, midi);
        out.insert(out.end(), buffer.getReadPointer(0), buffer.getReadPointer(0) + blockSize);
    }
    return out;
}

// Level, or the number of zero crossings (pitch), in 20 ms windows.
static std::vector<double> track(const std::vector<float>& x, bool pitch)
{
    std::vector<double> out;
    for (size_t start = 9600; start + 960 <= x.size(); start += 960)
    {
        double sum = 0;
        for (size_t i = start; i < start + 960; ++i)
            sum += pitch ? (x[i - 1] < 0.0f && x[i] >= 0.0f ? 1.0 : 0.0) : (double)x[i] * x[i];
        out.push_back(pitch ? sum : std::sqrt(sum / 960));
    }
    return out;
}
static double spread(const std::vector<double>& t)
{
    const auto [lo, hi] = std::minmax_element(t.begin(), t.end());
    return *hi / std::max(1.0e-9, *lo);
}
// Up-crossings of the middle: LFO cycles.
static int cycles(const std::vector<double>& t)
{
    const auto [lo, hi] = std::minmax_element(t.begin(), t.end());
    const double low = *lo + (*hi - *lo) * 0.35, high = *lo + (*hi - *lo) * 0.65;
    int n = 0; bool up = t.front() > high;
    for (double v : t) { if (!up && v > high) { up = true; ++n; } else if (up && v < low) up = false; }
    return n;
}

static std::vector<float> lfoRender(float target, float depth, int blockSize)
{
    OpenSynthProcessor proc;
    proc.setPlayConfigDetails(0, 2, 48000.0, blockSize);
    proc.prepareToPlay(48000.0, blockSize);
    plainPatch(proc, target == 2.0f ? 1.0f : 0.0f);
    if (target != 2.0f) set(proc, "filterCutoff", 20000.0f);
    set(proc, "lfo1Rate", 5.0f);
    set(proc, "lfo1Depth", depth);
    set(proc, "lfo1Target", target);
    return render(proc, target == 1.0f ? 96 : 57, 96000 / blockSize, blockSize);
}

int main()
{
    juce::ScopedJuceInitialiser_GUI init;

    // ── LFO ────────────────────────────────────────────────────────────
    for (int blockSize : {64, 512})
    {
        const auto pitch = track(lfoRender(1.0f, 1.0f, blockSize), true);
        const auto filter = track(lfoRender(2.0f, 0.8f, blockSize), false);
        const auto volume = track(lfoRender(3.0f, 0.8f, blockSize), false);
        std::printf("LFO 5 Hz for 1.8 s, blocks of %d: pitch x%.3f %d cycles, filter x%.2f %d cycles, volume x%.2f %d cycles\n", blockSize,
                    spread(pitch), cycles(pitch), spread(filter), cycles(filter), spread(volume), cycles(volume));
        CHECK(spread(pitch) > 1.08 && spread(pitch) < 1.18); // one semitone each way
        CHECK(std::abs(cycles(pitch) - 9) <= 1);
        CHECK(spread(filter) > 1.3);
        CHECK(std::abs(cycles(filter) - 9) <= 1);
        CHECK(spread(volume) > 3.0);
        CHECK(std::abs(cycles(volume) - 9) <= 1);
    }
    CHECK(lfoRender(0.0f, 1.0f, 256) == lfoRender(0.0f, 0.0f, 256)); // no target, no effect

    // ── Phaser: audible, but no louder ─────────────────────────────────
    {
        auto level = [](bool on, float mix, float feedback) {
            OpenSynthProcessor proc;
            proc.setPlayConfigDetails(0, 2, 48000.0, 512);
            proc.prepareToPlay(48000.0, 512);
            plainPatch(proc, 1.0f);
            set(proc, "filterCutoff", 20000.0f);
            set(proc, "fx1Type", 4.0f);
            set(proc, "fx1Enabled", on ? 1.0f : 0.0f);
            set(proc, "fx1Param0", 0.3f); set(proc, "fx1Param1", 0.8f);
            set(proc, "fx1Param2", feedback); set(proc, "fx1Param3", mix);
            const auto x = render(proc, 45, 180, 512);
            double sum = 0; for (size_t i = 9600; i < x.size(); ++i) sum += (double)x[i] * x[i];
            return std::sqrt(sum / (double)(x.size() - 9600));
        };
        const double dry = level(false, 0.5f, 0.5f);
        for (float mix : {0.25f, 0.5f, 1.0f})
            for (float feedback : {0.0f, 0.5f, 1.0f})
            {
                const double change = 20.0 * std::log10(level(true, mix, feedback) / dry);
                std::printf("phaser mix %.2f feedback %.1f: level %+.1f dB\n", mix, feedback, change);
                CHECK(change < 3.0 && change > -9.0);
                if (mix < 1.0f) CHECK(std::abs(change) > 0.5); // audible: the notches take level
            }
    }

    // ── Effect changed by automation, on the audio thread ──────────────
    {
        OpenSynthProcessor proc;
        proc.setPlayConfigDetails(0, 2, 48000.0, 512);
        proc.prepareToPlay(48000.0, 512);
        plainPatch(proc, 1.0f);
        auto slotType = [&proc] { return proc.getLoadedEffectType(1); };
        set(proc, "fx1Type", 42.0f);
        CHECK(slotType() == 42); // from the window: at once
        int during = -1;
        std::thread audio([&] {
            set(proc, "fx1Type", 17.0f);
            render(proc, 60, 4, 512);
            during = slotType();
        });
        audio.join();
        CHECK(during == 42); // the audio thread did not build it
        juce::Timer::callAfterDelay(200, [] { juce::MessageManager::getInstance()->stopDispatchLoop(); });
        juce::MessageManager::getInstance()->runDispatchLoop();
        CHECK(slotType() == 17);
    }

    // ── Zone edits are saved ───────────────────────────────────────────
    {
        auto folder = juce::File::createTempFile("open-synth-zones");
        folder.createDirectory();
        const auto file = folder.getChildFile("tone.wav");
        {
            juce::AudioBuffer<float> tone(1, 4800);
            for (int i = 0; i < 4800; ++i) tone.setSample(0, i, 0.5f * std::sin((float)i * 0.05f));
            juce::WavAudioFormat wav;
            auto stream = file.createOutputStream();
            std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(stream.get(), 48000.0, 1, 16, {}, 0));
            CHECK(writer != nullptr);
            if (writer != nullptr) { stream.release(); writer->writeFromAudioSampleBuffer(tone, 0, 4800); }
        }
        OpenSynthProcessor src;
        src.prepareToPlay(48000.0, 512);
        CHECK(src.loadFactoryPreset(0));
        CHECK(src.loadSampleFile(file));
        CHECK(src.getZoneEdits().isEmpty());
        src.withSamplePlayerLocked([&src](SamplePlayer* p) {
            p->getZones()[0]->rootNote = 48; p->getZones()[0]->minNote = 40; p->getZones()[0]->maxNote = 55;
            p->getZones()[0]->maxVelocity = 0.5f; p->getZones()[0]->loopEnabled = true;
            src.markZonesEdited();
        });
        auto edited = [](OpenSynthProcessor& proc) {
            bool ok = false;
            proc.withSamplePlayerLocked([&ok](SamplePlayer* p) {
                if (p == nullptr || p->zoneCount() != 1) return;
                const auto& z = *p->getZones()[0];
                ok = z.rootNote == 48 && z.minNote == 40 && z.maxNote == 55 && std::abs(z.maxVelocity - 0.5f) < 1e-6f && z.loopEnabled;
            });
            return ok;
        };
        juce::MemoryBlock state;
        src.getStateInformation(state);
        OpenSynthProcessor project;
        project.setStateInformation(state.getData(), (int)state.getSize());
        CHECK(edited(project));

        UserPresetManager manager(folder);
        CHECK(manager.savePreset("Zones", "Custom", {}, src.getParameters()));
        const auto presets = manager.getUserPresets();
        CHECK(presets.size() == 1);
        OpenSynthProcessor other;
        CHECK(other.applyUserPreset(presets.front()));
        CHECK(edited(other));

        // the same samples without edits come back untouched, a deleted zone stays deleted
        auto plain = presets.front();
        plain.zones = {};
        CHECK(other.applyUserPreset(plain));
        CHECK(!edited(other) && other.getZoneEdits().isEmpty());
        plain.zones = "[]";
        CHECK(other.applyUserPreset(plain));
        other.withSamplePlayerLocked([](SamplePlayer* p) { CHECK(p != nullptr && p->zoneCount() == 0); });
        CHECK(other.getZoneEdits() == "[]");
        folder.deleteRecursively();
    }

    // ── Tremolo: a short sound out of silence keeps its attack ─────────
    {
        auto hit = [](float depth, int silentBlocks) {
            OpenSynthProcessor proc;
            proc.setPlayConfigDetails(0, 2, 48000.0, 256);
            proc.prepareToPlay(48000.0, 256);
            plainPatch(proc, 0.0f);
            set(proc, "lfo1Rate", 12.0f); set(proc, "lfo1Depth", depth); set(proc, "lfo1Target", 3.0f);
            juce::AudioBuffer<float> buffer(2, 256);
            for (int i = 0; i < silentBlocks; ++i) { juce::MidiBuffer none; buffer.clear(); proc.processBlock(buffer, none); }
            const auto x = render(proc, 69, 6, 256); // 32 ms
            double sum = 0; for (float v : x) sum += (double)v * v;
            return 10.0 * std::log10(sum);
        };
        const double plain = hit(0.0f, 0);
        for (int silent : {0, 5, 8, 11})
            CHECK(hit(0.8f, silent) - plain > -4.0);
        CHECK(std::abs(hit(0.8f, 0) - hit(0.8f, 9)) < 0.01); // the same every time
    }

    // ── Factory presets: LFO target set, old realism settings dropped ──
    {
        OpenSynthProcessor proc;
        int lfo = 0;
        for (int i = 0; i < getNumFactoryPresets() && lfo < 5; ++i)
        {
            const auto* p = getFactoryPreset(i);
            if (p->sampleMix > 0.0f || p->lfo1Target == 0) continue;
            set(proc, "realismBodyType", 3.0f);
            set(proc, "realismBodyMix", 0.7f);
            CHECK(proc.loadFactoryPreset(i));
            CHECK(static_cast<int>(get(proc, "lfo1Target")) == p->lfo1Target);
            CHECK(get(proc, "realismBodyType") == 0.0f && get(proc, "realismBodyMix") == 0.0f);
            ++lfo;
        }
        CHECK(lfo == 5);
    }

    std::printf(g_failures == 0 ? "modulation_test: OK\n" : "modulation_test: %d FAILED\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
