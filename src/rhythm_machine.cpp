#include "rhythm_machine.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace opensynth {

namespace {

// Patterns are drawn as lanes, one character per step:
//   X loud   x normal   o soft   . nothing
// k kick  s snare  r rim  c clap  h closed hat  p open hat  d ride  y crash
// t high tom  m middle tom  f floor tom  b cowbell  a shaker
// g high conga  l low conga
struct Source
{
    const char* name;
    const char* category;
    int beats, stepsPerBeat;
    float tempo, swing;
    const char *a, *b, *fill1, *fill2;
};

constexpr float kGain = 0.5f; // puts the kit at the level of the sounds

// ── Fills shared by several rhythms ─────────────────────────────────────────
#define ROCK_FILLS  "k:X...X...X...X... s:....X..xXxxx.... t:............XX.. f:..............XX h:x.x.x.x.........", \
                    "k:X.....X.X...X... s:X.xxX.xxX....... t:.........Xx..... m:...........Xx... f:.............XXX"
#define LIGHT_FILLS "k:X.......x....... h:x.x.x.x.x....... s:....X.....xoX.xX", \
                    "k:X.....x......... h:x.x.x.x......... s:....X...X..x.... t:............x.x. f:..............x."
#define ELEC_FILLS  "k:X...X...X...X... c:....X.......X.xX s:........x.x.xxxx h:..x...x...x...x.", \
                    "k:X...X........... s:X...X...X.X.XxXX p:..x...x..."
#define LATIN_FILLS "k:x...x...x...x... g:x.xx.x..x.xx.... l:....x.x...x.x.x. t:............XX.. f:..............XX", \
                    "k:x...x...x....... s:..x..x..x..x.x.. t:..........x..... f:.............x.X"
#define SWING_FILLS "k:X.....x..... s:...X.xX.xXxx d:X..x.x......", \
                    "k:X........... s:x.xX........ t:....x.xx.... f:........xX.X"
#define THREE_FILLS "k:X........... s:....x.x.xxxx h:x.x.x.x.....", \
                    "k:X........... s:....X....... t:......xx.... f:........x.X."

constexpr Source kSources[] = {
    // ── Rock ────────────────────────────────────────────────────────────────
    {"Straight Rock", "Rock", 4, 4, 118, 0.0f,
     "k:X.......X....... s:....X.......X... h:X.x.X.x.X.x.X.x.",
     "k:X.....x.X.x..... s:....X.......X..o d:X.x.X.x.X.x.X.x.", ROCK_FILLS},
    {"Driving Rock", "Rock", 4, 4, 138, 0.0f,
     "k:X.x...x.X.x...x. s:....X.......X... h:X.x.X.x.X.x.X.x.",
     "k:X.x...x.X.x...x. s:....X.......X... p:X...X...X...X...", ROCK_FILLS},
    {"Slow Ballad", "Rock", 4, 4, 72, 0.0f,
     "k:X.........x..... r:....X.......X... h:x.o.x.o.x.o.x.o.",
     "k:X......xx.x..... s:....X.......X... d:x.o.x.o.x.o.x.o.", LIGHT_FILLS},
    {"Half Time", "Rock", 4, 4, 140, 0.0f,
     "k:X.....x......... s:........X....... h:X.x.X.x.X.x.X.x.",
     "k:X.....x...x...x. s:........X....... d:X...X...X...X...", ROCK_FILLS},
    {"Rock Shuffle", "Rock", 4, 3, 122, 0.0f,
     "k:X.....X.x... s:...X.....X.. h:X.xX.xX.xX.x",
     "k:X....xX.x..x s:...X.....X.. d:X.xX.xX.xX.x", SWING_FILLS},
    {"Tom Groove", "Rock", 4, 4, 104, 0.0f,
     "k:X...X...X...X... s:....X.......X... f:X.xx..x.X.xx..x.",
     "k:X...X...X...X... s:....X.......X... f:X.xx..x.X.x..... t:............x.x.", ROCK_FILLS},
    {"Punk", "Rock", 4, 4, 180, 0.0f,
     "k:X.....x.X.....x. s:....X.......X... h:X.X.X.X.X.X.X.X.",
     "k:X...X...X...X... s:..X...X...X...X. d:X.X.X.X.X.X.X.X.", ROCK_FILLS},
    // ── Pop ─────────────────────────────────────────────────────────────────
    {"Clean Pop", "Pop", 4, 4, 112, 0.0f,
     "k:X......xX....... s:....X.......X... h:x.x.x.x.x.x.x.x.",
     "k:X......xX.x..... s:....X.......X... h:x.xox.xox.xox.x. p:..............x.", LIGHT_FILLS},
    {"Dance Pop", "Pop", 4, 4, 122, 0.0f,
     "k:X...X...X...X... c:....X.......X... h:..x...x...x...x.",
     "k:X...X...X...X... c:....X.......X..x p:..x...x...x...x. a:xoxoxoxoxoxoxoxo", ELEC_FILLS},
    {"Sixteenth Pop", "Pop", 4, 4, 98, 0.0f,
     "k:X..x......X..... s:....X.......X... h:xoxoxoxoxoxoxoxo",
     "k:X..x..x...X..x.. s:....X..o.o..X... h:xoxoxoxoxoxoxo.. p:..............x.", LIGHT_FILLS},
    {"Six Eight Ballad", "Pop", 4, 3, 66, 0.0f,
     "k:X.....X..... s:...X.....X.. h:xxxxxxxxxxxx",
     "k:X....xX.x... s:...X.....X.. d:XxxXxxXxxXxx", SWING_FILLS},
    // ── Funk and Soul ───────────────────────────────────────────────────────
    {"Tight Funk", "Funk & Soul", 4, 4, 104, 0.1f,
     "k:X.x.......X..x.. s:....X..o.o..X..o h:x.x.x.x.x.x.x.x.",
     "k:X.x....x..X..x.. s:....X..o.o..X..o h:xoxoxoxoxoxoxo.. p:..............x.", LIGHT_FILLS},
    {"Broken Funk", "Funk & Soul", 4, 4, 112, 0.0f,
     "k:X.x.......xx....X.x.......x..... s:....X..o.o..X..o....X..o.o....X. h:x.x.x.x.x.x.x.x.x.x.x.x.x.x.x.x.",
     "k:X.x.......xx....X.x.......x..... s:....X..o.o..X..o....X..o.o....X. d:x.x.x.x.x.x.x.x.x.x.x.x.x.x.x.x.", ROCK_FILLS},
    {"Soul Train Beat", "Funk & Soul", 4, 4, 108, 0.0f,
     "k:X...X...X...X... s:....X.......X... h:x.xxx.xxx.xxx.xx",
     "k:X...X..xX...X... s:....X.......X..o h:x.x.x.x.x.x.x.x. p:..x...x...x...x.", LIGHT_FILLS},
    {"Slow Soul", "Funk & Soul", 4, 4, 84, 0.3f,
     "k:X..x...x..x..... s:....X.......X... h:x.x.x.x.x.x.x.x.",
     "k:X..x...x..x....x s:....X..o....X.o. d:x.x.x.x.x.x.x.x.", LIGHT_FILLS},
    // ── Jazz ────────────────────────────────────────────────────────────────
    {"Medium Swing", "Jazz", 4, 3, 144, 0.0f,
     "d:X..x.xX..x.x h:...x.....x.. k:o..o..o..o..",
     "d:X..x.xX..x.x h:...x.....x.. k:o.....o....x s:.....o....o.", SWING_FILLS},
    {"Fast Swing", "Jazz", 4, 3, 216, 0.0f,
     "d:X..x.xX..x.x h:...x.....x..",
     "d:X..x.xX..x.x h:...x.....x.. s:..o......o.. k:.....x......", SWING_FILLS},
    {"Jazz Waltz", "Jazz", 3, 3, 160, 0.0f,
     "d:X..x.xx.. h:...x..... k:x........",
     "d:X..x.xx.x h:...x..... k:x....x... s:........o",
     "k:X........ s:...x.xxxx d:X........", "k:X........ s:x.x...... t:...x.x... f:......x.x"},
    {"Soft Brushes", "Jazz", 4, 3, 92, 0.0f,
     "s:o..x..o..x.. h:...x.....x.. k:o.....o.....",
     "s:o.ox..o.ox.o h:...x.....x.. k:o.....o..o..", SWING_FILLS},
    // ── Latin ───────────────────────────────────────────────────────────────
    {"Bossa", "Latin", 4, 4, 132, 0.0f,
     "k:x..xx..xx..xx..xx..xx..xx..xx..x r:x..x..x...x..x..x..x..x...x..x.. h:xoxoxoxoxoxoxoxoxoxoxoxoxoxoxoxo",
     "k:x..xx..xx..xx..xx..xx..xx..xx..x r:x..x..x...x..x..x..x..x...x..x.. d:x.x.x.x.x.x.x.x.x.x.x.x.x.x.x.x.", LATIN_FILLS},
    {"Samba", "Latin", 4, 4, 108, 0.0f,
     "k:x..xX..xx..xX..x a:XoxXoxXoXoxXoxXo r:x.x..x.x.x.x..x.",
     "k:x..xX..xx..xX..x a:XoxXoxXoXoxXoxXo s:x.xo.x.xox.xo.x. b:x...x...x...x...", LATIN_FILLS},
    {"Cha Cha", "Latin", 4, 4, 120, 0.0f,
     "k:x.....x.x.....x. b:X...x...X...x... g:x...x...x....... l:............x.x. a:x.o.x.o.x.o.x.o.",
     "k:x.....x.x.....x. b:X.x.x.x.X.x.x.x. g:x...x...x....... l:............x.x. r:....x.......x...", LATIN_FILLS},
    {"Mambo", "Latin", 4, 4, 184, 0.0f,
     "k:......x.......x. b:X.x.xoxoX.xoxoxo g:....x.......x... l:x.....xx......xx",
     "k:......x.......x. b:X.x.xoxoX.xoxoxo s:..x..x....x..x.. l:x.....xx......xx", LATIN_FILLS},
    {"Latin Pop Dembow", "Latin", 4, 4, 94, 0.0f,
     "k:X...X...X...X... s:...x..x....x..x. h:x.x.x.x.x.x.x.x.",
     "k:X...X...X...X... s:...X..X....X..X. h:xoxoxoxoxoxoxoxo c:......x.......x.", ELEC_FILLS},
    // ── Electronic ──────────────────────────────────────────────────────────
    {"House", "Electronic", 4, 4, 124, 0.0f,
     "k:X...X...X...X... c:....X.......X... p:..x...x...x...x.",
     "k:X...X...X...X... c:....X.......X..x p:..x...x...x...x. h:xo.oxo.oxo.oxo.o a:..x...x...x...x.", ELEC_FILLS},
    {"Techno", "Electronic", 4, 4, 132, 0.0f,
     "k:X...X...X...X... h:..x...x...x...x. r:...x..x....x..x.",
     "k:X...X...X...X... p:..x...x...x...x. h:xx.xxx.xxx.xxx.x c:....x.......x...", ELEC_FILLS},
    {"Trance", "Electronic", 4, 4, 138, 0.0f,
     "k:X...X...X...X... p:..X...X...X...X. h:xx.xxx.xxx.xxx.x",
     "k:X...X...X...X... p:..X...X...X...X. h:xx.xxx.xxx.xxx.x c:....X.......X... d:X...X...X...X...", ELEC_FILLS},
    {"Two Step", "Electronic", 4, 4, 132, 0.45f,
     "k:X.........x..... c:....X.......X... h:x.xx..xxx.x..xx.",
     "k:X......x..x..... c:....X.......X..x h:x.xx..xxx.x..xx. r:.......x.o....x.", ELEC_FILLS},
    {"Drum and Bass", "Electronic", 4, 4, 174, 0.0f,
     "k:X.........X..... s:....X.......X... h:x.x.x.x.x.x.x.x.",
     "k:X.........X..... s:....X..o.o..X..o d:x.x.x.x.x.x.x.x.", ROCK_FILLS},
    {"Breakbeat", "Electronic", 4, 4, 130, 0.0f,
     "k:X.X.......X....X..X.......X..... s:....X..o.X..X..o....X..o.X..X... h:x.x.x.x.x.x.x.x.x.x.x.x.x.x.x.x.",
     "k:X.X.......X....X..X.......X..... s:....X..o.X..X..o....X..o.X..X... p:..x...x...x...x...x...x...x...x.", ROCK_FILLS},
    // ── Hip-Hop ─────────────────────────────────────────────────────────────
    {"Boom Bap", "Hip-Hop", 4, 4, 90, 0.4f,
     "k:X......x..X..... s:....X.......X... h:x.x.x.x.x.x.x.x.",
     "k:X..x...x..X....x s:....X.......X..o h:x.x.x.x.x.x.x... p:..............x.", LIGHT_FILLS},
    {"Trap", "Hip-Hop", 4, 4, 140, 0.0f,
     "k:X.....x......X.. c:........X....... h:x.x.x.x.x.x.xxx.",
     "k:X.....x....x.X.. c:........X....... h:x.xxx.x.xxx.xxxx p:..............x.", ELEC_FILLS},
    {"Laid Back", "Hip-Hop", 4, 4, 78, 0.6f,
     "k:X.....xx..x..... s:....X.......X... h:x.x.x.x.x.x.x.x.",
     "k:X.....xx..x....x r:....X.......X... h:xox.xox.xox.xox. a:..x...x...x...x.", LIGHT_FILLS},
    // ── Synthwave ───────────────────────────────────────────────────────────
    {"Night Drive", "Synthwave", 4, 4, 100, 0.0f,
     "k:X...X...X...X... s:....X.......X... h:x.xxx.xxx.xxx.xx",
     "k:X...X...X...X... s:....X.......X... c:....X.......X... p:..x...x...x...x.", ROCK_FILLS},
    {"Neon Chase", "Synthwave", 4, 4, 118, 0.0f,
     "k:X.....x.X.....x. s:....X.......X... h:xxxxxxxxxxxxxxxx",
     "k:X.....x.X..x..x. s:....X.......X... h:xxxxxxxxxxxxxxxx t:.............x.. m:..............x. f:...............x", ROCK_FILLS},
    {"Dark Pulse", "Synthwave", 4, 4, 110, 0.0f,
     "k:X.xxX.xxX.xxX.xx s:....X.......X... h:..x...x...x...x.",
     "k:X.xxX.xxX.xxX.xx s:....X.......X... p:..X...X...X...X. f:..............xx", ROCK_FILLS},
    {"Slow Neon", "Synthwave", 4, 4, 84, 0.0f,
     "k:X.....x...x..... s:....X.......X... h:x.x.x.x.x.x.x.x.",
     "k:X.....x...x..... s:....X.......X... c:............x... h:xoxoxoxoxoxoxoxo t:..........x.....", ROCK_FILLS},
    // ── World ───────────────────────────────────────────────────────────────
    {"One Drop", "World", 4, 4, 76, 0.25f,
     "k:........X....... r:........X....... h:x.x.x.x.x.x.x.x.",
     "k:X.......X....... r:........X..x.... h:x.xxx.x.x.xxx.x.", LIGHT_FILLS},
    {"Afro Groove", "World", 4, 4, 110, 0.0f,
     "k:X..x..x...X..x.. s:..o..o....o..o.. b:X..x..x.x..x..x. a:xoxoxoxoxoxoxoxo",
     "k:X..x..x...X..x.. s:..o..X....o..X.. b:X..x..x.x..x..x. g:..xx....x..x.... l:......x.......x.", LATIN_FILLS},
    {"Waltz", "World", 3, 4, 96, 0.0f,
     "k:X........... s:....x...x... h:x...x...x...",
     "k:X.......x... s:....x...x... d:x.x.x.x.x.x.", THREE_FILLS},
    {"Country Train", "World", 4, 4, 112, 0.0f,
     "k:X...X...X...X... s:oxXoox.XoxXoox.X",
     "k:X...X...X...X... s:oxXoox.XoxXoox.X h:..x...x...x...x.", LIGHT_FILLS},
    {"March", "World", 4, 4, 116, 0.0f,
     "k:X...x...X...x... s:x.xxx.x.x.xxxxx.",
     "k:X...x...X...x... s:x.xxx.x.x.xxxxx. y:X............... h:....x.......x...", LIGHT_FILLS},
};

int noteFor(char lane)
{
    switch (lane)
    {
        case 'k': return 36; case 's': return 38; case 'r': return 37; case 'c': return 39;
        case 'h': return 42; case 'p': return 46; case 'd': return 51; case 'y': return 49;
        case 't': return 48; case 'm': return 45; case 'f': return 41; case 'b': return 56;
        case 'a': return 70; case 'g': return 62; case 'l': return 64;
        default: return -1;
    }
}

Rhythm::Part parse(const char* text, int stepsPerBar)
{
    Rhythm::Part part;
    int step = 0, note = -1, longest = 0;
    for (const char* c = text; *c != 0; ++c)
    {
        if (c[1] == ':') { note = noteFor(*c); step = 0; ++c; continue; }
        if (*c == ' ') continue;
        const float velocity = *c == 'X' ? 0.95f : *c == 'x' ? 0.72f : *c == 'o' ? 0.36f : 0.0f;
        if (velocity > 0.0f && note >= 0) part.hits.push_back({step, note, velocity});
        longest = std::max(longest, ++step);
    }
    part.steps = longest > stepsPerBar ? 2 * stepsPerBar : stepsPerBar;
    std::stable_sort(part.hits.begin(), part.hits.end(), [](const auto& x, const auto& y) { return x.step < y.step; });
    return part;
}

} // namespace

const std::vector<Rhythm>& getRhythms()
{
    static const std::vector<Rhythm> rhythms = [] {
        std::vector<Rhythm> list;
        for (const auto& s : kSources)
        {
            const int bar = s.beats * s.stepsPerBeat;
            list.push_back({s.name, s.category, s.beats, s.stepsPerBeat, s.tempo, s.swing,
                            parse(s.a, bar), parse(s.b, bar), parse(s.fill1, bar), parse(s.fill2, bar)});
        }
        return list;
    }();
    return rhythms;
}

const char* getDrumKitName(int index)
{
    static const char* const names[kNumDrumKits] = {
        "Standard", "Room", "Power", "Analog Deep", "Analog Punch", "Electronic", "Jazz", "Brush", "Orchestra",
        "Effects", "Latin", "Metal", "Vintage", "Dance", "Acoustic", "Hip-Hop", "Percussion", "Cinematic"};
    return index >= 0 && index < kNumDrumKits ? names[index] : "";
}

// ── Player ───────────────────────────────────────────────────────────────────

RhythmMachine::RhythmMachine()
{
    getRhythms();
    prepare(48000.0);
}

void RhythmMachine::prepare(double sampleRate)
{
    // The position is counted in samples of the old rate: go on from here.
    base_ = position_;
    samples_ = 0;
    sampleRate_ = sampleRate;
    kit_ = std::make_unique<DrumKit>(sampleRate);
    scratchLeft_.assign(256, 0.0f);
    scratchRight_.assign(256, 0.0f);
    wasHostPlaying_ = false;
}

double RhythmMachine::timeOf(int64_t step) const
{
    const auto& r = getRhythms()[static_cast<size_t>(rhythm_)];
    const double late = r.stepsPerBeat == 4 && step % 2 != 0 ? r.swing * 0.5 : 0.0;
    return origin_ + (static_cast<double>(step) + late) / r.stepsPerBeat;
}

// Finds the next step from a position. Bars are counted from origin_.
void RhythmMachine::goTo(double beat)
{
    const auto& r = getRhythms()[static_cast<size_t>(rhythm_)];
    step_ = std::max<int64_t>(0, static_cast<int64_t>(std::floor((beat - origin_) * r.stepsPerBeat)) - 1);
    while (timeOf(step_) < beat - 1.0e-6)
        ++step_;
    filling_.store(false, std::memory_order_relaxed);
    crashNext_ = false;
}

bool RhythmMachine::renderKit(float* left, float* right, int from, int to)
{
    bool sounded = false;
    while (from < to && !kit_->isSilent())
    {
        const int n = std::min(to - from, static_cast<int>(scratchLeft_.size()));
        kit_->process(scratchLeft_.data(), scratchRight_.data(), static_cast<uint32_t>(n));
        for (int i = 0; i < n; ++i)
        {
            left[from + i] += kGain * scratchLeft_[static_cast<size_t>(i)];
            right[from + i] += kGain * scratchRight_[static_cast<size_t>(i)];
        }
        from += n;
        sounded = true;
    }
    return sounded;
}

void RhythmMachine::playStep(const Settings& settings)
{
    const auto& rhythms = getRhythms();
    const Rhythm* r = &rhythms[static_cast<size_t>(rhythm_)];
    const int perBar = r->stepsPerBar();
    const int inBar = static_cast<int>(step_ % perBar);

    if (inBar == 0)
    {
        // Another rhythm or variation starts with a bar.
        if (settings.rhythm != rhythm_)
        {
            const double now = timeOf(step_);
            rhythm_ = settings.rhythm;
            if (!wasHostPlaying_)
            {
                origin_ = now;
                step_ = 0;
            }
            else
            {
                const bool crash = crashNext_;
                goTo(now);
                crashNext_ = crash;
            }
            playStep(settings);
            return;
        }
        variation_ = settings.variation;
        const auto bar = step_ / perBar;
        if (filling_.load(std::memory_order_relaxed))
            ++fillNumber_;
        filling_.store(settings.autoFill > 0 && (bar + 1) % settings.autoFill == 0, std::memory_order_relaxed);
    }
    // Asked for in the last beat of a bar, a fill takes the whole next one.
    if ((inBar <= perBar - r->stepsPerBeat || inBar == 0) && fillRequested_.exchange(false, std::memory_order_acq_rel))
        filling_.store(true, std::memory_order_relaxed);

    const bool filling = filling_.load(std::memory_order_relaxed);
    const auto& part = filling ? (fillNumber_ % 2 == 0 ? r->fill1 : r->fill2) : (variation_ == 0 ? r->a : r->b);
    const int inPart = static_cast<int>(step_ % part.steps);
    if (inBar == 0 && crashNext_)
        kit_->noteOn(49, 0.8f);
    if (inBar == 0) crashNext_ = false;
    if (filling) crashNext_ = true;
    for (const auto& hit : part.hits)
        if (hit.step == inPart)
            kit_->noteOn(hit.note, hit.velocity);

    beat_.store(inBar / r->stepsPerBeat, std::memory_order_relaxed);
    ++step_;
}

bool RhythmMachine::process(float* left, float* right, int numSamples, const Settings& given, const Host& host)
{
    auto settings = given;
    settings.rhythm = std::clamp(settings.rhythm, 0, static_cast<int>(getRhythms().size()) - 1);
    kit_->setKitPreset(std::clamp(settings.kit, 0, kNumDrumKits - 1));
    kit_->setLevel(settings.level);

    if (wait_.exchange(false, std::memory_order_acq_rel))
    {
        wasOn_ = settings.on;
        freeRun_ = false;
    }
    if (start_.exchange(false, std::memory_order_acq_rel) && !freeRun_)
        wasOn_ = false;
    if (settings.on && !wasOn_ && !host.playing)
    {
        freeRun_ = true;
        origin_ = position_ = base_ = 0.0;
        samples_ = 0;
        rhythm_ = settings.rhythm;
        goTo(0.0);
    }
    const bool starts = settings.on && !wasOn_;
    wasOn_ = settings.on;
    if (!settings.on || host.playing) freeRun_ = false;

    const bool follows = settings.on && host.playing;
    const bool runs = follows || freeRun_;
    if (!runs) fillRequested_.store(false, std::memory_order_relaxed);
    running_.store(runs, std::memory_order_relaxed);

    int done = 0;
    bool sounded = false;
    if (runs)
    {
        const double beatsPerSample = std::clamp(follows ? host.bpm : static_cast<double>(settings.tempo), 20.0, 400.0) / 60.0 / sampleRate_;
        if (follows && (!wasHostPlaying_ || starts || std::abs(host.beat - position_) > 0.02))
        {
            origin_ = 0.0; // bars are counted from the start of the song
            wasHostPlaying_ = true;
            rhythm_ = settings.rhythm;
            variation_ = settings.variation; // from here, not only from the next bar
            goTo(host.beat);
        }
        wasHostPlaying_ = follows;
        if (follows)
        {
            base_ = host.beat;
            samples_ = 0;
        }
        else if (settings.tempo != baseTempo_)
        {
            base_ = position_;
            samples_ = 0;
        }
        baseTempo_ = follows ? 0.0 : settings.tempo;
        const auto sampleOf = [&](int64_t step) {
            return static_cast<int64_t>(std::ceil((timeOf(step) - base_) / beatsPerSample - 1.0e-3)) - samples_;
        };
        for (auto due = sampleOf(step_); due < numSamples; due = sampleOf(step_))
        {
            // A new rhythm can start with a step that is already due.
            const int at = static_cast<int>(std::max<int64_t>(due, done));
            sounded |= renderKit(left, right, done, at);
            done = at;
            playStep(settings);
        }
        samples_ += numSamples;
        position_ = base_ + static_cast<double>(samples_) * beatsPerSample;
    }
    else
    {
        wasHostPlaying_ = false;
        filling_.store(false, std::memory_order_relaxed);
    }
    sounded |= renderKit(left, right, done, numSamples);
    return sounded;
}

} // namespace opensynth
