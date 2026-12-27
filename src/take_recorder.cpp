#include "take_recorder.h"
#include <algorithm>
#include <cstring>

namespace opensynth {

namespace {
constexpr int kBitsPerSample = 24;
constexpr size_t kMaxEvents = 1 << 18; // about 4 MB; hours of playing
constexpr int kTicksPerBeat = 960;
}

TakeRecorder::~TakeRecorder() { stop(); }

juce::File TakeRecorder::defaultFolder()
{
    return juce::File::getSpecialLocation(juce::File::userMusicDirectory).getChildFile("Open Synth");
}

double TakeRecorder::seconds() const
{
    return static_cast<double>(samples_.load(std::memory_order_relaxed)) / sampleRate_;
}

bool TakeRecorder::start(const juce::File& folder, double sampleRate, double bpm)
{
    const juce::ScopedLock control(control_);
    if (isRecording() || sampleRate <= 0.0 || !folder.createDirectory())
        return false;

    const auto name = "Open Synth " + juce::Time::getCurrentTime().formatted("%Y-%m-%d %H.%M.%S");
    auto file = folder.getChildFile(name + ".wav");
    for (int i = 2; file.exists() || file.withFileExtension("mid").exists(); ++i)
        file = folder.getChildFile(name + " (" + juce::String(i) + ").wav");

    std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
    if (stream == nullptr)
        return false;
    juce::WavAudioFormat format;
    auto writer = format.createWriterFor(stream, juce::AudioFormatWriterOptions{}
                                                     .withSampleRate(sampleRate)
                                                     .withNumChannels(2)
                                                     .withBitsPerSample(kBitsPerSample));
    if (writer == nullptr)
    {
        stream = nullptr;
        file.deleteFile();
        return false;
    }

    thread_.startThread();
    auto threaded = std::make_unique<juce::AudioFormatWriter::ThreadedWriter>(
        writer.release(), thread_, static_cast<int>(sampleRate * 4.0)); // 4 s for a slow disk
    // Often enough that a crash loses little: the header is kept up to date.
    threaded->setFlushInterval(static_cast<int>(sampleRate));
    events_.resize(kMaxEvents);

    const juce::SpinLock::ScopedLockType lock(lock_);
    writer_ = std::move(threaded);
    numEvents_ = 0;
    audioFile_ = file;
    sampleRate_ = sampleRate;
    bpm_ = juce::jlimit(20.0, 300.0, bpm);
    samples_.store(0, std::memory_order_relaxed);
    complete_.store(true, std::memory_order_relaxed);
    recording_.store(true, std::memory_order_release);
    return true;
}

TakeRecorder::Take TakeRecorder::stop()
{
    const juce::ScopedLock control(control_);
    Take take;
    if (!isRecording())
        return take;

    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> writer;
    {
        const juce::SpinLock::ScopedLockType lock(lock_);
        recording_.store(false, std::memory_order_release);
        writer = std::move(writer_);
    }
    writer.reset(); // writes what is left and closes the file
    thread_.stopThread(10000);

    take.audio = audioFile_;
    take.seconds = seconds();
    // The writer does not report a full disk, the size of the file does.
    const auto bytes = samples_.load(std::memory_order_relaxed) * 2 * (kBitsPerSample / 8);
    take.complete = complete_.load(std::memory_order_relaxed) && audioFile_.getSize() >= bytes;
    if (numEvents_ > 0)
    {
        take.midi = audioFile_.withFileExtension("mid");
        if (!writeMidi(take.midi))
            take.complete = false;
    }
    events_ = {};
    return take;
}

void TakeRecorder::addMidi(const juce::MidiBuffer& midi)
{
    if (!isRecording()) return;
    const juce::SpinLock::ScopedTryLockType lock(lock_);
    if (!lock.isLocked() || writer_ == nullptr) return;

    const auto start = samples_.load(std::memory_order_relaxed);
    for (const auto event : midi)
    {
        if (event.numBytes < 1 || event.numBytes > 3 || event.data[0] >= 0xf0)
            continue; // notes and controllers, no clock or system exclusive
        if (numEvents_ == events_.size())
        {
            complete_.store(false, std::memory_order_relaxed);
            return;
        }
        auto& e = events_[numEvents_++];
        e.time = start + event.samplePosition;
        e.size = static_cast<juce::uint8>(event.numBytes);
        std::memcpy(e.bytes, event.data, static_cast<size_t>(event.numBytes));
    }
}

void TakeRecorder::process(const juce::AudioBuffer<float>& audio)
{
    if (!isRecording() || audio.getNumChannels() < 1) return;
    const juce::SpinLock::ScopedTryLockType lock(lock_);
    if (!lock.isLocked() || writer_ == nullptr) return;

    const float* channels[] = {audio.getReadPointer(0), audio.getReadPointer(std::min(1, audio.getNumChannels() - 1))};
    // Parts that do not fit are missing from the file, so the take is marked
    // and its clock, which places the keys, only counts what was written.
    if (writer_->write(channels, audio.getNumSamples()))
        samples_.fetch_add(audio.getNumSamples(), std::memory_order_relaxed);
    else
        complete_.store(false, std::memory_order_relaxed);
}

bool TakeRecorder::writeMidi(const juce::File& file) const
{
    const double ticksPerSample = bpm_ / 60.0 * kTicksPerBeat / sampleRate_;
    juce::MidiMessageSequence track;
    track.addEvent(juce::MidiMessage::tempoMetaEvent(juce::roundToInt(60.0e6 / bpm_)));
    for (size_t i = 0; i < numEvents_; ++i)
        track.addEvent(juce::MidiMessage(events_[i].bytes, events_[i].size, static_cast<double>(events_[i].time) * ticksPerSample));

    // Keys still down at the end are let go there.
    const double end = static_cast<double>(samples_.load(std::memory_order_relaxed)) * ticksPerSample;
    track.updateMatchedPairs();
    std::vector<juce::MidiMessage> open;
    for (auto* holder : track)
        if (holder->message.isNoteOn() && holder->noteOffObject == nullptr)
            open.push_back(juce::MidiMessage::noteOff(holder->message.getChannel(), holder->message.getNoteNumber()).withTimeStamp(end));
    for (const auto& message : open)
        track.addEvent(message);
    track.addEvent(juce::MidiMessage::endOfTrack().withTimeStamp(std::max(end, track.getEndTime())));

    juce::MidiFile midi;
    midi.setTicksPerQuarterNote(kTicksPerBeat);
    midi.addTrack(track);
    juce::FileOutputStream out(file);
    return out.openedOk() && midi.writeTo(out, 0) && out.getStatus().wasOk();
}

} // namespace opensynth
