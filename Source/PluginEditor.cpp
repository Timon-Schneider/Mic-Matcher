#include "PluginEditor.h"

namespace
{
    namespace Colours
    {
        const juce::Colour background  { 0xff16181d };
        const juce::Colour panel       { 0xff1f2229 };
        const juce::Colour panelBorder { 0xff2e323b };
        const juce::Colour text        { 0xffe4e6eb };
        const juce::Colour dimText     { 0xff8b919c };
        const juce::Colour source      { 0xff6fa8dc };
        const juce::Colour target      { 0xff7fd1ae };
        const juce::Colour curve       { 0xfff2a541 };
        const juce::Colour grid        { 0xff2a2e36 };
    }

    juce::String formatHz (double hz)
    {
        return hz >= 1000.0 ? juce::String (hz / 1000.0, hz >= 10000.0 ? 1 : 2) + " kHz" : juce::String (juce::roundToInt (hz)) + " Hz";
    }

    bool isAudioFile (const juce::String& path)
    {
        return juce::File (path).hasFileExtension ("wav;wave;aif;aiff;flac;ogg;mp3");
    }
}

//==============================================================================
FileSlotComponent::FileSlotComponent (const juce::String& t, const juce::String& h, juce::Colour a)
    : title (t), hint (h), accent (a)
{
    titleLabel.setText (title, juce::dontSendNotification);
    titleLabel.setFont (juce::FontOptions (15.0f, juce::Font::bold));
    titleLabel.setColour (juce::Label::textColourId, accent);
    addAndMakeVisible (titleLabel);

    infoLabel.setText (hint, juce::dontSendNotification);
    infoLabel.setFont (juce::FontOptions (13.0f));
    infoLabel.setColour (juce::Label::textColourId, Colours::dimText);
    infoLabel.setJustificationType (juce::Justification::topLeft);
    infoLabel.setMinimumHorizontalScale (1.0f);
    addAndMakeVisible (infoLabel);

    loadButton.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser> ("Choose a recording", juce::File(), "*.wav;*.wave;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [this] (const juce::FileChooser& fc)
                              {
                                  const auto f = fc.getResult();
                                  if (f.existsAsFile() && onFile)
                                      onFile (f);
                              });
    };
    addAndMakeVisible (loadButton);

    clearButton.onClick = [this] { if (onClear) onClear(); };
    addAndMakeVisible (clearButton);

    progressBar.setPercentageDisplay (false);
    progressBar.setColour (juce::ProgressBar::foregroundColourId, accent);
    addChildComponent (progressBar);
}

void FileSlotComponent::setState (const MicMatcherAudioProcessor::SlotState& s)
{
    hasFile = s.stats != nullptr;
    progress = s.progress;
    progressBar.setVisible (s.busy);
    const auto text = (s.stats == nullptr && ! s.busy && ! s.status.startsWith ("Error")) ? hint : s.status;
    infoLabel.setText (text, juce::dontSendNotification);
    infoLabel.setColour (juce::Label::textColourId,
                         s.status.startsWith ("Error") ? juce::Colour (0xffe57373)
                                                       : (hasFile ? Colours::text : Colours::dimText));
    clearButton.setEnabled (hasFile || s.busy);
    repaint();
}

void FileSlotComponent::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (1.0f);
    g.setColour (Colours::panel);
    g.fillRoundedRectangle (r, 8.0f);
    g.setColour (dragOver ? accent : (hasFile ? accent.withAlpha (0.5f) : Colours::panelBorder));
    g.drawRoundedRectangle (r, 8.0f, dragOver ? 2.5f : 1.2f);
}

void FileSlotComponent::resized()
{
    auto r = getLocalBounds().reduced (12, 8);
    auto top = r.removeFromTop (24);
    clearButton.setBounds (top.removeFromRight (60).reduced (0, 1));
    top.removeFromRight (6);
    loadButton.setBounds (top.removeFromRight (80).reduced (0, 1));
    titleLabel.setBounds (top);
    progressBar.setBounds (r.removeFromBottom (6));
    infoLabel.setBounds (r);
}

bool FileSlotComponent::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (auto& f : files)
        if (isAudioFile (f))
            return true;
    return false;
}

void FileSlotComponent::filesDropped (const juce::StringArray& files, int, int)
{
    dragOver = false;
    repaint();
    for (auto& f : files)
        if (isAudioFile (f))
        {
            if (onFile)
                onFile (juce::File (f));
            break;
        }
}

//==============================================================================
void CurveDisplay::setData (const mm::Curve& c, double a)
{
    curve = c;
    amount = a;
    double m = 6.0;
    if (curve.valid)
        for (size_t i = 0; i < curve.db.size(); ++i)
            if (mm::grid()[i] >= 20.0 && mm::grid()[i] <= 20000.0)
                m = std::max (m, std::abs ((double) curve.db[i] * amount));
    dbRange = std::ceil ((m + 2.0) / 6.0) * 6.0;
    repaint();
}

float CurveDisplay::xForHz (double hz) const
{
    return plot.getX() + plot.getWidth() * (float) (std::log (hz / 20.0) / std::log (20000.0 / 20.0));
}

double CurveDisplay::hzForX (float x) const
{
    return 20.0 * std::pow (1000.0, (double) ((x - plot.getX()) / plot.getWidth()));
}

float CurveDisplay::yForDb (double db) const
{
    return plot.getCentreY() - plot.getHeight() * 0.5f * (float) (db / dbRange);
}

void CurveDisplay::paint (juce::Graphics& g)
{
    auto bounds = getLocalBounds().toFloat();
    g.setColour (Colours::panel);
    g.fillRoundedRectangle (bounds, 8.0f);
    plot = bounds.reduced (44.0f, 16.0f).withTrimmedBottom (14.0f);

    g.setFont (juce::FontOptions (11.0f));
    for (double f : { 20.0, 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0, 20000.0 })
    {
        const float x = xForHz (f);
        g.setColour (Colours::grid);
        g.drawVerticalLine ((int) x, plot.getY(), plot.getBottom());
        g.setColour (Colours::dimText);
        const auto label = f >= 1000.0 ? juce::String ((int) (f / 1000.0)) + "k" : juce::String ((int) f);
        g.drawText (label, juce::Rectangle<float> (x - 20.0f, plot.getBottom() + 2.0f, 40.0f, 14.0f), juce::Justification::centred);
    }
    const double step = dbRange > 18.0 ? 6.0 : 3.0;
    for (double d = -dbRange; d <= dbRange + 0.01; d += step)
    {
        const float y = yForDb (d);
        g.setColour (std::abs (d) < 0.01 ? Colours::dimText.withAlpha (0.6f) : Colours::grid);
        g.drawHorizontalLine ((int) y, plot.getX(), plot.getRight());
        g.setColour (Colours::dimText);
        g.drawText ((d > 0 ? "+" : "") + juce::String ((int) d), juce::Rectangle<float> (plot.getX() - 40.0f, y - 7.0f, 34.0f, 14.0f),
                    juce::Justification::centredRight);
    }

    if (! curve.valid)
    {
        g.setColour (Colours::dimText);
        g.setFont (juce::FontOptions (15.0f));
        g.drawText ("Load a recording of each microphone (same performance, ideally recorded at the same time).",
                    plot, juce::Justification::centred);
        return;
    }

    const auto& fg = mm::grid();
    const auto inRange = [&] (size_t i) { return fg[i] >= 20.0 && fg[i] <= 20000.0; };

    // voice spectra, normalised to a common reference level (shape comparison only)
    {
        double ref = 0;
        int cnt = 0;
        for (size_t i = 0; i < fg.size(); ++i)
            if (fg[i] >= 200.0 && fg[i] <= 2000.0 && curve.tgtSpeechDb[i] > -190.0f)
            {
                ref += curve.tgtSpeechDb[i];
                ++cnt;
            }
        ref = cnt > 0 ? ref / cnt : 0.0;
        const double srcOffset = curve.levelDiffDb; // level-align the source to the target

        auto drawSpectrum = [&] (const std::vector<float>& s, double offset, juce::Colour col)
        {
            juce::Path p;
            bool started = false;
            for (size_t i = 0; i < fg.size(); ++i)
            {
                if (! inRange (i) || s[i] < -190.0f)
                    continue;
                const float y = juce::jlimit (plot.getY(), plot.getBottom(),
                                              yForDb (dbRange * 0.45 + (s[i] - ref + offset) * dbRange * 1.4 / 70.0));
                if (! started)
                    p.startNewSubPath (xForHz (fg[i]), y);
                else
                    p.lineTo (xForHz (fg[i]), y);
                started = true;
            }
            g.setColour (col.withAlpha (0.45f));
            g.strokePath (p, juce::PathStrokeType (1.3f));
        };
        drawSpectrum (curve.srcSpeechDb, srcOffset, Colours::source);
        drawSpectrum (curve.tgtSpeechDb, 0.0, Colours::target);
    }

    // correction curve: solid where backed by signal, faint where extrapolated
    {
        juce::Path solid, faint, fill;
        bool sStarted = false, fStarted = false;
        bool prevReliable = false;
        float x0 = 0, xN = 0;
        bool fillStarted = false;
        for (size_t i = 0; i < fg.size(); ++i)
        {
            if (! inRange (i))
                continue;
            const float x = xForHz (fg[i]);
            const float y = juce::jlimit (plot.getY(), plot.getBottom(), yForDb (curve.db[i] * amount));
            const bool rel = curve.reliable[i] != 0;
            if (! fillStarted)
            {
                fill.startNewSubPath (x, yForDb (0));
                x0 = x;
                fillStarted = true;
            }
            fill.lineTo (x, y);
            xN = x;

            if (rel)
            {
                if (! sStarted || ! prevReliable)
                    solid.startNewSubPath (x, y);
                else
                    solid.lineTo (x, y);
                sStarted = true;
            }
            if (! fStarted)
                faint.startNewSubPath (x, y);
            else
                faint.lineTo (x, y);
            fStarted = true;
            prevReliable = rel;
        }
        fill.lineTo (xN, yForDb (0));
        fill.lineTo (x0, yForDb (0));
        fill.closeSubPath();
        g.setColour (Colours::curve.withAlpha (0.08f));
        g.fillPath (fill);
        g.setColour (Colours::curve.withAlpha (0.35f));
        g.strokePath (faint, juce::PathStrokeType (1.5f));
        g.setColour (Colours::curve);
        g.strokePath (solid, juce::PathStrokeType (2.4f));
    }

    // legend
    {
        auto lr = juce::Rectangle<float> (plot.getX() + 8.0f, plot.getY() + 4.0f, 520.0f, 16.0f);
        g.setFont (juce::FontOptions (12.0f));
        auto item = [&] (juce::Colour c, const juce::String& s)
        {
            g.setColour (c);
            g.fillRect (lr.removeFromLeft (14.0f).withSizeKeepingCentre (14.0f, 3.0f));
            lr.removeFromLeft (5.0f);
            g.setColour (Colours::text);
            const float w = (float) juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), s) + 16.0f;
            g.drawText (s, lr.removeFromLeft (w), juce::Justification::centredLeft);
        };
        item (Colours::curve, "Correction EQ");
        item (Colours::source, "Source voice spectrum");
        item (Colours::target, "Target voice spectrum");

        g.setColour (Colours::dimText);
        const auto lvl = "Target is " + juce::String (std::abs (curve.levelDiffDb), 1) + " dB "
                       + (curve.levelDiffDb >= 0 ? "louder" : "quieter");
        g.drawText (lvl, juce::Rectangle<float> (plot.getRight() - 260.0f, plot.getY() + 4.0f, 252.0f, 16.0f),
                    juce::Justification::centredRight);
    }

    // hover readout
    if (plot.contains (mouse))
    {
        const double hz = hzForX (mouse.x);
        const double db = mm::curveAt (curve, hz) * amount;
        const float x = mouse.x, y = yForDb (db);
        g.setColour (Colours::text.withAlpha (0.35f));
        g.drawVerticalLine ((int) x, plot.getY(), plot.getBottom());
        g.setColour (Colours::curve);
        g.fillEllipse (x - 3.5f, y - 3.5f, 7.0f, 7.0f);
        const auto txt = formatHz (hz) + "   " + (db >= 0 ? "+" : "") + juce::String (db, 1) + " dB";
        auto box = juce::Rectangle<float> (x + 8.0f, plot.getBottom() - 26.0f, 130.0f, 20.0f);
        if (box.getRight() > plot.getRight())
            box.setX (x - 138.0f);
        g.setColour (juce::Colours::black.withAlpha (0.7f));
        g.fillRoundedRectangle (box, 4.0f);
        g.setColour (Colours::text);
        g.drawText (txt, box, juce::Justification::centred);
    }
}

void CurveDisplay::mouseMove (const juce::MouseEvent& e)
{
    mouse = e.position;
    repaint();
}

void CurveDisplay::mouseExit (const juce::MouseEvent&)
{
    mouse = { -1.0f, -1.0f };
    repaint();
}

//==============================================================================
MicMatcherAudioProcessorEditor::MicMatcherAudioProcessorEditor (MicMatcherAudioProcessor& p)
    : AudioProcessorEditor (&p), processor (p),
      sourceSlot ("1  Source mic", "The microphone that should be changed.\nDrop a recording here or click Load.", Colours::source),
      targetSlot ("2  Target mic", "The microphone it should sound like.\nDrop a recording here or click Load.", Colours::target)
{
    lnf.setColourScheme (juce::LookAndFeel_V4::getMidnightColourScheme());
    lnf.setColour (juce::Slider::rotarySliderFillColourId, Colours::curve);
    lnf.setColour (juce::Slider::thumbColourId, Colours::curve);
    lnf.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    lnf.setColour (juce::ResizableWindow::backgroundColourId, Colours::background);
    lnf.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff2c313b));
    lnf.setColour (juce::ComboBox::backgroundColourId, juce::Colour (0xff2c313b));
    lnf.setColour (juce::ComboBox::outlineColourId, Colours::panelBorder);
    lnf.setColour (juce::ToggleButton::tickColourId, Colours::curve);
    setLookAndFeel (&lnf);

    sourceSlot.onFile  = [this] (const juce::File& f) { processor.loadFile (MicMatcherAudioProcessor::sourceSlot, f); };
    targetSlot.onFile  = [this] (const juce::File& f) { processor.loadFile (MicMatcherAudioProcessor::targetSlot, f); };
    sourceSlot.onClear = [this] { processor.clearSlot (MicMatcherAudioProcessor::sourceSlot); };
    targetSlot.onClear = [this] { processor.clearSlot (MicMatcherAudioProcessor::targetSlot); };
    addAndMakeVisible (sourceSlot);
    addAndMakeVisible (targetSlot);

    pairInfo.setFont (juce::FontOptions (13.0f));
    pairInfo.setColour (juce::Label::textColourId, Colours::dimText);
    addAndMakeVisible (pairInfo);
    addAndMakeVisible (display);

    setupKnob (amount, ParamIDs::amount, "Amount");
    setupKnob (maxBoost, ParamIDs::maxBoost, "Max boost");
    setupKnob (lowLimit, ParamIDs::lowLimit, "Low limit");
    setupKnob (highLimit, ParamIDs::highLimit, "High limit");
    setupKnob (outGain, ParamIDs::outGain, "Output");

    smoothing.addItemList (mm::smoothingNames(), 1);
    smoothingAttachment = std::make_unique<ComboAttachment> (processor.apvts, ParamIDs::smoothing, smoothing);
    addAndMakeVisible (smoothing);
    smoothingLabel.setText ("Resolution", juce::dontSendNotification);
    smoothingLabel.setJustificationType (juce::Justification::centred);
    smoothingLabel.setColour (juce::Label::textColourId, Colours::dimText);
    addAndMakeVisible (smoothingLabel);

    levelMatchAttachment = std::make_unique<ButtonAttachment> (processor.apvts, ParamIDs::levelMatch, levelMatch);
    bypassAttachment = std::make_unique<ButtonAttachment> (processor.apvts, ParamIDs::bypass, bypass);
    addAndMakeVisible (levelMatch);
    addAndMakeVisible (bypass);

    exportButton.onClick = [this] { exportIr(); };
    addAndMakeVisible (exportButton);

    setResizable (true, true);
    setResizeLimits (820, 560, 1800, 1200);
    setSize (980, 640);
    startTimerHz (30);

    // Standalone app: "Mic Matcher.exe <source.wav> <target.wav>" loads both recordings on start-up
    static bool commandLineHandled = false;
    if (! commandLineHandled && juce::JUCEApplicationBase::isStandaloneApp())
    {
        commandLineHandled = true;
        if (auto* app = juce::JUCEApplicationBase::getInstance())
        {
            juce::Array<juce::File> files;
            for (auto& a : app->getCommandLineParameterArray())
            {
                const auto f = juce::File::getCurrentWorkingDirectory().getChildFile (a.unquoted());
                if (f.existsAsFile() && isAudioFile (f.getFullPathName()))
                    files.add (f);
            }
            if (files.size() >= 1)
                processor.loadFile (MicMatcherAudioProcessor::sourceSlot, files[0]);
            if (files.size() >= 2)
                processor.loadFile (MicMatcherAudioProcessor::targetSlot, files[1]);
        }
    }
}

MicMatcherAudioProcessorEditor::~MicMatcherAudioProcessorEditor()
{
    setLookAndFeel (nullptr);
}

void MicMatcherAudioProcessorEditor::setupKnob (Knob& k, const juce::String& paramId, const juce::String& name)
{
    k.slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 80, 18);
    k.attachment = std::make_unique<SliderAttachment> (processor.apvts, paramId, k.slider);
    addAndMakeVisible (k.slider);
    k.label.setText (name, juce::dontSendNotification);
    k.label.setJustificationType (juce::Justification::centred);
    k.label.setColour (juce::Label::textColourId, Colours::dimText);
    addAndMakeVisible (k.label);
}

void MicMatcherAudioProcessorEditor::paint (juce::Graphics& g)
{
    g.fillAll (Colours::background);
    auto header = getLocalBounds().removeFromTop (44).reduced (16, 0);
    g.setColour (Colours::text);
    g.setFont (juce::FontOptions (21.0f, juce::Font::bold));
    g.drawText ("MIC MATCHER", header, juce::Justification::centredLeft);
    g.setColour (Colours::dimText);
    g.setFont (juce::FontOptions (13.0f));
    g.drawText ("zero-latency minimum-phase match EQ", header, juce::Justification::centredRight);
}

void MicMatcherAudioProcessorEditor::resized()
{
    auto r = getLocalBounds().reduced (14, 0);
    r.removeFromTop (44);

    auto slotsRow = r.removeFromTop (118);
    sourceSlot.setBounds (slotsRow.removeFromLeft (slotsRow.getWidth() / 2 - 6));
    slotsRow.removeFromLeft (12);
    targetSlot.setBounds (slotsRow);

    pairInfo.setBounds (r.removeFromTop (28));

    auto controls = r.removeFromBottom (112).reduced (0, 6);
    r.removeFromBottom (4);
    display.setBounds (r);

    const int knobW = 92;
    auto place = [&] (Knob& k)
    {
        auto c = controls.removeFromLeft (knobW);
        k.label.setBounds (c.removeFromTop (18));
        k.slider.setBounds (c);
    };
    place (amount);
    place (maxBoost);
    place (lowLimit);
    place (highLimit);
    place (outGain);

    controls.removeFromLeft (14);
    auto col = controls.removeFromLeft (130);
    smoothingLabel.setBounds (col.removeFromTop (18));
    smoothing.setBounds (col.removeFromTop (28));
    col.removeFromTop (8);
    levelMatch.setBounds (col.removeFromTop (26));

    controls.removeFromLeft (14);
    auto col2 = controls.removeFromLeft (130);
    col2.removeFromTop (18);
    exportButton.setBounds (col2.removeFromTop (28));
    col2.removeFromTop (8);
    bypass.setBounds (col2.removeFromTop (26));
}

void MicMatcherAudioProcessorEditor::timerCallback()
{
    const int c = processor.getChangeCount();
    const double amt = processor.apvts.getRawParameterValue (ParamIDs::amount)->load() / 100.0;
    if (c == lastChange && amt == lastAmount)
        return;
    lastChange = c;
    lastAmount = amt;

    const auto snap = processor.getSnapshot();
    sourceSlot.setState (snap.slots[0]);
    targetSlot.setState (snap.slots[1]);
    pairInfo.setText (snap.pairInfo, juce::dontSendNotification);
    pairInfo.setColour (juce::Label::textColourId,
                        snap.pairInfo.startsWith ("Recorded simultaneously") ? Colours::target : juce::Colour (0xffe0b060));
    display.setData (snap.curve, snap.amount);
    exportButton.setEnabled (snap.curve.valid);
}

void MicMatcherAudioProcessorEditor::exportIr()
{
    exportChooser = std::make_unique<juce::FileChooser> ("Export impulse response (48 kHz)",
                                                         juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                                                             .getChildFile ("MicMatcher_IR_48k.wav"),
                                                         "*.wav");
    exportChooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                                [this] (const juce::FileChooser& fc)
                                {
                                    const auto f = fc.getResult();
                                    if (f == juce::File())
                                        return;
                                    const auto res = processor.exportImpulseResponse (f.withFileExtension ("wav"), 48000.0);
                                    if (res.failed())
                                        juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                                                          .withIconType (juce::MessageBoxIconType::WarningIcon)
                                                                          .withTitle ("Export failed")
                                                                          .withMessage (res.getErrorMessage())
                                                                          .withButton ("OK", 1),
                                                                      nullptr);
                                });
}
