#pragma once

#include "dsp/HumAnalyzer.h"
#include "dsp/OfflineTuner.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>
#include <memory>

namespace ParamIDs
{
inline constexpr const char* key = "key";
inline constexpr const char* scale = "scale";
inline constexpr const char* retune = "retune";
inline constexpr const char* amount = "amount";
inline constexpr const char* snapMidi = "snapMidi";
inline constexpr const char* quantize = "quantize";
inline constexpr const char* midiOctave = "midiOctave";
inline constexpr const char* playback = "playback";
} // namespace ParamIDs

// One analysed take. Immutable once published, shared between threads.
struct TakeResult
{
    hum::Analysis analysis;
    std::vector<float> original; // mono, at the host sample rate
    std::vector<float> tuned;    // same length
    double sampleRate = 44100.0;
    int64_t startSample = 0;     // host timeline position of original[0]
    double bpm = 120.0;
    double startPpqInBar = 0.0;  // where in its bar the take started, in quarter notes
    double beatsPerBar = 4.0;
    juce::String sourceName;
};

// Workflow (capture then process):
//   1. Arm Capture and play the song: the plugin records its input (the hum)
//      against the song position and passes it through untouched.
//   2. Stop: the take is analysed in the background (pitch track + notes) and a
//      tuned copy is rendered.
//   3. Play again: the plugin plays the tuned take in sync with the song in place
//      of its input. Drag the MIDI (or the tuned audio) out into FL Studio.
class HumTuneProcessor : public juce::AudioProcessor,
                         public juce::ChangeBroadcaster,
                         private juce::Thread,
                         private juce::AudioProcessorValueTreeState::Listener
{
public:
    HumTuneProcessor();
    ~HumTuneProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    using AudioProcessor::processBlock;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState apvts;

    // ---- Capture (message thread) -------------------------------------------
    static constexpr double maxCaptureSeconds = 600.0;
    void setCaptureArmed (bool shouldCapture); // disarming starts the analysis
    bool isCaptureArmed() const noexcept { return captureArmed.load(); }
    double getCapturedSeconds() const noexcept;
    bool isHostPlaying() const noexcept { return hostPlaying.load(); }

    bool loadAudioFile (const juce::File& file, juce::String& error);
    juce::AudioFormatManager& getFormatManager() noexcept { return formats; }
    void clearTake();
    bool isBusy() const noexcept { return busy.load(); }

    // Latest analysed take (null if none). Message thread.
    std::shared_ptr<const TakeResult> getTake() const;
    double getPlayheadSeconds() const noexcept; // position within the take, -1 if not playing it

    // ---- Export (message thread) --------------------------------------------
    juce::MidiFile buildMidiFile() const;
    juce::File writeMidiToTempFile() const;
    juce::File writeTunedAudioToTempFile() const;
    bool saveMidi (const juce::File& f) const;
    bool saveTunedAudio (const juce::File& f) const;

    hum::AnalyzerSettings analyzerSettings() const;
    hum::TunerSettings tunerSettings() const;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    void parameterChanged (const juce::String& id, float) override;
    void run() override;
    void ensureCaptureBuffer();
    void finishCapture();

    struct Job
    {
        bool reanalyse = true; // false: only re-snap notes and re-render the tuning
        std::vector<float> samples;
        double sampleRate = 44100.0;
        int64_t startSample = 0;
        double bpm = 120.0, startPpqInBar = 0.0, beatsPerBar = 4.0;
        juce::String name;
    };
    void submit (std::unique_ptr<Job> job);
    void publish (std::shared_ptr<const TakeResult> t);

    double currentSampleRate = 44100.0;

    // Capture (written by the audio thread past captureLength only)
    std::unique_ptr<float[]> captureStorage;
    std::atomic<float*> captureData { nullptr };
    std::atomic<int64_t> captureCapacity { 0 }, captureLength { 0 };
    std::atomic<bool> captureArmed { false };
    std::atomic<int64_t> captureStartSample { 0 };
    std::atomic<double> captureStartPpq { -1.0 }, captureBpm { 120.0 }, captureBeatsPerBar { 4.0 };
    std::atomic<bool> hostPlaying { false };
    std::atomic<int64_t> hostPosition { 0 };
    std::atomic<double> hostBpm { 120.0 };

    // Takes. `take` is for the message/background threads; the audio thread reads
    // `playTake` while holding playLock (tryLock, so it never blocks).
    mutable juce::CriticalSection takeLock;
    std::shared_ptr<const TakeResult> take;
    juce::SpinLock playLock;
    std::shared_ptr<const TakeResult> playTake;

    // Background job queue (latest job wins)
    juce::CriticalSection jobLock;
    std::unique_ptr<Job> pendingJob;
    juce::WaitableEvent jobReady;
    std::atomic<bool> busy { false }, cancelJob { false }, settingsDirty { false };

    juce::AudioFormatManager formats;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HumTuneProcessor)
};
