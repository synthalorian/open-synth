// The factory library holds many presets that load exactly what another one
// loads. The browser shows one of them. This holds firstPresetLike() to what
// really gets loaded, lists the near repeats, and makes sure that nothing went
// missing: every id, every name and every place in the library is as it was.
#include "plugin_editor.h"
#include "plugin_processor.h"
#include "preset_data.h"
#include "preset_library_full.h"
#include <cstdio>
#include <map>
#include <set>
#include <vector>

using namespace opensynth;

// What there is now. A new preset must not add to it.
static constexpr int kMaxRepeats = 2696, kMaxNear = 188;

static int g_failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++g_failures; } } while (0)

int main()
{
    juce::ScopedJuceInitialiser_GUI init;
    const auto n = static_cast<size_t>(kNumFullPresets);

    // ── What each preset sets, read back from the parameters ───────────
    OpenSynthProcessor proc;
    const auto& params = proc.juce::AudioProcessor::getParameters();
    std::vector<std::vector<float>> values(n);
    std::vector<juce::String> samples(n);
    for (size_t i = 0; i < n; ++i)
    {
        const auto& p = kFullPresets[i];
        applyPresetToAPVTS(p, proc.getParameters());
        for (auto* param : params) values[i].push_back(param->getValue());
        if (p.sampleMix > 0.0f) samples[i] = p.sampleManifestId;
    }

    // ── Exact repeats: they really are, and the first is the one shown ─
    std::map<int, int> groups;
    int repeats = 0;
    for (int i = 0; i < kNumFullPresets; ++i)
    {
        const int first = firstPresetLike(i);
        CHECK(first >= 0 && first <= i && firstPresetLike(first) == first);
        ++groups[first];
        if (first == i) continue;
        ++repeats;
        CHECK(values[(size_t) i] == values[(size_t) first] && samples[(size_t) i] == samples[(size_t) first]);
    }
    CHECK(firstPresetLike(-1) == -1 && firstPresetLike(kNumFullPresets) == -1);

    // ── Near repeats among the rest: the same but for a hair ───────────
    // Switches and choices are equal and no knob is further off than 1%.
    std::vector<bool> isChoice;
    for (auto* param : params) isChoice.push_back(param->isDiscrete() || param->isBoolean());
    constexpr float kNear = 0.01f;
    int near = 0;
    std::vector<int> kept;
    for (const auto& [i, count] : groups)
    {
        const auto& a = values[(size_t) i];
        int like = -1;
        for (int k : kept)
        {
            const auto& b = values[(size_t) k];
            bool same = samples[(size_t) i] == samples[(size_t) k];
            for (size_t v = 0; same && v < a.size(); ++v)
                same = isChoice[v] ? a[v] == b[v] : std::abs(a[v] - b[v]) <= kNear;
            if (same) { like = k; break; }
        }
        if (like < 0) { kept.push_back(i); continue; }
        if (++near <= 10)
            std::printf("  near: %s (%s) ~ %s (%s)\n", kFullPresets[i].name, kFullPresets[i].id, kFullPresets[like].name, kFullPresets[like].id);
    }
    std::printf("%d presets: %d different, %d exact repeats, %d near repeats\n", kNumFullPresets, (int) groups.size(), repeats, near);
    // New presets must not add to them.
    CHECK(repeats <= kMaxRepeats);
    CHECK(near <= kMaxNear);

    // ── The browser: one of each, and every name can still be found ────
    {
        PresetBrowser browser;
        browser.setSize(1200, 800);
        CHECK(browser.getNumDisplayedPresets() == (int) groups.size());

        int loaded = -1;
        browser.onPresetSelected = [&loaded](int index) { loaded = index; };
        const auto search = [&](const juce::String& text) {
            for (auto* child : browser.getChildren())
                if (auto* box = dynamic_cast<juce::TextEditor*>(child)) box->setText(text, juce::dontSendNotification);
            browser.setCategoryFilter("");
        };
        // A hidden repeat, looked up by its id: it is there, and it is what loads.
        int tried = 0;
        for (int i = 0; i < kNumFullPresets && tried < 25; i += 97)
        {
            if (firstPresetLike(i) == i) continue;
            ++tried;
            search(kFullPresets[i].id);
            CHECK(browser.getNumDisplayedPresets() >= 1);
            loaded = -1;
            browser.handleKey(juce::KeyPress(juce::KeyPress::downKey));
            CHECK(loaded >= 0 && firstPresetLike(loaded) == firstPresetLike(i));
        }
        CHECK(tried > 10);

        // A project that has a repeat loaded: the one that stands for it is marked.
        search({});
        int hidden = 0;
        while (firstPresetLike(hidden) == hidden) ++hidden;
        browser.setCurrentPreset(hidden, kFullPresets[hidden].name);
        browser.setVisible(true);
        CHECK(browser.getSelectedRow() >= 0);
    }

    // ── Every id still loads its own preset, repeat or not ─────────────
    std::set<juce::String> ids;
    for (int i = 0; i < kNumFullPresets; ++i)
    {
        CHECK(findFactoryPresetIndex(kFullPresets[i].id) == i);
        ids.insert(kFullPresets[i].id);
    }
    CHECK((int) ids.size() == kNumFullPresets);
    for (int i = 0, tried = 0; i < kNumFullPresets && tried < 10; i += 211)
    {
        if (firstPresetLike(i) == i) continue;
        ++tried;
        CHECK(proc.loadFactoryPresetById(kFullPresets[i].id));
        CHECK(proc.getPatchInfo().id == kFullPresets[i].id && proc.getPatchInfo().name == kFullPresets[i].name);
        juce::MemoryBlock project;
        proc.getStateInformation(project);
        OpenSynthProcessor other;
        other.setStateInformation(project.getData(), (int) project.getSize());
        CHECK(other.getPatchInfo().id == kFullPresets[i].id && other.getPatchInfo().name == kFullPresets[i].name);
    }

    if (g_failures == 0) std::printf("All preset repeats tests passed.\n");
    else std::printf("%d preset repeats test(s) FAILED.\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
