// Window tests, no display needed (except for the save dialog): opens the real editor component.
//
//   - every control lies fully inside its panel and no two controls overlap
//   - the layout is the same at every window size (it is scaled as a whole)
//   - opening and closing the window leaves a restored patch untouched
//   - the audio path keeps running while the window closes
//
// Usage: window_test [--png <file>] [--user-preset <user_presets.json> <name>]
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include "message_loop.h"
#include "plugin_editor.h"
#include "synth_engine.h"
#include "plugin_processor.h"
#include "fx_engine.h"
#include "arpeggiator.h"
#include "preset_data.h"
#include "preset_library_full.h"
#include "user_preset_manager.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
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

static juce::String describe(const juce::Component& c)
{
    juce::String text = typeid(c).name();
    if (auto* label = dynamic_cast<const juce::Label*>(&c)) text << " \"" << label->getText() << "\"";
    if (auto* button = dynamic_cast<const juce::Button*>(&c)) text << " \"" << button->getButtonText() << "\"";
    if (c.getName().isNotEmpty()) text << " (" << c.getName() << ")";
    return text + " " + c.getBounds().toString();
}

// Controls that are leaves for the layout: JUCE lays out what is inside.
static bool isControl(const juce::Component& c)
{
    return dynamic_cast<const juce::Slider*>(&c) || dynamic_cast<const juce::Button*>(&c)
        || dynamic_cast<const juce::ComboBox*>(&c) || dynamic_cast<const juce::Label*>(&c)
        || dynamic_cast<const juce::Viewport*>(&c) || dynamic_cast<const juce::TextEditor*>(&c);
}

static int checkLayout(const juce::Component& parent)
{
    int controls = 0;
    std::vector<const juce::Component*> visible;
    for (auto* child : parent.getChildren())
    {
        if (!child->isVisible()) continue;
        if (child->getBounds().isEmpty())
        {
            std::printf("FAIL no room for %s in %s\n", describe(*child).toRawUTF8(), describe(parent).toRawUTF8());
            ++g_failures;
            continue;
        }
        if (!parent.getLocalBounds().contains(child->getBounds()))
        {
            std::printf("FAIL cut off: %s in %s\n", describe(*child).toRawUTF8(), describe(parent).toRawUTF8());
            ++g_failures;
        }
        // the short-lived message label floats over the panels on purpose
        auto* label = dynamic_cast<const juce::Label*>(child);
        if (label == nullptr || label->getText().isNotEmpty())
            visible.push_back(child);
        if (isControl(*child)) ++controls;
        else controls += checkLayout(*child);
    }
    for (size_t i = 0; i < visible.size(); ++i)
        for (size_t j = i + 1; j < visible.size(); ++j)
            if (visible[i]->getBounds().intersects(visible[j]->getBounds()))
            {
                std::printf("FAIL overlap: %s and %s\n", describe(*visible[i]).toRawUTF8(), describe(*visible[j]).toRawUTF8());
                ++g_failures;
            }
    return controls;
}

static juce::ComboBox* findMenu(juce::Component& parent, const juce::String& id)
{
    for (auto* child : parent.getChildren())
    {
        if (auto* menu = dynamic_cast<juce::ComboBox*>(child); menu && menu->getComponentID() == id) return menu;
        if (auto* found = findMenu(*child, id)) return found;
    }
    return nullptr;
}

// Every value shows its own menu item, and picking that item sets that value.
static void checkMenu(OpenSynthProcessor& proc, juce::Component& editor, const juce::String& id, int count,
                      const std::function<bool(int, const juce::String&)>& nameFits)
{
    auto* menu = findMenu(editor, id);
    auto* param = proc.getParameters().getParameter(id);
    CHECK(menu != nullptr && param != nullptr);
    if (menu == nullptr || param == nullptr) return;
    CHECK(menu->getNumItems() == count);
    int wrong = 0;
    for (int value = 0; value < count; ++value)
    {
        param->setValueNotifyingHost(param->convertTo0to1((float)value));
        const auto shown = menu->getText();
        const bool shows = menu->getSelectedId() == value + 1 && nameFits(value, shown);
        menu->setSelectedId(value == 0 ? 2 : 1, juce::sendNotificationSync);
        menu->setSelectedId(value + 1, juce::sendNotificationSync);
        const bool picks = juce::roundToInt(param->convertFrom0to1(param->getValue())) == value;
        if (!shows || !picks)
        {
            if (++wrong <= 5) std::printf("FAIL %s value %d: menu shows \"%s\"%s\n", id.toRawUTF8(), value, shown.toRawUTF8(), picks ? "" : ", picking it sets another value");
            ++g_failures;
        }
    }
    std::printf("%s: %d menu entries checked, %d wrong\n", id.toRawUTF8(), count, wrong);
}

template <typename Type>
static Type* findFirst(juce::Component& parent, const std::function<bool(Type&)>& fits)
{
    for (auto* child : parent.getChildren())
    {
        if (auto* match = dynamic_cast<Type*>(child); match != nullptr && fits(*match)) return match;
        if (auto* found = findFirst<Type>(*child, fits)) return found;
    }
    return nullptr;
}

static const juce::Component* contentOf(const juce::AudioProcessorEditor& editor)
{
    for (auto* child : editor.getChildren())
        if (child->getNumChildComponents() > 10) return child;
    return nullptr;
}

int main(int argc, char** argv)
{
    auto home = juce::File::createTempFile("open-synth-window-test");
    home.createDirectory();
#if JUCE_LINUX || JUCE_MAC
    // The window saves its favourites and last preset: keep that out of the real home.
    setenv("HOME", home.getFullPathName().toRawUTF8(), 1);
    unsetenv("XDG_CONFIG_HOME");
#endif
    juce::ScopedJuceInitialiser_GUI init;
    juce::String png, presetFile, presetName;
    for (int i = 1; i < argc; ++i)
    {
        const juce::String arg(argv[i]);
        if (arg == "--png" && i + 1 < argc) png = argv[++i];
        else if (arg == "--user-preset" && i + 2 < argc) { presetFile = argv[++i]; presetName = argv[++i]; }
    }

    // ── Layout, with an effect chosen in every slot so its knobs show ──
    std::unique_ptr<OpenSynthProcessor> pictureProc;
    std::unique_ptr<juce::AudioProcessorEditor> pictureEditor;
    {
        auto owned = std::make_unique<OpenSynthProcessor>();
        auto& proc = *owned;
        proc.setPlayConfigDetails(0, 2, 48000.0, 512);
        proc.prepareToPlay(48000.0, 512);
        CHECK(proc.loadFactoryPreset(0));
        if (presetFile.isNotEmpty())
        {
            const auto json = juce::JSON::parse(juce::File(presetFile));
            if (auto* list = json.getArray())
                for (const auto& item : *list)
                    if (auto preset = UserPreset::fromJSON(item); preset && preset->name == presetName)
                        CHECK(proc.applyUserPreset(*preset));
        }
        if (presetFile.isEmpty())
            for (const char* id : {"fx1Type", "fx2Type", "fx3Type"})
                if (auto* p = proc.getParameters().getParameter(id))
                    p->setValueNotifyingHost(p->convertTo0to1(4.0f));

        if (png.isNotEmpty() && presetFile.isEmpty())
            CHECK(proc.loadSecondFactoryPreset(1500));

        std::unique_ptr<juce::AudioProcessorEditor> editor(proc.createEditorIfNeeded());
        CHECK(editor != nullptr);
        CHECK(editor->isResizable());
        const auto* content = contentOf(*editor);
        CHECK(content != nullptr);
        if (content != nullptr)
        {
            const int controls = checkLayout(*content);
            std::printf("%d controls laid out\n", controls);
            CHECK(controls > 70);
            const auto design = content->getLocalBounds();
            for (int width : {700, 1000, 1400, 2100})
            {
                editor->setSize(width, juce::roundToInt(width * (double)design.getHeight() / design.getWidth()));
                CHECK(content->getLocalBounds() == design);
                const auto shown = editor->getLocalArea(content, design);
                CHECK(std::abs(shown.getWidth() - editor->getWidth()) <= 1);
                CHECK(std::abs(shown.getHeight() - editor->getHeight()) <= 1);
            }
            editor->setSize(design.getWidth(), design.getHeight());
        }
        if (png.isEmpty())
        {
            for (const char* id : {"fx1Type", "fx2Type", "fx3Type"})
                checkMenu(proc, *editor, id, 66, [](int value, const juce::String& text) {
                    const juce::String engineName(FxProcessor::getDescriptor(value).name);
                    return text.containsIgnoreCase(engineName);
                });
            const auto named = [](int, const juce::String& text) { return text.isNotEmpty(); };
            checkMenu(proc, *editor, "lfo1Target", 4, named);
            checkMenu(proc, *editor, "lfo1Waveform", 7, named);
            checkMenu(proc, *editor, "arpPattern", Arpeggiator::PATTERN_COUNT_BUILTIN, [](int value, const juce::String& text) {
                return text == Arpeggiator().patternName(value);
            });
        }
        if (png.isNotEmpty())
        {
            juce::AudioBuffer<float> buffer(2, 512);
            for (int b = 0; b < 40; ++b)
            {
                juce::MidiBuffer midi;
                if (b == 0) midi.addEvent(juce::MidiMessage::noteOn(1, 48, 0.8f), 0);
                buffer.clear();
                proc.processBlock(buffer, midi);
            }
            pictureProc = std::move(owned);
            pictureEditor = std::move(editor);
        }
    }

    // ── First size, and the size kept with the project ────────────────
    {
        OpenSynthProcessor src;
        {
            std::unique_ptr<juce::AudioProcessorEditor> editor(src.createEditorIfNeeded());
            const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
            if (display == nullptr || display->userArea.getWidth() > 1500) CHECK(editor->getWidth() > 1000);
            editor->setSize(1050, 645);

            // full-window pages cover the window at any size
            const auto* content = contentOf(*editor);
            for (const char* name : {"Presets", "Setlist"})
            {
                auto* button = findFirst<juce::TextButton>(*editor, [name](juce::TextButton& b) { return b.getButtonText() == name; });
                CHECK(button != nullptr && button->onClick);
                if (button == nullptr || !button->onClick) continue;
                button->onClick();
                auto* page = content->getChildComponent(content->getNumChildComponents() - 1);
                CHECK(page->isVisible() && page->getBounds() == content->getLocalBounds());
                checkLayout(*page);
                page->setVisible(false);
            }
        }
        juce::MemoryBlock state;
        src.getStateInformation(state);
        OpenSynthProcessor dst;
        dst.setStateInformation(state.getData(), (int)state.getSize());
        std::unique_ptr<juce::AudioProcessorEditor> editor(dst.createEditorIfNeeded());
        CHECK(editor->getWidth() == 1050 && editor->getHeight() == 645);
    }

    // ── Search in the browser, click the first hit: it must load ──────
    {
        OpenSynthProcessor proc;
        CHECK(proc.loadFactoryPreset(0));
        std::unique_ptr<juce::AudioProcessorEditor> editor(proc.createEditorIfNeeded());
        auto* open = findFirst<juce::TextButton>(*editor, [](juce::TextButton& b) { return b.getButtonText() == "Presets"; });
        auto* browser = findFirst<PresetBrowser>(*editor, [](PresetBrowser&) { return true; });
        CHECK(open != nullptr && browser != nullptr);
        if (open != nullptr && browser != nullptr)
        {
            open->onClick();
            auto* search = findFirst<juce::TextEditor>(*browser, [](juce::TextEditor&) { return true; });
            auto* list = findFirst<juce::ListBox>(*browser, [](juce::ListBox&) { return true; });
            // text changes are sent through the message queue: call the listener's part directly
            search->setText("Honky Tonk", false);
            browser->refreshUserPresets();
            browser->setCategoryFilter("");
            CHECK(browser->getNumDisplayedPresets() > 0);
            const auto now = juce::Time::getCurrentTime();
            const juce::MouseEvent click(juce::Desktop::getInstance().getMainMouseSource(), {}, juce::ModifierKeys::leftButtonModifier,
                                         0.0f, 0.0f, 0.0f, 0.0f, 0.0f, list, list, now, {}, now, 1, false);
            list->selectRow(0); // what the mouse press does; the row is selected already
            if (browser->isVisible()) list->getListBoxModel()->listBoxItemClicked(0, click);
            std::printf("search and click loaded \"%s\"\n", proc.getPatchInfo().name.toRawUTF8());
            CHECK(proc.getPatchInfo().name.startsWith("Honky Tonk"));
            CHECK(!browser->isVisible());
        }
    }

    // ── The zone editor has room for all its controls ─────────────────
    {
        const auto wavFile = home.getChildFile("tone.wav");
        juce::AudioBuffer<float> tone(1, 4800);
        for (int i = 0; i < tone.getNumSamples(); ++i) tone.setSample(0, i, 0.5f * std::sin((float)i * 0.034f));
        {
            juce::WavAudioFormat wav;
            auto stream = wavFile.createOutputStream();
            std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(stream.get(), 48000.0, 1, 16, {}, 0));
            CHECK(writer != nullptr);
            if (writer != nullptr) { stream.release(); writer->writeFromAudioSampleBuffer(tone, 0, tone.getNumSamples()); }
        }
        OpenSynthProcessor proc;
        CHECK(proc.loadFactoryPreset(0));
        CHECK(proc.loadSampleFile(wavFile));
        std::unique_ptr<juce::AudioProcessorEditor> editor(proc.createEditorIfNeeded());
        auto* open = findFirst<juce::TextButton>(*editor, [](juce::TextButton& b) { return b.getButtonText() == "Edit Zones"; });
        CHECK(open != nullptr && open->onClick);
        if (open != nullptr && open->onClick) open->onClick();
        auto* zones = findFirst<ZoneEditor>(*editor, [](ZoneEditor&) { return true; });
        CHECK(zones != nullptr);
        if (zones != nullptr)
        {
            CHECK(checkLayout(*zones) >= 10);
            CHECK(zones->getParentComponent()->getLocalBounds().contains(zones->getBounds()));
            if (png.isNotEmpty())
            {
                const auto image = zones->createComponentSnapshot(zones->getLocalBounds());
                juce::File file(juce::File::getCurrentWorkingDirectory().getChildFile(png).getSiblingFile("zones.png"));
                file.deleteFile();
                juce::FileOutputStream out(file);
                juce::PNGImageFormat().writeImageToStream(image, out);
            }
        }
    }

    // ── Opening and closing the window leaves a restored patch alone ───
    {
        OpenSynthProcessor src;
        CHECK(src.loadFactoryPreset(3));
        for (auto* p : src.getParameters().processor.getParameters())
            p->setValueNotifyingHost(p->getValue() < 0.5f ? p->getValue() + 0.25f : p->getValue() - 0.25f);
        juce::MemoryBlock state;
        src.getStateInformation(state);

        OpenSynthProcessor dst;
        dst.setStateInformation(state.getData(), (int)state.getSize());
        const auto& params = dst.getParameters().processor.getParameters();
        std::vector<float> before;
        for (auto* p : params) before.push_back(p->getValue());
        { std::unique_ptr<juce::AudioProcessorEditor> editor(dst.createEditorIfNeeded()); }
        int moved = 0;
        for (int i = 0; i < params.size(); ++i)
            if (std::abs(params[i]->getValue() - before[(size_t)i]) > 1.0e-6f) ++moved;
        std::printf("opening the window moved %d of %d restored parameters\n", moved, params.size());
        CHECK(moved == 0);
        CHECK(dst.getPatchInfo().id == src.getPatchInfo().id);
    }

    // The computer keyboard: notes, shortcuts, and nothing left hanging.
    {
        using Key = juce::KeyPress;
        const auto shift = juce::ModifierKeys::shiftModifier, ctrl = juce::ModifierKeys::commandModifier;
        OpenSynthProcessor proc;
        proc.setPlayConfigDetails(0, 2, 48000.0, 256);
        proc.prepareToPlay(48000.0, 256);
        CHECK(proc.loadFactoryPreset(10));
        std::unique_ptr<juce::AudioProcessorEditor> editor(proc.createEditorIfNeeded());
        const auto run = [&proc](int blocks = 1) {
            juce::AudioBuffer<float> buffer(2, 256);
            for (int i = 0; i < blocks; ++i)
            {
                juce::MidiBuffer midi;
                buffer.clear();
                proc.processBlock(buffer, midi);
            }
        };
        // No real key is down, so telling the editor to look releases everything.
        const auto release = [&] { editor->keyStateChanged(false); run(); };
        const auto text = [&](char c, int mods = 0) {
            const bool used = editor->keyPressed(Key(c, mods, (mods & ctrl) != 0 ? 0 : static_cast<juce::juce_wchar>(c)));
            run();
            return used;
        };
        const auto press = [&](int code, int mods = 0) {
            const bool used = editor->keyPressed(Key(code, mods, 0));
            release();
            return used;
        };
        const auto value = [&proc](const char* id) { return proc.getParameters().getRawParameterValue(id)->load(); };

        // What is played ends up in the MIDI file of a recording.
        const auto folder = juce::File::createTempFile("keys");
        CHECK(proc.startRecording(folder));
        const juce::String keys("zsxdcvgbhnjm,l.;/q2w3er5t6y7ui9o0p");
        for (const auto c : keys) { CHECK(text(static_cast<char>(c))); release(); }
        CHECK(text(']')); CHECK(text('=')); CHECK(text('Z')); release(); // an octave up, harder, with Caps Lock
        CHECK(text('['));
        CHECK(text('q')); CHECK(text(',')); CHECK(text('q')); release();  // one note from two keys, and a repeat
        CHECK(text('e')); CHECK(text(']')); release(); CHECK(text('['));  // the octave changes under a held key
        const auto take = proc.stopRecording();
        juce::MidiFile midi;
        if (auto in = take.midi.createInputStream()) CHECK(midi.readFrom(*in));
        std::vector<int> ons;
        std::map<int, int> open;
        float lastVelocity = 0.0f;
        for (int t = 0; t < midi.getNumTracks(); ++t)
            for (const auto* event : *midi.getTrack(t))
            {
                const auto& m = event->message;
                if (m.isNoteOn()) { ons.push_back(m.getNoteNumber()); ++open[m.getNoteNumber()]; if (ons.size() == 35) lastVelocity = m.getFloatVelocity(); }
                if (m.isNoteOff()) open[m.getNoteNumber()] = 0;
            }
        std::vector<int> expected;
        for (int n = 48; n <= 64; ++n) expected.push_back(n);
        for (int n = 60; n <= 76; ++n) expected.push_back(n);
        for (int n : {60, 60, 60, 64}) expected.push_back(n);
        CHECK(ons == expected);
        CHECK(std::abs(lastVelocity - 1.0f) < 0.02f);
        for (const auto& [note, count] : open) CHECK(count == 0);
        folder.deleteRecursively();

        // Shortcuts, each through the key only.
        const auto flips = [&](const char* id, char c, int mods) {
            const float before = value(id);
            CHECK(text(c, mods));
            CHECK(std::abs(value(id) - before) > 0.5f);
            CHECK(text(c, mods)); // the key repeats while it is held
            CHECK(std::abs(value(id) - before) > 0.5f);
            release();
            CHECK(text(c, mods));
            release();
            CHECK(std::abs(value(id) - before) < 0.5f);
        };
        flips("arpEnabled", 'a', 0);
        flips("perfSplitEnabled", 'S', shift);
        flips("perfLayerEnabled", 'D', shift);
        flips("rhythmVariation", 'V', shift);
        flips("rhythmOn", ' ', shift);
        flips("rhythmOn", ' ', 0); // not in a host

        const float volume = value("masterVolume");
        CHECK(text('M', shift)); release();
        CHECK(value("masterVolume") < 0.001f);
        CHECK(text('M', shift)); release();
        CHECK(std::abs(value("masterVolume") - volume) < 0.001f);

        CHECK(press(Key::downKey) && proc.getPatchInfo().name == kFullPresets[11].name);
        CHECK(press(Key::upKey) && proc.getPatchInfo().name == kFullPresets[10].name);
        auto* bar = findFirst<FavoritesBar>(*editor, [](FavoritesBar&) { return true; });
        CHECK(bar != nullptr);
        bar->assignPresetIndex(7, 700);
        CHECK(press(Key::F1Key + 7) && proc.getPatchInfo().name == kFullPresets[700].name);

        auto* browser = findFirst<PresetBrowser>(*editor, [](PresetBrowser&) { return true; });
        auto* setlist = findFirst<SetlistOverlay>(*editor, [](SetlistOverlay&) { return true; });
        auto* help = findFirst<ShortcutsOverlay>(*editor, [](ShortcutsOverlay&) { return true; });
        CHECK(browser != nullptr && setlist != nullptr && help != nullptr);
        const auto opens = [&](juce::Component& page, char c) {
            CHECK(text(c, shift)); release();
            CHECK(page.isVisible());
            CHECK(press(Key::escapeKey));
            CHECK(!page.isVisible());
        };
        opens(*browser, 'P');
        opens(*browser, 'C');
        opens(*setlist, 'L');
        opens(*help, '?');
        CHECK(proc.loadSecondFactoryPreset(1500));
        CHECK(text('X', shift)); release();
        CHECK(proc.getPatchInfo().name == kFullPresets[1500].name);
        proc.clearSecondSound();

        // Escape ends notes that no key holds, as from a stuck pedal or cable.
        CHECK(proc.loadFactoryPreset(10));
        proc.injectMidiMessage(juce::MidiMessage::noteOn(1, 60, 0.9f));
        run(4);
        CHECK(proc.getActiveVoiceCount() > 0);
        CHECK(press(Key::escapeKey));
        run(400);
        CHECK(proc.getActiveVoiceCount() == 0);

        // Left to the host: its own shortcuts, and keys without a meaning.
        for (char c : {'s', 'r', 'p', 'c', 'q'}) CHECK(!text(c, ctrl));
        CHECK(!text('Q', shift));
        CHECK(!text('k'));
        CHECK(!editor->keyPressed(Key('z', juce::ModifierKeys::altModifier, 'z')));

        // The window closes while the mouse holds a key of the piano.
        auto* piano = findFirst<PianoKeyboard>(*editor, [](PianoKeyboard&) { return true; });
        CHECK(piano != nullptr);
        if (piano != nullptr)
        {
            const auto at = piano->getLocalBounds().getCentre().toFloat();
            const auto now = juce::Time::getCurrentTime();
            const juce::MouseEvent down(juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys::leftButtonModifier,
                                        1.0f, 0.0f, 0.0f, 0.0f, 0.0f, piano, piano, now, at, now, 1, false);
            static_cast<juce::Component*>(piano)->mouseDown(down);
            run(4);
            CHECK(proc.getActiveVoiceCount() > 0);
        }
        proc.editorBeingDeleted(editor.get());
        editor.reset();
        run(2000);
        CHECK(proc.getActiveVoiceCount() == 0);
    }

    // ── A MIDI keyboard of the app: its pedal and wheels count ─────────
    {
        OpenSynthProcessor proc;
        proc.setPlayConfigDetails(0, 2, 48000.0, 256);
        proc.prepareToPlay(48000.0, 256);
        CHECK(proc.loadFactoryPreset(10));
        for (const auto& [id, value] : {std::pair{"ampSustain", 0.8f}, std::pair{"ampRelease", 20.0f}})
            if (auto* p = proc.getParameters().getParameter(id)) p->setValueNotifyingHost(p->convertTo0to1(value));
        std::unique_ptr<juce::AudioProcessorEditor> window(proc.createEditorIfNeeded());
        auto* editor = dynamic_cast<OpenSynthEditor*>(window.get());
        CHECK(editor != nullptr);
        const auto send = [&](const juce::MidiMessage& m, int blocks) {
            if (editor != nullptr) editor->receiveMidi(m);
            juce::AudioBuffer<float> buffer(2, 256);
            juce::MidiBuffer none;
            for (int i = 0; i < blocks; ++i) { buffer.clear(); proc.processBlock(buffer, none); }
        };
        send(juce::MidiMessage::controllerEvent(3, 64, 127), 1);
        send(juce::MidiMessage::noteOn(3, 60, 0.8f), 4);
        send(juce::MidiMessage::noteOff(3, 60), 200);
        CHECK(proc.getActiveVoiceCount() > 0); // the pedal holds it
        send(juce::MidiMessage::controllerEvent(3, 64, 0), 2000);
        CHECK(proc.getActiveVoiceCount() == 0);
        send(juce::MidiMessage::noteOn(3, 60, 0.8f), 4);
        send(juce::MidiMessage::allNotesOff(3), 2000);
        CHECK(proc.getActiveVoiceCount() == 0);
        send(juce::MidiMessage::controllerEvent(3, 1, 127), 1);
        CHECK(proc.getSynth().getEngine()->part(0).modWheel > 0.9f);
        proc.editorBeingDeleted(window.get());
        window.reset();
    }

    // ── Audio keeps running while windows open and close ───────────────
    {
        OpenSynthProcessor proc;
        proc.setPlayConfigDetails(0, 2, 48000.0, 256);
        proc.prepareToPlay(48000.0, 256);
        std::atomic<bool> stop{false};
        std::thread audio([&] {
            juce::AudioBuffer<float> buffer(2, 256);
            while (!stop.load())
            {
                juce::MidiBuffer midi;
                buffer.clear();
                proc.processBlock(buffer, midi);
            }
        });
        std::unique_ptr<juce::AudioProcessorEditor> editor;
        auto openWindow = [&] {
            editor.reset(proc.createEditorIfNeeded());
            CHECK(editor != nullptr);
        };
        auto closeWindow = [&] { // as hosts do: without the call the next window is refused
            proc.editorBeingDeleted(editor.get());
            editor.reset();
        };
        std::vector<std::function<void()>> steps;
        steps.push_back([&] { // the window has had time to update by the next step
            if (pictureEditor != nullptr) pictureEditor->repaint();
        });
        for (int i = 0; i < 5; ++i)
        {
            steps.push_back(openWindow);
            steps.push_back([&proc, i] { // new patch, engine and effect under the running audio
                CHECK(proc.loadFactoryPreset(i * 700));
                proc.setEngineMode(i % 2 == 0 ? EngineMode::Classic220 : EngineMode::Modern);
                if (auto* p = proc.getParameters().getParameter("fx1Type")) p->setValueNotifyingHost(0.1f + 0.15f * (float)i);
            });
            steps.push_back(closeWindow);
        }
        // Sound 2 is chosen in the browser, swapped and removed in the panel.
        {
            const auto press = [&editor](const char* name) {
                auto* panel = findFirst<PerformancePanel>(*editor, [](PerformancePanel&) { return true; });
                auto* button = panel == nullptr ? nullptr
                             : findFirst<juce::TextButton>(*panel, [name](juce::TextButton& b) { return b.getButtonText() == name; });
                CHECK(button != nullptr && button->isEnabled());
                if (button != nullptr && button->onClick) button->onClick();
            };
            steps.push_back([&, press] {
                openWindow();
                CHECK(proc.loadFactoryPreset(10));
                press("Choose...");
                auto* browser = findFirst<PresetBrowser>(*editor, [](PresetBrowser&) { return true; });
                CHECK(browser != nullptr && browser->isVisible());
                if (browser != nullptr) browser->onPresetSelected(1500);
                CHECK(browser != nullptr && !browser->isVisible());
                CHECK(proc.getSecondPatchInfo().name == kFullPresets[1500].name && proc.getPatchInfo().name == kFullPresets[10].name);
            });
            for (int i = 0; i < 4; ++i) steps.push_back([] {}); // the panel picks the name up from a timer
            steps.push_back([&, press] {
                press(kFullPresets[1500].name); // the button shows the sound, and opens the browser again
                if (auto* browser = findFirst<PresetBrowser>(*editor, [](PresetBrowser&) { return true; })) browser->setVisible(false);
                press("Swap");
                CHECK(proc.getSecondPatchInfo().name == kFullPresets[10].name && proc.getPatchInfo().name == kFullPresets[1500].name);
                press("X");
                CHECK(!proc.hasSecondSound());
                closeWindow();
            });
        }
        // "Save Preset" is still open when the window goes away: Save must not touch it.
        // JUCE cannot make a dialog without a screen, and the Linux CI runner has none.
        // Windows and macOS always check this. (A bare Xvfb is no help: JUCE's dialog
        // also needs a window manager.)
       #if JUCE_LINUX
        const bool hasScreen = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay() != nullptr;
       #else
        const bool hasScreen = true;
       #endif
        std::printf("save dialog after closing the window: %s\n", hasScreen ? "checked" : "SKIPPED, no screen");
        if (hasScreen)
        {
            steps.push_back([&] {
                openWindow();
                auto* browser = findFirst<PresetBrowser>(*editor, [](PresetBrowser&) { return true; });
                CHECK(browser != nullptr && browser->onSavePresetRequested);
                if (browser != nullptr && browser->onSavePresetRequested) browser->onSavePresetRequested();
                CHECK(juce::ModalComponentManager::getInstance()->getNumModalComponents() == 1);
            });
            steps.push_back([&] {
                closeWindow();
                if (auto* dialog = juce::ModalComponentManager::getInstance()->getModalComponent(0)) dialog->exitModalState(1);
            });
            steps.push_back([&] { CHECK(juce::ModalComponentManager::getInstance()->getNumModalComponents() == 0); });

            // A name that is taken is only replaced after a second question.
            static const char* const taken = "window_test taken name";
            const auto dialog = [] {
                return dynamic_cast<juce::AlertWindow*>(juce::ModalComponentManager::getInstance()->getModalComponent(0));
            };
            const auto storedVolume = [] {
                for (const auto& p : UserPresetManager().getUserPresets())
                    if (p.name == taken) return (double)p.parameterValues["masterVolume"];
                return -1.0;
            };
            const auto setVolume = [&proc](float v) {
                if (auto* p = proc.getParameters().getParameter("masterVolume")) p->setValueNotifyingHost(p->convertTo0to1(v));
            };
            const auto pressSave = [&, dialog] { // with the taken name typed in
                CHECK(dialog() != nullptr && dialog()->getTextEditor("name") != nullptr);
                if (dialog() == nullptr || dialog()->getTextEditor("name") == nullptr) return;
                dialog()->getTextEditor("name")->setText(taken);
                dialog()->exitModalState(1);
            };
            const auto answer = [&, dialog](int result) {
                CHECK(dialog() != nullptr && dialog()->getTextEditor("name") == nullptr); // the question has no name box
                if (dialog() != nullptr) dialog()->exitModalState(result);
            };
            const auto askToSave = [&] {
                auto* browser = findFirst<PresetBrowser>(*editor, [](PresetBrowser&) { return true; });
                if (browser != nullptr && browser->onSavePresetRequested) browser->onSavePresetRequested();
            };
            steps.push_back([&, setVolume, askToSave] {
                openWindow();
                setVolume(0.25f);
                CHECK(UserPresetManager().savePreset(taken, "Custom", {}, proc.getParameters()));
                setVolume(0.75f);
                askToSave();
            });
            steps.push_back(pressSave);
            steps.push_back([=] { CHECK(std::abs(storedVolume() - 0.25) < 0.01); answer(0); }); // Back
            steps.push_back([=] { CHECK(std::abs(storedVolume() - 0.25) < 0.01); pressSave(); }); // the name box is back
            steps.push_back([=] { answer(1); }); // Replace
            steps.push_back([=] {
                CHECK(std::abs(storedVolume() - 0.75) < 0.01);
                CHECK(dialog() == nullptr);
                setVolume(0.5f);
                askToSave();
            });
            steps.push_back(pressSave);
            steps.push_back([=] { closeWindow(); answer(1); }); // the window closes under the question
            steps.push_back([=] {
                CHECK(std::abs(storedVolume() - 0.75) < 0.01);
                CHECK(dialog() == nullptr);
                CHECK(UserPresetManager().deletePreset(taken));
            });
        }
        steps.push_back([&] {
            if (pictureEditor == nullptr) return;
            const auto image = pictureEditor->createComponentSnapshot(pictureEditor->getLocalBounds());
            juce::File file(juce::File::getCurrentWorkingDirectory().getChildFile(png));
            file.deleteFile();
            juce::FileOutputStream out(file);
            juce::PNGImageFormat format;
            CHECK(out.openedOk() && format.writeImageToStream(image, out));
        });
        CHECK(runSteps(std::move(steps), 60));
        stop.store(true);
        audio.join();
    }
    pictureEditor = nullptr;
    pictureProc = nullptr;

    home.deleteRecursively();
    std::printf(g_failures == 0 ? "window_test: OK\n" : "window_test: %d FAILED\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
