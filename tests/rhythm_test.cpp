// Rhythm section: the patterns are well formed, hits land on their sample at
// any buffer size, it follows the host, fills work, and it leaves the sound
// presets alone.
#include <juce_audio_processors/juce_audio_processors.h>
#include "drum_kit_mapping.h"
#include "plugin_processor.h"
#include "rhythm_machine.h"
#include "user_preset_manager.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>
#include <string>
#include <vector>

using namespace opensynth;

static int g_failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                               \
        }                                                               \
    } while (0)

using Settings = RhythmMachine::Settings;

// Runs a machine; host.beat is moved along when the host plays.
static std::vector<float> run(RhythmMachine& m, Settings s, int samples, const std::vector<int>& blocks,
                              RhythmMachine::Host host = {}, double rate = 48000.0)
{
    std::vector<float> left((size_t)samples, 0.0f), right((size_t)samples, 0.0f);
    int pos = 0;
    for (size_t i = 0; pos < samples; ++i)
    {
        const int n = std::min(blocks[i % blocks.size()], samples - pos);
        m.process(left.data() + pos, right.data() + pos, n, s, host);
        if (host.playing) host.beat += n * host.bpm / 60.0 / rate;
        pos += n;
    }
    return left;
}

static float peak(const std::vector<float>& a, size_t from = 0, size_t to = (size_t)-1)
{
    float p = 0.0f;
    for (size_t i = from; i < std::min(a.size(), to); ++i) p = std::max(p, std::abs(a[i]));
    return p;
}

static size_t firstSound(const std::vector<float>& a, size_t from = 0)
{
    for (size_t i = from; i < a.size(); ++i)
        if (std::abs(a[i]) > 1.0e-7f) return i;
    return a.size();
}

static void setParam(OpenSynthProcessor& proc, const char* id, float plainValue)
{
    auto* p = proc.getParameters().getParameter(id);
    if (p == nullptr) { std::printf("FAIL: no parameter %s\n", id); ++g_failures; return; }
    p->setValueNotifyingHost(p->convertTo0to1(plainValue));
}

struct TestPlayHead : juce::AudioPlayHead
{
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        info.setIsPlaying(playing);
        info.setPpqPosition(beat);
        info.setBpm(120.0);
        return info;
    }
    bool playing = false;
    double beat = 0.0;
};

int main()
{
    juce::ScopedJuceInitialiser_GUI init;
    const auto& rhythms = getRhythms();

    // ── Patterns ───────────────────────────────────────────────────────
    std::set<std::string> names;
    for (const auto& r : rhythms)
    {
        CHECK(names.insert(r.name).second);
        for (const auto* part : {&r.a, &r.b, &r.fill1, &r.fill2})
        {
            bool fits = !part->hits.empty() && part->steps % r.stepsPerBar() == 0;
            std::set<std::pair<int, int>> seen;
            for (const auto& hit : part->hits)
                fits = fits && hit.step < part->steps && gm2NoteToDrumType(hit.note) >= 0 && seen.insert({hit.step, hit.note}).second;
            if (!fits) std::printf("%s has a broken part\n", r.name);
            CHECK(fits);
        }
        CHECK(r.fill1.steps == r.stepsPerBar() && r.fill2.steps == r.stepsPerBar());
    }
    std::printf("%d rhythms, each with two variations and two fills\n", (int)rhythms.size());
    for (int note : {41, 43, 45, 47, 48, 50, 63, 82}) CHECK(gm2NoteToDrumType(note) >= 0);
    for (int kit = 0; kit < kNumDrumKits; ++kit) CHECK(juce::String(getDrumKitName(kit)).isNotEmpty());

    // ── The same at every buffer size, in reasonable level ─────────────
    float loudest = 0.0f, quietest = 10.0f;
    for (int i = 0; i < (int)rhythms.size(); ++i)
    {
        Settings s;
        s.on = true; s.rhythm = i; s.kit = i % kNumDrumKits; s.variation = i % 2; s.autoFill = 2;
        s.tempo = rhythms[(size_t)i].tempo; s.level = 0.6f;
        RhythmMachine a, b;
        const auto one = run(a, s, 5 * 48000, {512});
        const auto two = run(b, s, 5 * 48000, {1, 64, 441, 2048, 37});
        CHECK(one == two);
        loudest = std::max(loudest, peak(one));
        quietest = std::min(quietest, peak(one));
        CHECK(peak(one) > 0.02f && std::isfinite(peak(one)));
    }
    std::printf("peaks at the normal level: %.2f to %.2f\n", quietest, loudest);

    // ── Timing: a beat is a beat ───────────────────────────────────────
    {
        const auto found = std::find_if(rhythms.begin(), rhythms.end(), [](const Rhythm& r) { return std::string(r.name) == "House"; });
        Settings s;
        s.on = true; s.rhythm = (int)(found - rhythms.begin()); s.tempo = 120.0f;
        RhythmMachine m;
        const auto out = run(m, s, 48000, {500});
        CHECK(firstSound(out) <= 1);

        // With the host, from the middle of a beat: next hit at the next
        // eighth, then back to the start when the host jumps.
        RhythmMachine h;
        auto host = RhythmMachine::Host{true, 4.25, 120.0};
        const auto followed = run(h, s, 24000, {500}, host);
        CHECK(std::abs((int)firstSound(followed) - 6000) <= 1); // a quarter beat later
        CHECK(h.isRunning());
        const auto again = run(h, s, 24000, {500}, {true, 16.0, 120.0});
        CHECK(peak(again, 0, 400) > 0.02f);
        run(h, s, 1000, {500}); // the host stops
        CHECK(!h.isRunning());
    }

    // ── Fills ──────────────────────────────────────────────────────────
    {
        Settings s;
        s.on = true; s.tempo = 120.0f; // a bar is two seconds
        RhythmMachine plain, asked;
        const auto normal = run(plain, s, 6 * 48000, {480});
        auto out = run(asked, s, 48000, {480}); // two beats, then a fill
        asked.requestFill();
        CHECK(!asked.isFilling());
        const auto rest = run(asked, s, 40000, {480});
        CHECK(asked.isFilling());
        const auto next = run(asked, s, 5 * 48000 - 40000, {480});
        CHECK(!asked.isFilling());
        out.insert(out.end(), rest.begin(), rest.end());
        out.insert(out.end(), next.begin(), next.end());
        CHECK(std::equal(out.begin(), out.begin() + 48000, normal.begin()));
        CHECK(!std::equal(out.begin() + 48000, out.begin() + 96000, normal.begin() + 48000));
    }

    // ── In the plugin ──────────────────────────────────────────────────
    {
        const auto play = [](OpenSynthProcessor& proc, int blocks, TestPlayHead* head = nullptr) {
            float loud = 0.0f;
            for (int i = 0; i < blocks; ++i)
            {
                juce::AudioBuffer<float> buffer(2, 480);
                juce::MidiBuffer midi;
                buffer.clear();
                proc.processBlock(buffer, midi);
                loud = std::max(loud, buffer.getMagnitude(0, 480));
                if (head != nullptr && head->playing) head->beat += 480.0 / 24000.0;
            }
            return loud;
        };
        OpenSynthProcessor proc;
        proc.setPlayConfigDetails(0, 2, 48000.0, 480);
        proc.prepareToPlay(48000.0, 480);
        CHECK(proc.loadFactoryPreset(10));
        CHECK(play(proc, 50) == 0.0f);
        setParam(proc, "rhythmOn", 1.0f);
        setParam(proc, "rhythmPattern", 24.0f);
        setParam(proc, "rhythmTempo", 101.0f);
        CHECK(play(proc, 50) > 0.02f);

        // Another sound does not touch the rhythm.
        auto dir = juce::File::createTempFile("open-synth-rhythm");
        dir.createDirectory();
        UserPresetManager mgr(dir);
        OpenSynthProcessor other;
        CHECK(other.loadFactoryPreset(20) && mgr.savePreset("Other", "Custom", {}, other.getParameters()));
        CHECK(proc.applyUserPreset(mgr.getUserPresets().front()));
        CHECK(proc.loadFactoryPreset(300) && proc.loadSecondFactoryPreset(20));
        proc.swapSounds();
        CHECK(*proc.getParameters().getRawParameterValue("rhythmOn") > 0.5f
              && *proc.getParameters().getRawParameterValue("rhythmPattern") == 24.0f
              && std::abs(*proc.getParameters().getRawParameterValue("rhythmTempo") - 101.0f) < 0.01f);
        CHECK(play(proc, 50) > 0.02f && proc.getRhythmMachine().isRunning());
        dir.deleteRecursively();

        // An opened project waits for the host, and plays along with it.
        juce::MemoryBlock state;
        proc.getStateInformation(state);
        OpenSynthProcessor opened;
        TestPlayHead head;
        opened.setPlayHead(&head);
        opened.setPlayConfigDetails(0, 2, 48000.0, 480);
        opened.prepareToPlay(48000.0, 480);
        opened.setStateInformation(state.getData(), (int)state.getSize());
        CHECK(play(opened, 100, &head) == 0.0f && !opened.getRhythmMachine().isRunning());
        head.playing = true;
        CHECK(play(opened, 100, &head) > 0.02f && opened.getRhythmMachine().isRunning());
        head.playing = false;
        play(opened, 2, &head);
        CHECK(!opened.getRhythmMachine().isRunning());
        // Started without the host, it plays on its own.
        opened.getRhythmMachine().startNow();
        CHECK(play(opened, 50, &head) > 0.02f && opened.getRhythmMachine().isRunning());
        opened.setPlayHead(nullptr);
    }

    std::printf(g_failures == 0 ? "rhythm_test: OK\n" : "rhythm_test: %d FAILED\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
