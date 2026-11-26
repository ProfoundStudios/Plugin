// Runs HumTune's processor and editor in-process: clicks Capture, plays a hum
// through, stops, waits for the analysis, checks tuned playback and the MIDI
// export, renders the editor to a PNG, and saves the state for the host test.
// Usage: HumTuneWorkflowTest out-state.bin [screenshot.png]   (needs a display)
#include "host_common.h"
#include "../Source/PluginProcessor.h"
#include "../Source/PluginEditor.h"

int main (int argc, char** argv)
{
    if (argc < 2)
        return 2;
    juce::ScopedJuceInitialiser_GUI gui;

    HumTuneProcessor proc;
    FakePlayHead ph;
    proc.setPlayHead (&ph);
    proc.prepareToPlay (sr, block);
    std::unique_ptr<juce::AudioProcessorEditor> editor (proc.createEditor());

    auto* capture = findButton (*editor, "Capture");
    check (capture != nullptr, "found Capture button");
    if (capture == nullptr)
        return 1;

    capture->triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
    check (proc.isCaptureArmed(), "Capture button arms capture");
    auto during = run (proc, ph, 3.6, true);
    check (std::abs (during[(size_t) (1.0 * sr)] - humSample ((int64_t) (1.0 * sr))) < 1e-6f, "input passes through while capturing");
    check (std::abs (proc.getCapturedSeconds() - 3.6) < 0.02, "captured " + juce::String (proc.getCapturedSeconds(), 2) + " s");
    capture->triggerClick();
    waitForAnalysis();
    check (! proc.isBusy(), "analysis finished");

    auto take = proc.getTake();
    check (take != nullptr && take->analysis.notes.size() == 3, "3 notes transcribed (" + juce::String (take ? (int) take->analysis.notes.size() : -1) + ")");
    if (take != nullptr)
        for (const auto& n : take->analysis.notes)
            std::printf ("    %s  %.3f-%.3f s  hummed %.2f  vel %d\n", hum::midiNoteName (n.note).c_str(), n.start, n.end, n.pitch, n.velocity);

    auto tuned = run (proc, ph, 3.6, false);
    checkTuned (tuned, "tuned playback");

    // MIDI export: 3 notes at 120 bpm starting at beat 1 (0.5 s), C4 E4 G4.
    auto midi = proc.buildMidiFile();
    const auto* track = midi.getTrack (0);
    std::vector<int> ons;
    double firstOnBeats = -1.0;
    for (const auto* e : *track)
        if (e->message.isNoteOn())
        {
            ons.push_back (e->message.getNoteNumber());
            if (firstOnBeats < 0.0)
                firstOnBeats = e->message.getTimeStamp() / 960.0;
        }
    check (ons == std::vector<int> ({ 60, 64, 67 }), "MIDI notes are C4 E4 G4");
    check (std::abs (firstOnBeats - 1.0) < 0.05, "first note at beat " + juce::String (firstOnBeats, 3) + " (want 1.0)");

    auto midiFile = proc.writeMidiToTempFile();
    check (midiFile.existsAsFile() && midiFile.getSize() > 40, "drag-out MIDI file: " + midiFile.getFullPathName());
    auto wavFile = proc.writeTunedAudioToTempFile();
    check (wavFile.existsAsFile() && wavFile.getSize() > 100000, "drag-out tuned WAV: " + wavFile.getFullPathName());

    // Changing the key re-snaps the notes and re-renders: in C minor, E4 becomes Eb4.
    proc.apvts.getParameter (ParamIDs::scale)->setValueNotifyingHost (proc.apvts.getParameter (ParamIDs::scale)->convertTo0to1 (1.0f));
    waitForAnalysis();
    take = proc.getTake();
    check (take != nullptr && take->analysis.notes.size() == 3 && take->analysis.notes[1].note == 63, "C minor re-snaps E4 to Eb4");
    proc.apvts.getParameter (ParamIDs::scale)->setValueNotifyingHost (0.0f);
    waitForAnalysis();

    if (argc > 2)
    {
        editor->setSize (940, 560);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        auto img = editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f);
        juce::File png (argv[2]);
        png.deleteFile();
        juce::FileOutputStream os (png);
        juce::PNGImageFormat().writeImageToStream (img, os);
    }

    juce::MemoryBlock state;
    proc.getStateInformation (state);
    check (state.getSize() > 10000, "state holds the take (" + juce::String ((int) state.getSize()) + " bytes)");
    juce::File (argv[1]).replaceWithData (state.getData(), state.getSize());

    editor.reset();
    std::printf ("\n%s (%d failures)\n", failures == 0 ? "ALL PASSED" : "FAILED", failures);
    return failures == 0 ? 0 : 1;
}
