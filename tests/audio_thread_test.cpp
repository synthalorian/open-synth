// The audio thread does not wait: no memory from the system, no mutex and no
// file while a block is rendered.
//
// Counted by standing in front of the C library, so this only measures on
// Linux without a sanitizer. Elsewhere it renders the same blocks and checks
// that the sound is finite.
#include <juce_audio_processors/juce_audio_processors.h>
#include "plugin_processor.h"
#include "preset_data.h"
#include "rhythm_machine.h"
#include <cmath>
#include <cstdio>
#include <functional>

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define SANITIZED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define SANITIZED 1
#endif
#endif

#if defined(__GLIBC__) && !defined(SANITIZED)
#define COUNTING 1
#include <dlfcn.h>
#include <execinfo.h>
#include <pthread.h>
#include <unistd.h>
#endif

static thread_local bool t_counting = false;
static thread_local int t_memory = 0, t_locks = 0, t_files = 0;

#ifdef COUNTING
static thread_local bool t_traced = false;
// Where the first one came from, for addr2line.
static void trace()
{
    if (t_traced) return;
    t_traced = true;
    const bool was = std::exchange(t_counting, false);
    void* frames[24];
    backtrace_symbols_fd(frames, backtrace(frames, 24), 1);
    t_counting = was;
}
extern "C" {
void* __libc_malloc(size_t);
void* __libc_calloc(size_t, size_t);
void* __libc_realloc(void*, size_t);
void __libc_free(void*);
void* malloc(size_t n) { if (t_counting) { ++t_memory; trace(); } return __libc_malloc(n); }
void* calloc(size_t n, size_t s) { if (t_counting) { ++t_memory; trace(); } return __libc_calloc(n, s); }
void* realloc(void* p, size_t n) { if (t_counting) { ++t_memory; trace(); } return __libc_realloc(p, n); }
void free(void* p) { if (t_counting && p != nullptr) { ++t_memory; trace(); } __libc_free(p); }

int pthread_mutex_lock(pthread_mutex_t* m) noexcept
{
    static const auto real = reinterpret_cast<int (*)(pthread_mutex_t*)>(dlsym(RTLD_NEXT, "pthread_mutex_lock"));
    if (t_counting) { ++t_locks; trace(); }
    return real(m);
}
ssize_t read(int f, void* p, size_t n)
{
    static const auto real = reinterpret_cast<ssize_t (*)(int, void*, size_t)>(dlsym(RTLD_NEXT, "read"));
    if (t_counting) { ++t_files; trace(); }
    return real(f, p, n);
}
ssize_t write(int f, const void* p, size_t n)
{
    static const auto real = reinterpret_cast<ssize_t (*)(int, const void*, size_t)>(dlsym(RTLD_NEXT, "write"));
    if (t_counting) { ++t_files; trace(); }
    return real(f, p, n);
}
}
#endif

using namespace opensynth;

static int g_failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                               \
        }                                                               \
    } while (0)

static void setParam(OpenSynthProcessor& proc, const char* id, float plainValue)
{
    auto* p = proc.getParameters().getParameter(id);
    if (p == nullptr) { std::printf("FAIL: no parameter %s\n", id); ++g_failures; return; }
    p->setValueNotifyingHost(p->convertTo0to1(plainValue));
}

// Renders blocks, asks for their events outside the count, and reports.
static void run(const char* what, OpenSynthProcessor& proc, int blocks,
                const std::function<void(int, juce::MidiBuffer&)>& events)
{
    juce::AudioBuffer<float> buffer(2, 256);
    juce::MidiBuffer midi;
    midi.ensureSize(4096);
    t_memory = t_locks = t_files = 0;
#ifdef COUNTING
    t_traced = false;
#endif
    bool finite = true;
    for (int i = 0; i < blocks; ++i)
    {
        buffer.clear();
        midi.clear();
        events(i, midi);
        t_counting = true;
        proc.processBlock(buffer, midi);
        t_counting = false;
        finite = finite && std::isfinite(buffer.getMagnitude(0, 256));
    }
    std::printf("%-34s memory %d, locks %d, files %d\n", what, t_memory, t_locks, t_files);
    CHECK(finite);
    // The 2.2.0 engine is frozen, with whatever it does in there.
    CHECK(proc.getEngineMode() == EngineMode::Classic220 || (t_memory == 0 && t_locks == 0 && t_files == 0));
}

int main()
{
    juce::ScopedJuceInitialiser_GUI init;
#ifdef COUNTING
    void* warm[2]; // the first backtrace loads a library
    backtrace(warm, 2);
#endif

    // Many keys, controllers and one system exclusive message.
    const auto playing = [](int block, juce::MidiBuffer& midi) {
        const int note = 30 + (block * 7) % 60;
        midi.addEvent(juce::MidiMessage::noteOn(1, note, 0.7f), 3);
        midi.addEvent(juce::MidiMessage::noteOn(1, note + 7, 0.7f), 9);
        midi.addEvent(juce::MidiMessage::controllerEvent(1, 1, block % 128), 10);
        midi.addEvent(juce::MidiMessage::pitchWheel(1, 8192 + block), 11);
        if (block % 3 == 0) midi.addEvent(juce::MidiMessage::controllerEvent(1, 64, block % 2 == 0 ? 127 : 0), 12);
        if (block > 8) midi.addEvent(juce::MidiMessage::noteOff(1, 30 + ((block - 8) * 7) % 60), 200);
        const juce::uint8 data[40] = {0x7d, 1, 2, 3};
        if (block % 5 == 0) midi.addEvent(juce::MidiMessage::createSysExMessage(data, 40), 100);
    };

    for (const bool classic : {false, true})
    {
        OpenSynthProcessor proc;
        proc.setPlayConfigDetails(0, 2, 48000.0, 256);
        proc.prepareToPlay(48000.0, 256);
        CHECK(proc.loadFactoryPreset(100));
        if (classic) proc.setEngineMode(EngineMode::Classic220);
        run(classic ? "one sound, 2.2.0" : "one sound", proc, 300, playing);
        if (classic) continue;

        // All kinds of oscillators and effects
        for (int i = 0; i < getNumFactoryPresets(); i += 101)
        {
            CHECK(proc.loadFactoryPreset(i));
            run(getFactoryPreset(i)->id, proc, 40, playing);
        }

        setParam(proc, "arpEnabled", 1.0f);
        run("arpeggiator", proc, 300, playing);
        setParam(proc, "arpEnabled", 0.0f);

        CHECK(proc.loadSecondFactoryPreset(900));
        run("split with two sounds", proc, 300, playing);
        setParam(proc, "perfLayerEnabled", 1.0f);
        run("dual", proc, 300, playing);

        setParam(proc, "rhythmOn", 1.0f);
        setParam(proc, "rhythmFillEvery", 2.0f);
        for (int kit = 0; kit < kNumDrumKits; ++kit)
        {
            setParam(proc, "rhythmKit", (float)kit);
            setParam(proc, "rhythmPattern", (float)(kit * 2));
            run(getDrumKitName(kit), proc, 400, playing);
        }

        const auto folder = juce::File::createTempFile("open-synth-audio-thread");
        CHECK(proc.startRecording(folder));
        run("recording", proc, 300, playing);
        CHECK(proc.stopRecording().audio.existsAsFile());
        folder.deleteRecursively();
    }

    std::printf(g_failures == 0 ? "audio_thread_test: OK\n" : "audio_thread_test: %d FAILED\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
