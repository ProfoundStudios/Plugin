// Loads the built HumTune.vst3 like a DAW would: scan, instantiate, parameters,
// editor, audio pass-through, and project save/reload through the VST3 wrapper.
// Usage: HumTuneHostTest HumTune.vst3   (needs a display, e.g. xvfb-run)
#include "host_common.h"

int main (int argc, char** argv)
{
    if (argc < 2)
    {
        std::printf ("usage: %s HumTune.vst3\n", argv[0]);
        return 2;
    }
    juce::ScopedJuceInitialiser_GUI gui;

    juce::AudioPluginFormatManager fm;
    fm.addDefaultFormats();
    juce::OwnedArray<juce::PluginDescription> types;
    juce::VST3PluginFormat vst3;
    vst3.findAllTypesForFile (types, juce::File (argv[1]).getFullPathName());
    check (types.size() == 1, "VST3 scanned: " + juce::String (types.size()) + " plugin(s)");
    if (types.isEmpty())
        return 1;
    std::printf ("  %s by %s, category %s\n", types[0]->name.toRawUTF8(), types[0]->manufacturerName.toRawUTF8(),
                 types[0]->category.toRawUTF8());

    juce::String err;
    auto plugin = fm.createPluginInstance (*types[0], sr, block, err);
    check (plugin != nullptr, "instantiated " + err);
    if (plugin == nullptr)
        return 1;

    FakePlayHead ph;
    plugin->setPlayHead (&ph);
    plugin->enableAllBuses();
    plugin->prepareToPlay (sr, block);
    check (plugin->getTotalNumInputChannels() == 2 && plugin->getTotalNumOutputChannels() == 2, "stereo in/out");
    check (plugin->getParameters().size() >= 8, "parameters exposed: " + juce::String (plugin->getParameters().size()));
    for (auto* prm : plugin->getParameters())
        std::printf ("    param: %s = %s\n", prm->getName (40).toRawUTF8(), prm->getCurrentValueAsText().toRawUTF8());

    {
        std::unique_ptr<juce::AudioProcessorEditor> editor (plugin->createEditorIfNeeded());
        check (editor != nullptr && editor->getWidth() > 300, "editor created (" + juce::String (editor != nullptr ? editor->getWidth() : 0) + " px wide)");
    }

    auto dry = run (*plugin, ph, 1.0, true);
    check (std::abs (dry[(size_t) (0.8 * sr)] - humSample ((int64_t) (0.8 * sr))) < 1e-6f, "passes input through with no take");

    // Project save/reload through the VST3 wrapper: change Key and Scale, save, load
    // into a fresh instance. (The full capture/tuning path is covered by the
    // workflow test, which runs the same compiled plugin code in-process.)
    auto* keyParam = plugin->getParameters()[0];
    auto* scaleParam = plugin->getParameters()[1];
    keyParam->setValueNotifyingHost (keyParam->getValueForText ("D"));
    scaleParam->setValueNotifyingHost (scaleParam->getValueForText ("Dorian"));
    run (*plugin, ph, 0.05, false); // VST3 delivers parameter changes to the processor in process()
    juce::MemoryBlock state;
    plugin->getStateInformation (state);
    check (state.getSize() > 100, "saved VST3 state (" + juce::String ((int) state.getSize()) + " bytes)");

    auto plugin2 = fm.createPluginInstance (*types[0], sr, block, err);
    plugin2->setStateInformation (state.getData(), (int) state.getSize());
    juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
    check (plugin2->getParameters()[0]->getCurrentValueAsText() == "D"
               && plugin2->getParameters()[1]->getCurrentValueAsText() == "Dorian",
           "reloaded instance has Key " + plugin2->getParameters()[0]->getCurrentValueAsText() + ", Scale "
               + plugin2->getParameters()[1]->getCurrentValueAsText());
    plugin2.reset();
    juce::ignoreUnused (argc, argv);

    ph.playing = false;
    auto stopped = run (*plugin, ph, 1.0, true);
    check (std::abs (stopped[(size_t) (0.8 * sr)] - humSample ((int64_t) (0.8 * sr))) < 1e-6f, "transport stopped: input passes through");

    plugin->releaseResources();
    plugin.reset();
    std::printf ("\n%s (%d failures)\n", failures == 0 ? "ALL PASSED" : "FAILED", failures);
    return failures == 0 ? 0 : 1;
}
