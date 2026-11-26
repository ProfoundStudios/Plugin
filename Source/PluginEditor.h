#pragma once

#include "PluginProcessor.h"

#include <juce_gui_extra/juce_gui_extra.h>

// Shows the analysed take: hummed pitch, tuned pitch and transcribed notes.
class TakeView : public juce::Component, public juce::FileDragAndDropTarget
{
public:
    explicit TakeView (HumTuneProcessor& p);

    void setTake (std::shared_ptr<const TakeResult> t);
    void setPlayhead (double seconds);
    void setOverlayText (const juce::String& text);

    void paint (juce::Graphics&) override;

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void fileDragEnter (const juce::StringArray&, int, int) override { dragOver = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override { dragOver = false; repaint(); }
    void filesDropped (const juce::StringArray& files, int, int) override;

    std::function<void (const juce::File&)> onFileDropped;

private:
    HumTuneProcessor& proc;
    std::shared_ptr<const TakeResult> take;
    std::vector<float> correction;
    double playhead = -1.0;
    juce::String overlay;
    bool dragOver = false;
};

// A button-like area you drag out of the plugin to drop a file into FL Studio.
class FileDragSource : public juce::Component, public juce::SettableTooltipClient
{
public:
    FileDragSource (juce::String label, std::function<juce::File()> makeFile);
    void paint (juce::Graphics&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override { dragging = false; }
    void setEnabledState (bool e) { enabledState = e; repaint(); }

private:
    juce::String label;
    std::function<juce::File()> makeFile;
    bool dragging = false, enabledState = false;
};

class HumTuneEditor : public juce::AudioProcessorEditor,
                      public juce::DragAndDropContainer,
                      private juce::ChangeListener,
                      private juce::Timer
{
public:
    explicit HumTuneEditor (HumTuneProcessor&);
    ~HumTuneEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;
    void refreshTake();
    void updateStatus();
    void loadFile (const juce::File& f);

    HumTuneProcessor& proc;
    juce::LookAndFeel_V4 lnf;
    juce::TooltipWindow tooltips { this, 600 };

    using ComboAttachment = juce::AudioProcessorValueTreeState::ComboBoxAttachment;
    using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;
    using ButtonAttachment = juce::AudioProcessorValueTreeState::ButtonAttachment;

    juce::Label title, status;
    juce::Label keyLabel, scaleLabel, retuneLabel, amountLabel, playbackLabel, quantLabel, octaveLabel;
    juce::ComboBox keyBox, scaleBox, playbackBox, quantBox, octaveBox;
    juce::Slider retuneSlider, amountSlider;
    juce::ToggleButton snapToggle { "Snap MIDI to scale" };
    juce::TextButton captureButton { "Capture" }, loadButton { "Load audio..." }, clearButton { "Clear" };
    juce::TextButton saveMidiButton { "Save MIDI..." }, saveWavButton { "Save WAV..." };
    FileDragSource dragMidi, dragAudio;
    TakeView takeView;

    std::unique_ptr<ComboAttachment> keyAtt, scaleAtt, playbackAtt, quantAtt;
    std::unique_ptr<SliderAttachment> retuneAtt, amountAtt;
    std::unique_ptr<ButtonAttachment> snapAtt;
    juce::Slider octaveProxy; // hidden slider that owns the octave attachment
    std::unique_ptr<SliderAttachment> octaveAtt;

    std::unique_ptr<juce::FileChooser> chooser;
    std::shared_ptr<const TakeResult> shownTake;
    juce::String lastError;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HumTuneEditor)
};
