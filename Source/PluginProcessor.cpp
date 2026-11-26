#include "PluginProcessor.h"
#include "PluginEditor.h"

#include <utility>

namespace
{
const juce::StringArray quantizeNames { "Off", "1/4", "1/8", "1/16", "1/32" };
constexpr double quantizeBeats[] { 0.0, 1.0, 0.5, 0.25, 0.125 };

juce::StringArray scaleNames()
{
    juce::StringArray names;
    for (const auto& s : hum::getScales())
        names.add (s.name);
    return names;
}

juce::StringArray keyNames()
{
    juce::StringArray names;
    for (auto* k : hum::getKeyNames())
        names.add (k);
    return names;
}
} // namespace

HumTuneProcessor::HumTuneProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      Thread ("HumTune analysis"),
      apvts (*this, nullptr, "PARAMS", createLayout())
{
    formats.registerBasicFormats();
    for (auto* id : { ParamIDs::key, ParamIDs::scale, ParamIDs::retune, ParamIDs::amount, ParamIDs::snapMidi })
        apvts.addParameterListener (id, this);
    startThread (juce::Thread::Priority::low);
}

HumTuneProcessor::~HumTuneProcessor()
{
    for (auto* id : { ParamIDs::key, ParamIDs::scale, ParamIDs::retune, ParamIDs::amount, ParamIDs::snapMidi })
        apvts.removeParameterListener (id, this);
    cancelJob = true;
    signalThreadShouldExit();
    jobReady.signal();
    stopThread (10000);
}

juce::AudioProcessorValueTreeState::ParameterLayout HumTuneProcessor::createLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout layout;
    layout.add (std::make_unique<AudioParameterChoice> (ParameterID { ParamIDs::key, 1 }, "Key", keyNames(), 0));
    layout.add (std::make_unique<AudioParameterChoice> (ParameterID { ParamIDs::scale, 1 }, "Scale", scaleNames(), 0));
    layout.add (std::make_unique<AudioParameterFloat> (ParameterID { ParamIDs::retune, 1 }, "Retune Speed",
                                                       NormalisableRange<float> (0.0f, 400.0f, 1.0f, 0.4f), 15.0f,
                                                       AudioParameterFloatAttributes().withLabel ("ms")));
    layout.add (std::make_unique<AudioParameterFloat> (ParameterID { ParamIDs::amount, 1 }, "Correction",
                                                       NormalisableRange<float> (0.0f, 100.0f, 1.0f), 100.0f,
                                                       AudioParameterFloatAttributes().withLabel ("%")));
    layout.add (std::make_unique<AudioParameterBool> (ParameterID { ParamIDs::snapMidi, 1 }, "Snap MIDI to Scale", true));
    layout.add (std::make_unique<AudioParameterChoice> (ParameterID { ParamIDs::quantize, 1 }, "MIDI Quantize", quantizeNames, 0));
    layout.add (std::make_unique<AudioParameterInt> (ParameterID { ParamIDs::midiOctave, 1 }, "MIDI Octave", -3, 3, 0));
    layout.add (std::make_unique<AudioParameterChoice> (ParameterID { ParamIDs::playback, 1 }, "Playback",
                                                        StringArray { "Tuned take", "Original take", "Input (bypass)" }, 0));
    return layout;
}

hum::AnalyzerSettings HumTuneProcessor::analyzerSettings() const
{
    hum::AnalyzerSettings s;
    s.key = (int) apvts.getRawParameterValue (ParamIDs::key)->load();
    s.scale = (int) apvts.getRawParameterValue (ParamIDs::scale)->load();
    s.snapToScale = apvts.getRawParameterValue (ParamIDs::snapMidi)->load() > 0.5f;
    return s;
}

hum::TunerSettings HumTuneProcessor::tunerSettings() const
{
    hum::TunerSettings s;
    s.retuneMs = apvts.getRawParameterValue (ParamIDs::retune)->load();
    s.amount = apvts.getRawParameterValue (ParamIDs::amount)->load() / 100.0f;
    return s;
}

void HumTuneProcessor::parameterChanged (const juce::String&, float)
{
    settingsDirty = true; // may be the audio thread: the analysis thread polls this flag
}

bool HumTuneProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo())
        return false;
    return layouts.getMainInputChannelSet() == out;
}

void HumTuneProcessor::prepareToPlay (double sampleRate, int)
{
    if (std::abs (sampleRate - currentSampleRate) > 0.5)
    {
        currentSampleRate = sampleRate;
        if (! captureArmed)
        {
            captureStorage.reset();
            captureData = nullptr;
            captureCapacity = 0;
        }
    }
    setLatencySamples (0);
}

void HumTuneProcessor::ensureCaptureBuffer()
{
    const auto needed = (int64_t) (maxCaptureSeconds * currentSampleRate);
    if (captureCapacity.load() == needed && captureData.load() != nullptr)
        return;
    auto fresh = std::make_unique<float[]> ((size_t) needed);
    captureCapacity = 0;
    captureData = fresh.get();
    captureCapacity = needed;
    // The old buffer is only replaced while not capturing; freeing it here is safe.
    captureStorage = std::move (fresh);
}

void HumTuneProcessor::setCaptureArmed (bool shouldCapture)
{
    if (shouldCapture == captureArmed.load())
        return;

    if (shouldCapture)
    {
        ensureCaptureBuffer();
        captureLength = 0;
        captureStartPpq = -1.0;
        captureArmed = true;
    }
    else
    {
        captureArmed = false;
        finishCapture();
    }
}

double HumTuneProcessor::getCapturedSeconds() const noexcept
{
    return (double) captureLength.load() / currentSampleRate;
}

void HumTuneProcessor::finishCapture()
{
    const int64_t len = captureLength.load();
    if (len < (int64_t) (0.2 * currentSampleRate) || captureData.load() == nullptr)
        return;

    auto job = std::make_unique<Job>();
    job->samples.assign (captureData.load(), captureData.load() + len);
    job->startSample = captureStartSample.load();
    job->bpm = captureBpm.load();
    job->beatsPerBar = captureBeatsPerBar.load();
    const double ppq = captureStartPpq.load();
    job->startPpqInBar = ppq >= 0.0 ? std::fmod (ppq, job->beatsPerBar) : 0.0;
    job->sampleRate = currentSampleRate;
    job->name = "Captured take";
    submit (std::move (job));
}

void HumTuneProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    midi.clear();
    const int numSamples = buffer.getNumSamples();
    const int numCh = getTotalNumOutputChannels();
    for (int ch = getTotalNumInputChannels(); ch < numCh; ++ch)
        buffer.clear (ch, 0, numSamples);

    bool playing = false, hasTime = false;
    int64_t pos = 0;
    double ppq = -1.0, bpm = 120.0, beatsPerBar = 4.0;
    if (auto* ph = getPlayHead())
    {
        if (auto info = ph->getPosition())
        {
            playing = info->getIsPlaying();
            if (auto t = info->getTimeInSamples())
            {
                pos = *t;
                hasTime = true;
            }
            if (auto p = info->getPpqPosition())
                ppq = *p;
            if (auto b = info->getBpm())
                bpm = *b;
            if (auto sig = info->getTimeSignature())
                beatsPerBar = 4.0 * sig->numerator / std::max (1, sig->denominator);
        }
    }
    if (! hasTime) // e.g. the standalone app: run a free clock while "playing"
    {
        playing = true;
        pos = hostPosition.load() + (hostPlaying.load() ? numSamples : 0);
    }
    hostPlaying = playing;
    hostPosition = pos;
    hostBpm = bpm;

    // ---- Capture: record the input against the song position, pass it through.
    if (captureArmed.load())
    {
        float* data = captureData.load();
        const int64_t cap = captureCapacity.load();
        int64_t len = captureLength.load();
        if (playing && data != nullptr)
        {
            if (len == 0)
            {
                captureStartSample = pos;
                captureStartPpq = ppq;
                captureBpm = bpm;
                captureBeatsPerBar = beatsPerBar;
            }
            // Only extend the take while the song runs on contiguously from it, so a
            // loop or relocate doesn't splice unrelated audio into it.
            if (pos == captureStartSample.load() + len)
            {
                const int n = (int) std::min<int64_t> (numSamples, cap - len);
                const int inCh = std::max (1, getTotalNumInputChannels());
                for (int i = 0; i < n; ++i)
                {
                    float s = 0.0f;
                    for (int ch = 0; ch < getTotalNumInputChannels(); ++ch)
                        s += buffer.getSample (ch, i);
                    data[len + i] = s / (float) inCh;
                }
                captureLength = len + n;
            }
        }
        return;
    }

    // ---- Playback of the processed take, in sync with the song.
    const int mode = (int) apvts.getRawParameterValue (ParamIDs::playback)->load();
    if (mode == 2 || ! playing)
        return; // bypass: input passes through

    const juce::SpinLock::ScopedTryLockType lock (playLock);
    if (! lock.isLocked())
    {
        buffer.clear();
        return;
    }
    if (playTake == nullptr)
        return;

    const auto& src = mode == 0 ? playTake->tuned : playTake->original;
    const auto len = (int64_t) src.size();
    const int64_t offset = pos - playTake->startSample;
    for (int i = 0; i < numSamples; ++i)
    {
        const int64_t idx = offset + i;
        const float v = (idx >= 0 && idx < len) ? src[(size_t) idx] : 0.0f;
        for (int ch = 0; ch < numCh; ++ch)
            buffer.setSample (ch, i, v);
    }
}

// ---- Background analysis ---------------------------------------------------------

void HumTuneProcessor::submit (std::unique_ptr<Job> job)
{
    cancelJob = true; // a newer take replaces whatever is running
    {
        const juce::ScopedLock sl (jobLock);
        pendingJob = std::move (job);
    }
    busy = true;
    jobReady.signal();
    sendChangeMessage();
}

void HumTuneProcessor::publish (std::shared_ptr<const TakeResult> t)
{
    {
        const juce::ScopedLock sl (takeLock);
        take = t;
    }
    std::shared_ptr<const TakeResult> old;
    {
        const juce::SpinLock::ScopedLockType sl (playLock);
        old = std::exchange (playTake, t);
    }
    // `old` is released here, outside the audio thread's lock.
}

std::shared_ptr<const TakeResult> HumTuneProcessor::getTake() const
{
    const juce::ScopedLock sl (takeLock);
    return take;
}

void HumTuneProcessor::run()
{
    while (! threadShouldExit())
    {
        jobReady.wait (150);
        if (threadShouldExit())
            break;

        std::unique_ptr<Job> job;
        {
            const juce::ScopedLock sl (jobLock);
            job = std::move (pendingJob);
        }

        auto current = getTake();
        if (job == nullptr && settingsDirty.exchange (false) && current != nullptr)
        {
            job = std::make_unique<Job>();
            job->reanalyse = false;
        }
        if (job == nullptr)
            continue;

        busy = true;
        cancelJob = false;
        sendChangeMessage();
        settingsDirty = false;

        const auto as = analyzerSettings();
        const auto ts = tunerSettings();
        auto result = std::make_shared<TakeResult>();

        if (job->reanalyse)
        {
            result->original = std::move (job->samples);
            result->sampleRate = job->sampleRate;
            result->startSample = job->startSample;
            result->bpm = job->bpm;
            result->startPpqInBar = job->startPpqInBar;
            result->beatsPerBar = job->beatsPerBar;
            result->sourceName = job->name;
            result->analysis = hum::analyseHum (result->original.data(), (int64_t) result->original.size(),
                                                result->sampleRate, as, &cancelJob);
        }
        else
        {
            *result = *current;
            hum::assignNotes (result->analysis.notes, hum::Scale (as.key, as.scale), as.snapToScale);
        }

        if (! cancelJob.load())
            result->tuned = hum::renderTuned (result->original.data(), (int64_t) result->original.size(),
                                              result->analysis, ts, &cancelJob);

        if (! cancelJob.load())
            publish (result);

        bool more;
        {
            const juce::ScopedLock sl (jobLock);
            more = pendingJob != nullptr;
        }
        busy = more;
        sendChangeMessage();
    }
}

bool HumTuneProcessor::loadAudioFile (const juce::File& file, juce::String& error)
{
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (reader == nullptr)
    {
        error = "Can't read " + file.getFileName() + ". Try WAV, AIFF, FLAC, OGG or MP3.";
        return false;
    }
    if ((double) reader->lengthInSamples / reader->sampleRate > maxCaptureSeconds)
    {
        error = "That file is longer than " + juce::String ((int) (maxCaptureSeconds / 60)) + " minutes.";
        return false;
    }

    const int len = (int) reader->lengthInSamples;
    juce::AudioBuffer<float> in ((int) reader->numChannels, len);
    reader->read (&in, 0, len, 0, true, true);

    std::vector<float> mono ((size_t) len, 0.0f);
    for (int ch = 0; ch < in.getNumChannels(); ++ch)
        juce::FloatVectorOperations::addWithMultiply (mono.data(), in.getReadPointer (ch), 1.0f / (float) in.getNumChannels(), len);

    auto job = std::make_unique<Job>();
    if (std::abs (reader->sampleRate - currentSampleRate) > 0.5)
    {
        const double ratio = reader->sampleRate / currentSampleRate;
        const int outLen = (int) ((double) len / ratio);
        job->samples.assign ((size_t) outLen, 0.0f);
        juce::LagrangeInterpolator interp;
        interp.process (ratio, mono.data(), job->samples.data(), outLen, len, 0);
    }
    else
        job->samples = std::move (mono);

    job->sampleRate = currentSampleRate;
    job->startSample = 0; // plays from the start of the song
    job->bpm = hostBpm.load();
    job->name = file.getFileNameWithoutExtension();
    submit (std::move (job));
    return true;
}

void HumTuneProcessor::clearTake()
{
    cancelJob = true;
    {
        const juce::ScopedLock sl (jobLock);
        pendingJob.reset();
    }
    publish (nullptr);
    sendChangeMessage();
}

double HumTuneProcessor::getPlayheadSeconds() const noexcept
{
    auto t = getTake();
    if (t == nullptr || ! hostPlaying.load() || captureArmed.load())
        return -1.0;
    const double s = (double) (hostPosition.load() - t->startSample) / t->sampleRate;
    return (s >= 0.0 && s <= t->analysis.duration) ? s : -1.0;
}

// ---- Export ------------------------------------------------------------------------

juce::MidiFile HumTuneProcessor::buildMidiFile() const
{
    constexpr int ticksPerQuarter = 960;
    juce::MidiFile file;
    file.setTicksPerQuarterNote (ticksPerQuarter);

    juce::MidiMessageSequence seq;
    auto t = getTake();
    const double bpm = t != nullptr && t->bpm > 0.0 ? t->bpm : 120.0;
    seq.addEvent (juce::MidiMessage::textMetaEvent (3, "HumTune"), 0.0);
    seq.addEvent (juce::MidiMessage::tempoMetaEvent ((int) std::lround (60000000.0 / bpm)), 0.0);
    const int num = t != nullptr ? (int) std::lround (t->beatsPerBar) : 4;
    seq.addEvent (juce::MidiMessage::timeSignatureMetaEvent (juce::jlimit (1, 32, num), 4), 0.0);

    if (t != nullptr)
    {
        const int q = (int) apvts.getRawParameterValue (ParamIDs::quantize)->load();
        const double grid = quantizeBeats[juce::jlimit (0, 4, q)];
        const int octave = (int) apvts.getRawParameterValue (ParamIDs::midiOctave)->load();
        const double beatsPerSecond = bpm / 60.0;

        for (const auto& n : t->analysis.notes)
        {
            double a = t->startPpqInBar + n.start * beatsPerSecond;
            double b = t->startPpqInBar + n.end * beatsPerSecond;
            if (grid > 0.0)
            {
                a = std::round (a / grid) * grid;
                b = std::max (a + grid, std::round (b / grid) * grid);
            }
            const int note = juce::jlimit (0, 127, n.note + 12 * octave);
            seq.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) n.velocity), a * ticksPerQuarter);
            seq.addEvent (juce::MidiMessage::noteOff (1, note), std::max (a + 1.0 / ticksPerQuarter, b - 1.0 / ticksPerQuarter) * ticksPerQuarter);
        }
    }
    seq.sort();
    seq.updateMatchedPairs();
    file.addTrack (seq);
    return file;
}

static juce::File exportFolder()
{
    auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("HumTune");
    dir.createDirectory();
    return dir;
}

static juce::String exportBaseName (const std::shared_ptr<const TakeResult>& t)
{
    const auto name = t != nullptr && t->sourceName.isNotEmpty() ? t->sourceName : juce::String ("Hum");
    return juce::File::createLegalFileName ("HumTune - " + name);
}

bool HumTuneProcessor::saveMidi (const juce::File& f) const
{
    f.deleteFile();
    juce::FileOutputStream out (f);
    return out.openedOk() && buildMidiFile().writeTo (out);
}

juce::File HumTuneProcessor::writeMidiToTempFile() const
{
    auto f = exportFolder().getChildFile (exportBaseName (getTake()) + ".mid");
    return saveMidi (f) ? f : juce::File();
}

bool HumTuneProcessor::saveTunedAudio (const juce::File& f) const
{
    auto t = getTake();
    if (t == nullptr || t->tuned.empty())
        return false;
    f.deleteFile();
    auto stream = std::make_unique<juce::FileOutputStream> (f);
    if (! stream->openedOk())
        return false;
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> writer (wav.createWriterFor (stream.get(), t->sampleRate, 1, 24, {}, 0));
    if (writer == nullptr)
        return false;
    stream.release(); // the writer owns it now
    const float* chans[] { t->tuned.data() };
    return writer->writeFromFloatArrays (chans, 1, (int) t->tuned.size());
}

juce::File HumTuneProcessor::writeTunedAudioToTempFile() const
{
    auto f = exportFolder().getChildFile (exportBaseName (getTake()) + " (tuned).wav");
    return saveTunedAudio (f) ? f : juce::File();
}

// ---- State ---------------------------------------------------------------------------
// The take's original audio is stored (16-bit, gzipped) so a saved FL project
// reopens with its take; the analysis and tuning are recomputed on load.

void HumTuneProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    state.removeChild (state.getChildWithName ("Take"), nullptr);

    if (auto t = getTake(); t != nullptr && ! t->original.empty())
    {
        juce::MemoryOutputStream raw;
        {
            juce::GZIPCompressorOutputStream gz (raw, 6);
            for (float v : t->original)
                gz.writeShort ((short) juce::jlimit (-32767, 32767, (int) std::lround (v * 32767.0f)));
        }
        juce::ValueTree tv ("Take");
        tv.setProperty ("sampleRate", t->sampleRate, nullptr);
        tv.setProperty ("startSample", (juce::int64) t->startSample, nullptr);
        tv.setProperty ("bpm", t->bpm, nullptr);
        tv.setProperty ("startPpqInBar", t->startPpqInBar, nullptr);
        tv.setProperty ("beatsPerBar", t->beatsPerBar, nullptr);
        tv.setProperty ("name", t->sourceName, nullptr);
        tv.setProperty ("numSamples", (juce::int64) t->original.size(), nullptr);
        tv.setProperty ("audio", raw.getMemoryBlock(), nullptr);
        state.appendChild (tv, nullptr);
    }

    juce::MemoryOutputStream out (destData, false);
    state.writeToStream (out);
}

void HumTuneProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    auto state = juce::ValueTree::readFromData (data, (size_t) sizeInBytes);
    if (! state.isValid() || ! state.hasType (apvts.state.getType()))
        return;

    auto tv = state.getChildWithName ("Take");
    state.removeChild (tv, nullptr);
    apvts.replaceState (state);

    if (tv.isValid())
    {
        const auto* mb = tv.getProperty ("audio").getBinaryData();
        const auto numSamples = (int64_t) (juce::int64) tv.getProperty ("numSamples");
        if (mb == nullptr || numSamples <= 0)
            return;

        juce::MemoryInputStream raw (*mb, false);
        juce::GZIPDecompressorInputStream gz (raw);
        auto job = std::make_unique<Job>();
        job->samples.resize ((size_t) numSamples);
        for (auto& v : job->samples)
            v = (float) gz.readShort() / 32767.0f;
        job->sampleRate = tv.getProperty ("sampleRate", 44100.0);
        job->startSample = (int64_t) (juce::int64) tv.getProperty ("startSample");
        job->bpm = tv.getProperty ("bpm", 120.0);
        job->startPpqInBar = tv.getProperty ("startPpqInBar", 0.0);
        job->beatsPerBar = tv.getProperty ("beatsPerBar", 4.0);
        job->name = tv.getProperty ("name").toString();
        submit (std::move (job));
    }
}

juce::AudioProcessorEditor* HumTuneProcessor::createEditor()
{
    return new HumTuneEditor (*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new HumTuneProcessor();
}
