#include "PluginEditor.h"

namespace
{
const juce::Colour bg (0xff15171c), panel (0xff1e2128), grid (0xff2a2e37), inScaleRow (0xff232833);
const juce::Colour accent (0xff5ad1c0), hummed (0xffd0d5df), noteFill (0xff3a7bd5), rec (0xffe5484d);

juce::String noteName (int n) { return hum::midiNoteName (n); }
} // namespace

// ==== TakeView =============================================================================

TakeView::TakeView (HumTuneProcessor& p) : proc (p) {}

void TakeView::setTake (std::shared_ptr<const TakeResult> t)
{
    take = std::move (t);
    correction = take != nullptr ? hum::computeCorrection (take->analysis, proc.tunerSettings()) : std::vector<float> {};
    repaint();
}

void TakeView::setPlayhead (double seconds)
{
    if (std::abs (seconds - playhead) > 1.0e-3)
    {
        playhead = seconds;
        repaint();
    }
}

void TakeView::setOverlayText (const juce::String& text)
{
    if (text != overlay)
    {
        overlay = text;
        repaint();
    }
}

bool TakeView::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (const auto& f : files)
        if (proc.getFormatManager().findFormatForFileExtension (juce::File (f).getFileExtension()) != nullptr)
            return true;
    return false;
}

void TakeView::filesDropped (const juce::StringArray& files, int, int)
{
    dragOver = false;
    repaint();
    if (! files.isEmpty() && onFileDropped)
        onFileDropped (juce::File (files[0]));
}

void TakeView::paint (juce::Graphics& g)
{
    auto area = getLocalBounds().toFloat();
    g.setColour (panel);
    g.fillRoundedRectangle (area, 6.0f);

    const auto as = proc.analyzerSettings();
    const hum::Scale scale (as.key, as.scale);

    // Pitch range: fit the take, at least two octaves.
    int lo = 55, hi = 79;
    if (take != nullptr && ! take->analysis.notes.empty())
    {
        lo = 127;
        hi = 0;
        for (const auto& n : take->analysis.notes)
        {
            lo = std::min ({ lo, n.note, (int) std::floor (n.pitch) });
            hi = std::max ({ hi, n.note, (int) std::ceil (n.pitch) });
        }
        const int centre = (lo + hi) / 2;
        lo = std::min (lo - 3, centre - 12);
        hi = std::max (hi + 3, centre + 12);
    }

    auto plot = area.reduced (8.0f);
    const float keyW = 34.0f;
    auto keys = plot.removeFromLeft (keyW);
    const float rowH = plot.getHeight() / (float) (hi - lo + 1);
    auto yFor = [&] (float midi) { return plot.getBottom() - (midi - (float) lo + 0.5f) * rowH; };

    for (int n = lo; n <= hi; ++n)
    {
        const float y = yFor ((float) n) - rowH * 0.5f;
        if (scale.contains (n))
        {
            g.setColour (inScaleRow);
            g.fillRect (plot.getX(), y, plot.getWidth(), rowH);
        }
        if (n % 12 == 0 || rowH > 9.0f)
        {
            g.setColour (scale.contains (n) ? juce::Colours::white.withAlpha (0.7f) : juce::Colours::white.withAlpha (0.3f));
            g.setFont (juce::FontOptions (std::min (11.0f, rowH * 0.9f)));
            g.drawText (noteName (n), keys.withY (y).withHeight (rowH), juce::Justification::centredLeft);
        }
        if (n % 12 == 0)
        {
            g.setColour (grid.brighter (0.2f));
            g.drawHorizontalLine ((int) (y + rowH), plot.getX(), plot.getRight());
        }
    }

    if (take == nullptr || take->analysis.duration <= 0.0)
    {
        g.setColour (dragOver ? accent : juce::Colours::white.withAlpha (0.55f));
        g.setFont (juce::FontOptions (15.0f));
        g.drawFittedText (overlay.isNotEmpty() ? overlay
                                               : juce::String ("Press Capture and play your song to record the hum,\n"
                                                               "or drop an audio file here."),
                          getLocalBounds().reduced (40), juce::Justification::centred, 4);
        return;
    }

    const auto& an = take->analysis;
    const double dur = an.duration;
    auto xFor = [&] (double t) { return plot.getX() + (float) (t / dur) * plot.getWidth(); };

    // Seconds grid
    g.setColour (grid);
    const double step = dur > 60 ? 10.0 : (dur > 20 ? 5.0 : 1.0);
    for (double t = step; t < dur; t += step)
        g.drawVerticalLine ((int) xFor (t), plot.getY(), plot.getBottom());

    // Notes
    for (const auto& n : an.notes)
    {
        juce::Rectangle<float> r (xFor (n.start), yFor ((float) n.note) - rowH * 0.5f,
                                  std::max (2.0f, xFor (n.end) - xFor (n.start)), rowH);
        g.setColour (noteFill.withAlpha (0.2f + 0.35f * (float) n.velocity / 127.0f));
        g.fillRoundedRectangle (r.reduced (0.0f, 1.0f), 3.0f);
        g.setColour (noteFill.brighter (0.3f));
        g.drawRoundedRectangle (r.reduced (0.5f, 1.5f), 3.0f, 1.0f);
        if (r.getWidth() > 26.0f && rowH > 10.0f)
        {
            g.setColour (juce::Colours::white);
            g.setFont (juce::FontOptions (std::min (11.0f, rowH * 0.8f)));
            g.drawText (noteName (n.note), r.reduced (3.0f, 0.0f), juce::Justification::centredLeft);
        }
    }

    // Pitch curves: hummed (grey) and tuned (accent).
    auto drawCurve = [&] (bool tuned, juce::Colour c, float thickness)
    {
        juce::Path p;
        bool open = false;
        for (size_t i = 0; i < an.track.size(); ++i)
        {
            const auto& pt = an.track[i];
            if (pt.midi <= 0.0f)
            {
                open = false;
                continue;
            }
            const float m = pt.midi + (tuned && i < correction.size() ? correction[i] : 0.0f);
            const float x = xFor (pt.time), y = yFor (m);
            if (! open)
                p.startNewSubPath (x, y);
            else
                p.lineTo (x, y);
            open = true;
        }
        g.setColour (c);
        g.strokePath (p, juce::PathStrokeType (thickness, juce::PathStrokeType::curved));
    };
    g.saveState();
    g.reduceClipRegion (plot.toNearestInt());
    drawCurve (false, hummed.withAlpha (0.9f), 1.4f);
    drawCurve (true, accent, 1.8f);
    g.restoreState();

    if (playhead >= 0.0)
    {
        g.setColour (juce::Colours::white.withAlpha (0.8f));
        g.drawVerticalLine ((int) xFor (playhead), plot.getY(), plot.getBottom());
    }

    // Legend
    auto legend = plot.removeFromTop (16.0f).removeFromRight (230.0f);
    g.setFont (juce::FontOptions (11.0f));
    g.setColour (hummed);
    g.drawText ("hummed", legend.removeFromLeft (70.0f), juce::Justification::centredRight);
    g.setColour (accent);
    g.drawText ("tuned", legend.removeFromLeft (60.0f), juce::Justification::centredRight);
    g.setColour (noteFill.brighter (0.4f));
    g.drawText ("MIDI notes", legend, juce::Justification::centredRight);

    if (overlay.isNotEmpty())
    {
        g.setColour (juce::Colours::black.withAlpha (0.55f));
        g.fillRoundedRectangle (area, 6.0f);
        g.setColour (juce::Colours::white);
        g.setFont (juce::FontOptions (15.0f));
        g.drawFittedText (overlay, getLocalBounds().reduced (40), juce::Justification::centred, 3);
    }
}

// ==== FileDragSource =======================================================================

FileDragSource::FileDragSource (juce::String l, std::function<juce::File()> f) : label (std::move (l)), makeFile (std::move (f))
{
    setMouseCursor (juce::MouseCursor::DraggingHandCursor);
}

void FileDragSource::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (1.0f);
    g.setColour (enabledState ? accent.withAlpha (isMouseOver() ? 0.35f : 0.22f) : grid);
    g.fillRoundedRectangle (r, 5.0f);
    g.setColour (enabledState ? accent : juce::Colours::grey);
    const float dashes[] { 4.0f, 3.0f };
    juce::Path outline;
    outline.addRoundedRectangle (r, 5.0f);
    juce::Path dashed;
    juce::PathStrokeType (1.2f).createDashedStroke (dashed, outline, dashes, 2);
    g.fillPath (dashed);
    g.setColour (enabledState ? juce::Colours::white : juce::Colours::grey);
    g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
    g.drawText (juce::String::fromUTF8 ("\xe2\x87\xb2 ") + label, getLocalBounds(), juce::Justification::centred);
}

void FileDragSource::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging || ! enabledState || e.getDistanceFromDragStart() < 5)
        return;
    const auto f = makeFile();
    if (! f.existsAsFile())
        return;
    dragging = true;
    juce::DragAndDropContainer::performExternalDragDropOfFiles ({ f.getFullPathName() }, false, this,
                                                                [this] { dragging = false; });
}

// ==== Editor ===============================================================================

HumTuneEditor::HumTuneEditor (HumTuneProcessor& p)
    : AudioProcessorEditor (&p), proc (p),
      dragMidi ("Drag MIDI", [&p] { return p.writeMidiToTempFile(); }),
      dragAudio ("Drag tuned audio", [&p] { return p.writeTunedAudioToTempFile(); }),
      takeView (p)
{
    lnf.setColourScheme ({ bg, panel, panel, grid, juce::Colours::white, accent, juce::Colours::black, accent, juce::Colours::white });
    lnf.setColour (juce::ComboBox::backgroundColourId, panel.brighter (0.08f));
    lnf.setColour (juce::TextButton::buttonColourId, panel.brighter (0.12f));
    lnf.setColour (juce::Slider::thumbColourId, accent);
    lnf.setColour (juce::Slider::trackColourId, accent.withAlpha (0.6f));
    setLookAndFeel (&lnf);

    title.setText ("HumTune", juce::dontSendNotification);
    title.setFont (juce::FontOptions (22.0f, juce::Font::bold));
    title.setColour (juce::Label::textColourId, accent);
    addAndMakeVisible (title);
    status.setJustificationType (juce::Justification::centredRight);
    status.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.75f));
    addAndMakeVisible (status);

    auto setupLabel = [this] (juce::Label& l, const char* text)
    {
        l.setText (text, juce::dontSendNotification);
        l.setFont (juce::FontOptions (12.0f));
        l.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.6f));
        addAndMakeVisible (l);
    };
    setupLabel (keyLabel, "Key");
    setupLabel (scaleLabel, "Scale");
    setupLabel (retuneLabel, "Retune speed");
    setupLabel (amountLabel, "Correction");
    setupLabel (playbackLabel, "Playback");
    setupLabel (quantLabel, "Quantize");
    setupLabel (octaveLabel, "Octave");

    auto& params = proc.apvts;
    keyBox.addItemList (params.getParameter (ParamIDs::key)->getAllValueStrings(), 1);
    scaleBox.addItemList (params.getParameter (ParamIDs::scale)->getAllValueStrings(), 1);
    playbackBox.addItemList (params.getParameter (ParamIDs::playback)->getAllValueStrings(), 1);
    quantBox.addItemList (params.getParameter (ParamIDs::quantize)->getAllValueStrings(), 1);
    for (auto* b : { &keyBox, &scaleBox, &playbackBox, &quantBox })
        addAndMakeVisible (b);
    keyAtt = std::make_unique<ComboAttachment> (params, ParamIDs::key, keyBox);
    scaleAtt = std::make_unique<ComboAttachment> (params, ParamIDs::scale, scaleBox);
    playbackAtt = std::make_unique<ComboAttachment> (params, ParamIDs::playback, playbackBox);
    quantAtt = std::make_unique<ComboAttachment> (params, ParamIDs::quantize, quantBox);

    // Octave as a combo, kept in sync with the int parameter through a hidden slider.
    for (int o = -3; o <= 3; ++o)
        octaveBox.addItem ((o > 0 ? "+" : "") + juce::String (o), o + 4);
    octaveAtt = std::make_unique<SliderAttachment> (params, ParamIDs::midiOctave, octaveProxy);
    octaveBox.setSelectedId ((int) octaveProxy.getValue() + 4, juce::dontSendNotification);
    octaveBox.onChange = [this] { octaveProxy.setValue (octaveBox.getSelectedId() - 4, juce::sendNotificationSync); };
    octaveProxy.onValueChange = [this] { octaveBox.setSelectedId ((int) octaveProxy.getValue() + 4, juce::dontSendNotification); };
    octaveBox.setTooltip ("Shift the exported MIDI up or down, e.g. to move a low hum into a lead synth's range.");
    addAndMakeVisible (octaveBox);

    for (auto* s : { &retuneSlider, &amountSlider })
    {
        s->setSliderStyle (juce::Slider::LinearHorizontal);
        s->setTextBoxStyle (juce::Slider::TextBoxRight, false, 58, 20);
        addAndMakeVisible (s);
    }
    retuneAtt = std::make_unique<SliderAttachment> (params, ParamIDs::retune, retuneSlider);
    amountAtt = std::make_unique<SliderAttachment> (params, ParamIDs::amount, amountSlider);
    retuneSlider.setTooltip ("How fast each note is pulled onto pitch. 0 ms gives the hard, robotic effect; "
                             "50-150 ms keeps natural slides and vibrato.");
    amountSlider.setTooltip ("How much of the correction is applied.");
    playbackBox.setTooltip ("What the plugin plays while the song runs: the tuned take, the original take, or its live input.");
    quantBox.setTooltip ("Snap exported note starts and ends to this grid, using the tempo the take was captured at.");

    snapAtt = std::make_unique<ButtonAttachment> (params, ParamIDs::snapMidi, snapToggle);
    snapToggle.setTooltip ("Round each MIDI note to the chosen key and scale. Off rounds to the nearest semitone.");
    addAndMakeVisible (snapToggle);

    captureButton.setClickingTogglesState (true);
    captureButton.setColour (juce::TextButton::buttonOnColourId, rec);
    captureButton.setTooltip ("Arm, then play the song in FL Studio. The plugin records its input while the song plays. "
                              "Press again to stop and analyse.");
    captureButton.onClick = [this]
    {
        proc.setCaptureArmed (captureButton.getToggleState());
        lastError.clear();
        updateStatus();
    };
    loadButton.setTooltip ("Analyse an audio file instead of capturing. It plays from the start of the song.");
    loadButton.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser> ("Choose a hum recording", juce::File(),
                                                       proc.getFormatManager().getWildcardForAllFormats());
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [this] (const juce::FileChooser& fc)
                              {
                                  if (fc.getResult().existsAsFile())
                                      loadFile (fc.getResult());
                              });
    };
    clearButton.onClick = [this] { proc.clearTake(); };

    saveMidiButton.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser> ("Save MIDI", juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                                                                        .getChildFile ("HumTune.mid"), "*.mid");
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                              [this] (const juce::FileChooser& fc)
                              {
                                  const auto f = fc.getResult();
                                  if (f != juce::File() && ! proc.saveMidi (f.withFileExtension ("mid")))
                                      lastError = "Couldn't save " + f.getFileName();
                              });
    };
    saveWavButton.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser> ("Save tuned audio", juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                                                                               .getChildFile ("HumTune (tuned).wav"), "*.wav");
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                              [this] (const juce::FileChooser& fc)
                              {
                                  const auto f = fc.getResult();
                                  if (f != juce::File() && ! proc.saveTunedAudio (f.withFileExtension ("wav")))
                                      lastError = "Couldn't save " + f.getFileName();
                              });
    };
    dragMidi.setTooltip ("Drag into FL Studio's playlist or piano roll.");
    dragAudio.setTooltip ("Drag the tuned take into the playlist as an audio clip.");
    for (auto* c : std::initializer_list<juce::Component*> { &captureButton, &loadButton, &clearButton, &saveMidiButton,
                                                             &saveWavButton, &dragMidi, &dragAudio, &takeView })
        addAndMakeVisible (c);

    takeView.onFileDropped = [this] (const juce::File& f) { loadFile (f); };

    proc.addChangeListener (this);
    setResizable (true, true);
    setResizeLimits (760, 460, 2000, 1400);
    setSize (940, 560);
    refreshTake();
    startTimerHz (30);
}

HumTuneEditor::~HumTuneEditor()
{
    proc.removeChangeListener (this);
    setLookAndFeel (nullptr);
}

void HumTuneEditor::loadFile (const juce::File& f)
{
    if (proc.isCaptureArmed())
    {
        captureButton.setToggleState (false, juce::dontSendNotification);
        proc.setCaptureArmed (false);
    }
    juce::String err;
    lastError = proc.loadAudioFile (f, err) ? juce::String() : err;
    updateStatus();
}

void HumTuneEditor::changeListenerCallback (juce::ChangeBroadcaster*)
{
    refreshTake();
}

void HumTuneEditor::refreshTake()
{
    auto t = proc.getTake();
    shownTake = t;
    takeView.setTake (t);
    const bool has = t != nullptr && ! t->analysis.notes.empty();
    dragMidi.setEnabledState (has);
    dragAudio.setEnabledState (t != nullptr);
    saveMidiButton.setEnabled (has);
    saveWavButton.setEnabled (t != nullptr);
    updateStatus();
}

void HumTuneEditor::updateStatus()
{
    juce::String s, overlay;
    if (proc.isCaptureArmed())
    {
        const double secs = proc.getCapturedSeconds();
        s = secs > 0.0 ? "Recording " + juce::String (secs, 1) + " s" : "Armed: press Play in FL Studio";
        overlay = secs > 0.0 ? "Recording... " + juce::String (secs, 1) + " s\nPress Capture again to stop and analyse."
                             : "Capture armed.\nPress Play in FL Studio and hum (or play your hum clip).";
    }
    else if (proc.isBusy())
    {
        s = "Analysing...";
        overlay = "Analysing take...";
    }
    else if (shownTake != nullptr)
    {
        const auto& an = shownTake->analysis;
        s = shownTake->sourceName + ": " + juce::String (an.duration, 1) + " s, " + juce::String ((int) an.notes.size()) + " notes";
        if (an.notes.empty())
            s << " (no clear pitch found)";
    }
    if (lastError.isNotEmpty())
        s = lastError;
    status.setText (s, juce::dontSendNotification);
    takeView.setOverlayText (overlay);
}

void HumTuneEditor::timerCallback()
{
    // Keep the capture button in sync if the host restored state, etc.
    if (captureButton.getToggleState() != proc.isCaptureArmed())
        captureButton.setToggleState (proc.isCaptureArmed(), juce::dontSendNotification);
    takeView.setPlayhead (proc.getPlayheadSeconds());

    // The tuned curve depends on retune/amount: recompute when the take is republished.
    if (proc.getTake() != shownTake)
        refreshTake();
    else
        updateStatus();
}

void HumTuneEditor::paint (juce::Graphics& g)
{
    g.fillAll (bg);
}

void HumTuneEditor::resized()
{
    auto r = getLocalBounds().reduced (12);

    auto top = r.removeFromTop (30);
    title.setBounds (top.removeFromLeft (140));
    status.setBounds (top);
    r.removeFromTop (6);

    auto labelled = [] (juce::Rectangle<int>& row, int width, juce::Label& l, juce::Component& c)
    {
        auto cell = row.removeFromLeft (width);
        l.setBounds (cell.removeFromTop (16));
        c.setBounds (cell.removeFromTop (26));
        row.removeFromLeft (10);
    };

    auto controls = r.removeFromTop (44);
    labelled (controls, 70, keyLabel, keyBox);
    labelled (controls, 150, scaleLabel, scaleBox);
    labelled (controls, 220, retuneLabel, retuneSlider);
    labelled (controls, 200, amountLabel, amountSlider);
    labelled (controls, std::max (130, controls.getWidth()), playbackLabel, playbackBox);
    r.removeFromTop (8);

    auto bottom = r.removeFromBottom (78);
    r.removeFromBottom (8);
    takeView.setBounds (r);

    auto row1 = bottom.removeFromTop (34);
    captureButton.setBounds (row1.removeFromLeft (110));
    row1.removeFromLeft (8);
    loadButton.setBounds (row1.removeFromLeft (110));
    row1.removeFromLeft (8);
    clearButton.setBounds (row1.removeFromLeft (70));
    dragAudio.setBounds (row1.removeFromRight (170));
    row1.removeFromRight (8);
    saveWavButton.setBounds (row1.removeFromRight (96));

    bottom.removeFromTop (8);
    auto row2 = bottom.removeFromTop (34);
    quantLabel.setBounds (row2.removeFromLeft (56));
    quantBox.setBounds (row2.removeFromLeft (80).reduced (0, 4));
    row2.removeFromLeft (10);
    octaveLabel.setBounds (row2.removeFromLeft (46));
    octaveBox.setBounds (row2.removeFromLeft (64).reduced (0, 4));
    row2.removeFromLeft (10);
    snapToggle.setBounds (row2.removeFromLeft (150));
    dragMidi.setBounds (row2.removeFromRight (170));
    row2.removeFromRight (8);
    saveMidiButton.setBounds (row2.removeFromRight (96));
}
