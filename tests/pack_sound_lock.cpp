// Pack sound lock: renders every preset of the paid preset packs through the
// plugin's own user-preset loader and fails if one no longer sounds like the
// preview that ships with the pack.
//
// The packs are not part of this repository. Point the tool at pack folders
// that each hold
//     user_presets.json      the presets as shipped
//     preview_manifest.json  the note phrase of every preview (pack sources)
//     previews/<name>.ogg    the shipped previews
//
// Usage:
//   pack_sound_lock [--results <file.tsv>] [--keep-renders <dir>] [--expect <n>] [--block <n>]
//                   <pack-dir> [<pack-dir> ...]
//   OPEN_SYNTH_PACKS=<dir with one sub-folder per pack> pack_sound_lock
//
// Exit code: 0 every preset matches, 1 at least one moved, 2 usage error or
// nothing to check. See docs/PACK_SOUND_LOCK.md.
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include "plugin_processor.h"
#include "user_preset_manager.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace opensynth;

namespace {

// ── Render protocol: the one the pack previews were made with ──────────────
constexpr double kSampleRate = 48000.0;
constexpr int    kGrid       = 512;     // the block size of the preview harness
int gHostBlock = kGrid;                  // --block: the result must not depend on it
constexpr float  kPeakTarget = 0.891f;   // -1 dBFS
constexpr double kFadeSecs   = 0.05;

// ── Match limits ───────────────────────────────────────────────────────────
// The previews are lossy (Ogg Vorbis q5). The same audio before and after that
// encoding scores at worst: spectrum 2.3 dB, envelope 0.999, waveform 0.975.
constexpr double kMaxSpectrumDb = 2.5;
constexpr double kMinEnvelope   = 0.995;
constexpr double kMinWaveform   = 0.97;

constexpr int kFftOrder = 11;
constexpr int kFftSize  = 1 << kFftOrder;
constexpr int kHop      = 512;
constexpr int kEnvFrame = 960;           // 20 ms

enum class Rule { Full, EnvelopeOnly, KnownMismatch };

struct Exception { const char* stem; Rule rule; const char* why; };

// Every entry is a debt, not a pass. KnownMismatch presets are reported on
// every run and fail the lock as soon as they start matching, so the entry
// gets removed.
const Exception kExceptions[] = {
    { "sd-radio-sun", Rule::EnvelopeOnly,
      "built on the noise oscillator: the waveform is random, only its level over time can match" },
    { "ds-glass-orbit", Rule::KnownMismatch,
      "vibraphone model: matched its preview on no engine version tested (2.2.0, 2.3.0, master)" },
    { "sd-glass-horizon", Rule::KnownMismatch,
      "vibraphone model: matched its preview on no engine version tested (2.2.0, 2.3.0, master)" },
};

struct Scores { double spectrumDb = 99.0, envelope = 0.0, waveform = 0.0; bool silent = false; };

struct Row {
    juce::String pack, name, stem, status, detail;
    Scores s;
};

std::vector<float> toMono(const juce::AudioBuffer<float>& b, int n)
{
    std::vector<float> m((size_t) n, 0.0f);
    const int chans = b.getNumChannels();
    for (int c = 0; c < chans; ++c) {
        auto* d = b.getReadPointer(c);
        for (int i = 0; i < n; ++i) m[(size_t) i] += d[i] / (float) chans;
    }
    return m;
}

// Log-magnitude spectrogram, one row of kFftSize/2+1 bins per frame.
std::vector<std::vector<float>> spectrogram(std::vector<float> mono)
{
    if ((int) mono.size() < kFftSize) mono.resize((size_t) kFftSize, 0.0f);
    juce::dsp::FFT fft(kFftOrder);
    std::vector<float> window((size_t) kFftSize);
    for (int i = 0; i < kFftSize; ++i)
        window[(size_t) i] = 0.5f - 0.5f * std::cos(2.0f * juce::MathConstants<float>::pi * (float) i / (float) (kFftSize - 1));
    const int frames = 1 + ((int) mono.size() - kFftSize) / kHop;
    std::vector<std::vector<float>> out((size_t) frames);
    std::vector<float> work((size_t) kFftSize * 2);
    for (int f = 0; f < frames; ++f) {
        std::fill(work.begin(), work.end(), 0.0f);
        for (int i = 0; i < kFftSize; ++i)
            work[(size_t) i] = mono[(size_t) (f * kHop + i)] * window[(size_t) i];
        fft.performFrequencyOnlyForwardTransform(work.data());
        auto& row = out[(size_t) f];
        row.resize((size_t) kFftSize / 2 + 1);
        for (size_t k = 0; k < row.size(); ++k)
            row[k] = 20.0f * std::log10(work[k] + 1e-9f);
    }
    return out;
}

std::vector<double> envelope(const std::vector<float>& mono)
{
    const int frames = (int) mono.size() / kEnvFrame;
    std::vector<double> e((size_t) frames);
    for (int f = 0; f < frames; ++f) {
        double sum = 0.0;
        for (int i = 0; i < kEnvFrame; ++i) { double v = mono[(size_t) (f * kEnvFrame + i)]; sum += v * v; }
        e[(size_t) f] = std::sqrt(sum / kEnvFrame + 1e-20);
    }
    return e;
}

double correlation(const std::vector<double>& a, const std::vector<double>& b)
{
    const size_t n = std::min(a.size(), b.size());
    if (n < 2) return 0.0;
    double ma = 0, mb = 0;
    for (size_t i = 0; i < n; ++i) { ma += a[i]; mb += b[i]; }
    ma /= (double) n; mb /= (double) n;
    double sab = 0, saa = 0, sbb = 0;
    for (size_t i = 0; i < n; ++i) { sab += (a[i] - ma) * (b[i] - mb); saa += (a[i] - ma) * (a[i] - ma); sbb += (b[i] - mb) * (b[i] - mb); }
    return (saa > 0 && sbb > 0) ? sab / std::sqrt(saa * sbb) : 0.0;
}

// Best normalised correlation of the first four seconds within +-10 ms.
double waveformMatch(const std::vector<float>& a, const std::vector<float>& b)
{
    const int n = std::min((int) std::min(a.size(), b.size()), (int) (kSampleRate * 4));
    double best = 0.0;
    for (int lag = -480; lag <= 480; lag += 8) {
        const int ao = lag > 0 ? lag : 0, bo = lag < 0 ? -lag : 0;
        const int m = n - std::abs(lag);
        if (m <= 0) continue;
        double sab = 0, saa = 0, sbb = 0;
        for (int i = 0; i < m; ++i) {
            const double x = a[(size_t) (ao + i)], y = b[(size_t) (bo + i)];
            sab += x * y; saa += x * x; sbb += y * y;
        }
        const double den = std::sqrt(saa * sbb);
        if (den > 0) best = std::max(best, sab / den);
    }
    return best;
}

Scores compare(const juce::AudioBuffer<float>& reference, const juce::AudioBuffer<float>& render)
{
    Scores s;
    const int n = std::min(reference.getNumSamples(), render.getNumSamples());
    const float refPeak = reference.getMagnitude(0, n), renPeak = render.getMagnitude(0, n);
    if (renPeak < 1e-6f || refPeak < 1e-6f) { s.silent = true; return s; }
    auto ref = toMono(reference, n), ren = toMono(render, n);
    for (auto& v : ref) v /= refPeak;
    for (auto& v : ren) v /= renPeak;

    const auto specRef = spectrogram(ref), specRen = spectrogram(ren);
    float top = -1e9f;
    for (auto& row : specRef) for (float v : row) top = std::max(top, v);
    for (auto& row : specRen) for (float v : row) top = std::max(top, v);
    const float floorDb = top - 60.0f;
    double sum = 0.0; long count = 0;
    const size_t frames = std::min(specRef.size(), specRen.size());
    for (size_t f = 0; f < frames; ++f)
        for (size_t k = 0; k < specRef[f].size(); ++k) {
            const float a = specRef[f][k], b = specRen[f][k];
            if (a > floorDb || b > floorDb) { sum += std::abs(std::max(a, floorDb) - std::max(b, floorDb)); ++count; }
        }
    s.spectrumDb = count > 0 ? sum / (double) count : 0.0;
    s.envelope = correlation(envelope(ref), envelope(ren));
    s.waveform = waveformMatch(ref, ren);
    return s;
}

// Same steps as the pack preview harness: fresh processor, preset through
// UserPresetManager, then prepare, render in blocks, fade, peak-normalise.
juce::AudioBuffer<float> render(const UserPreset& preset, const juce::var& spec)
{
    std::srand(1);
    OpenSynthProcessor p;
    UserPresetManager mgr(juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("open-synth-pack-sound-lock"));
    mgr.loadPreset(preset, p.getParameters());
    p.setPlayConfigDetails(0, 2, kSampleRate, gHostBlock);
    p.prepareToPlay(kSampleRate, gHostBlock);

    const int total = (int) ((double) spec["seconds"] * kSampleRate);
    // 2.2.0 started every note at the start of its block, so that is where the
    // notes of the previews are. The plugin now plays a note where it is sent.
    const auto onGrid = [](double seconds) { return (int) (seconds * kSampleRate) / kGrid * kGrid; };
    struct Ev { int sample; juce::MidiMessage m; };
    std::vector<Ev> evs;
    if (auto* notes = spec["notes"].getArray())
        for (auto& n : *notes) {
            const int note = n["note"], vel = n["vel"];
            const double start = n["start"], len = n["len"];
            evs.push_back({ onGrid(start), juce::MidiMessage::noteOn(1, note, (juce::uint8) vel) });
            evs.push_back({ onGrid(start + len), juce::MidiMessage::noteOff(1, note) });
        }

    juce::AudioBuffer<float> all(2, total); all.clear();
    juce::AudioBuffer<float> buf(2, gHostBlock);
    for (int pos = 0; pos < total; pos += gHostBlock) {
        const int n = std::min(gHostBlock, total - pos);
        buf.setSize(2, n, false, false, true); buf.clear();
        juce::MidiBuffer midi;
        for (auto& e : evs) if (e.sample >= pos && e.sample < pos + n) midi.addEvent(e.m, e.sample - pos);
        p.processBlock(buf, midi);
        for (int c = 0; c < 2; ++c) all.copyFrom(c, pos, buf, c, 0, n);
    }
    p.releaseResources();

    const int fade = std::min(total, (int) (kFadeSecs * kSampleRate));
    for (int c = 0; c < 2; ++c) all.applyGainRamp(c, total - fade, fade, 1.0f, 0.0f);
    const float peak = all.getMagnitude(0, total);
    if (peak > 1e-6f) all.applyGain(kPeakTarget / peak);
    return all;
}

bool readPreview(const juce::File& file, juce::AudioBuffer<float>& out, juce::String& error)
{
    juce::OggVorbisAudioFormat ogg;
    std::unique_ptr<juce::AudioFormatReader> reader(ogg.createReaderFor(file.createInputStream().release(), true));
    if (reader == nullptr) { error = "preview is not a readable Ogg Vorbis file"; return false; }
    if (std::abs(reader->sampleRate - kSampleRate) > 0.5) { error = "preview is not 48 kHz"; return false; }
    out.setSize((int) reader->numChannels, (int) reader->lengthInSamples);
    reader->read(&out, 0, (int) reader->lengthInSamples, 0, true, true);
    return true;
}

void writeWav(const juce::AudioBuffer<float>& audio, const juce::File& file)
{
    file.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::FileOutputStream> os(file.createOutputStream());
    if (os == nullptr) return;
    std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(os.get(), kSampleRate, 2, 24, {}, 0));
    if (w != nullptr) { os.release(); w->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()); }
}

void checkPack(const juce::File& dir, const juce::File& keepDir, std::vector<Row>& rows)
{
    const auto presets = juce::JSON::parse(dir.getChildFile("user_presets.json"));
    const auto manifest = juce::JSON::parse(dir.getChildFile("preview_manifest.json"));
    const auto* list = presets.getArray();
    if (list == nullptr || !manifest.isObject()) {
        Row r; r.pack = dir.getFileName(); r.name = "(pack)"; r.status = "FAIL";
        r.detail = "user_presets.json or preview_manifest.json missing or unreadable";
        rows.push_back(r);
        return;
    }
    for (auto& item : *list) {
        Row r; r.pack = dir.getFileName();
        auto preset = UserPreset::fromJSON(item);
        if (!preset) { r.name = "(entry)"; r.status = "FAIL"; r.detail = "not a preset"; rows.push_back(r); continue; }
        r.name = preset->name;
        const auto spec = manifest[juce::Identifier(preset->name)];
        if (!spec.isObject()) { r.status = "FAIL"; r.detail = "no phrase in preview_manifest.json"; rows.push_back(r); continue; }
        r.stem = juce::File::createFileWithoutCheckingPath(spec["file"].toString()).getFileNameWithoutExtension();
        const auto previewFile = dir.getChildFile("previews").getChildFile(r.stem + ".ogg");
        juce::AudioBuffer<float> preview; juce::String error;
        if (!previewFile.existsAsFile()) { r.status = "FAIL"; r.detail = "shipped preview missing"; rows.push_back(r); continue; }
        if (!readPreview(previewFile, preview, error)) { r.status = "FAIL"; r.detail = error; rows.push_back(r); continue; }

        auto audio = render(*preset, spec);
        if (keepDir != juce::File()) { keepDir.createDirectory(); writeWav(audio, keepDir.getChildFile(r.stem + ".wav")); }
        r.s = compare(preview, audio);

        Rule rule = Rule::Full; const char* why = "";
        for (auto& e : kExceptions) if (r.stem == e.stem) { rule = e.rule; why = e.why; }

        juce::StringArray moved;
        if (r.s.silent) moved.add("silent");
        if (r.s.envelope < kMinEnvelope) moved.add("level over time");
        if (rule != Rule::EnvelopeOnly) {
            if (r.s.spectrumDb > kMaxSpectrumDb) moved.add("tone");
            if (r.s.waveform < kMinWaveform) moved.add("waveform");
        }
        if (rule == Rule::KnownMismatch) {
            if (moved.isEmpty()) { r.status = "FAIL"; r.detail = "listed as a known mismatch but now matches: remove its exception"; }
            else { r.status = "KNOWN"; r.detail = why; }
        } else if (moved.isEmpty()) {
            r.status = "ok"; r.detail = rule == Rule::EnvelopeOnly ? why : "";
        } else {
            r.status = "FAIL"; r.detail = "moved: " + moved.joinIntoString(", ");
        }
        rows.push_back(r);
    }
}

} // namespace

int main(int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    juce::File results, keep; int expect = -1;
    juce::Array<juce::File> packs;
    const auto cwd = juce::File::getCurrentWorkingDirectory();
    for (int i = 1; i < argc; ++i) {
        const juce::String a(argv[i]);
        if (a == "--results" && i + 1 < argc) results = cwd.getChildFile(argv[++i]);
        else if (a == "--keep-renders" && i + 1 < argc) keep = cwd.getChildFile(argv[++i]);
        else if (a == "--expect" && i + 1 < argc) expect = std::atoi(argv[++i]);
        else if (a == "--block" && i + 1 < argc) gHostBlock = juce::jlimit(1, 8192, std::atoi(argv[++i]));
        else if (a.startsWith("--")) { std::fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
        else packs.add(cwd.getChildFile(a));
    }
    if (packs.isEmpty())
        if (const char* env = std::getenv("OPEN_SYNTH_PACKS"))
            for (auto& d : juce::File(cwd.getChildFile(env)).findChildFiles(juce::File::findDirectories, false))
                if (d.getChildFile("user_presets.json").existsAsFile()) packs.add(d);
    if (packs.isEmpty()) {
        std::fprintf(stderr, "pack_sound_lock: no packs given. Pass pack folders or set OPEN_SYNTH_PACKS.\n");
        return 2;
    }
    packs.sort();

    std::vector<Row> rows;
    for (auto& dir : packs)
        checkPack(dir, keep == juce::File() ? juce::File() : keep.getChildFile(dir.getFileName()), rows);

    int ok = 0, known = 0, failed = 0;
    juce::String tsv = "pack\tpreset\tstatus\tspectrum_db\tenvelope\twaveform\tdetail\n";
    for (auto& r : rows) {
        if (r.status == "ok") ++ok; else if (r.status == "KNOWN") ++known; else ++failed;
        tsv << r.pack << "\t" << r.name << "\t" << r.status << "\t" << juce::String(r.s.spectrumDb, 2) << "\t"
            << juce::String(r.s.envelope, 3) << "\t" << juce::String(r.s.waveform, 3) << "\t" << r.detail << "\n";
        if (r.status != "ok")
            std::printf("%-5s %-14s %-28s spectrum %5.2f dB  envelope %.3f  waveform %.3f  %s\n", r.status.toRawUTF8(),
                        r.pack.toRawUTF8(), r.name.toRawUTF8(), r.s.spectrumDb, r.s.envelope, r.s.waveform, r.detail.toRawUTF8());
    }
    if (results != juce::File()) results.replaceWithText(tsv);
    std::printf("pack sound lock: %d presets in %d packs: %d match their preview, %d known mismatches, %d FAILED\n",
                (int) rows.size(), packs.size(), ok, known, failed);
    if (expect >= 0 && (int) rows.size() != expect) {
        std::printf("expected %d presets, checked %d\n", expect, (int) rows.size());
        return 1;
    }
    return failed > 0 ? 1 : 0;
}
