#include "PluginProcessor.h"
#include "PluginEditor.h"

//==============================================================================
MicMatcherAudioProcessor::MicMatcherAudioProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      juce::Thread ("MicMatcher worker"),
      apvts (*this, nullptr, "PARAMETERS", createLayout())
{
    amountParam     = apvts.getRawParameterValue (ParamIDs::amount);
    smoothingParam  = apvts.getRawParameterValue (ParamIDs::smoothing);
    maxBoostParam   = apvts.getRawParameterValue (ParamIDs::maxBoost);
    lowLimitParam   = apvts.getRawParameterValue (ParamIDs::lowLimit);
    highLimitParam  = apvts.getRawParameterValue (ParamIDs::highLimit);
    levelMatchParam = apvts.getRawParameterValue (ParamIDs::levelMatch);
    outGainParam    = apvts.getRawParameterValue (ParamIDs::outGain);
    bypassParam     = dynamic_cast<juce::AudioParameterBool*> (apvts.getParameter (ParamIDs::bypass));

    for (auto& s : slots)
        s.status = "No file loaded";

    startThread (juce::Thread::Priority::low);
}

MicMatcherAudioProcessor::~MicMatcherAudioProcessor()
{
    cancelAnalysis[0] = cancelAnalysis[1] = true;
    stopThread (10000);
}

juce::AudioProcessorValueTreeState::ParameterLayout MicMatcherAudioProcessor::createLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout l;

    auto hz = [] (float v, int) { return v >= 1000.0f ? String (v / 1000.0f, 1) + " kHz" : String (juce::roundToInt (v)) + " Hz"; };
    auto db = [] (float v, int) { return (v > 0.04f ? "+" : "") + String (v, 1) + " dB"; };
    auto pct = [] (float v, int) { return String (juce::roundToInt (v)) + " %"; };

    l.add (std::make_unique<AudioParameterFloat> (ParameterID { ParamIDs::amount, 1 }, "Amount",
                                                  NormalisableRange<float> (0.0f, 100.0f, 0.1f), 100.0f,
                                                  AudioParameterFloatAttributes().withStringFromValueFunction (pct)));
    l.add (std::make_unique<AudioParameterChoice> (ParameterID { ParamIDs::smoothing, 1 }, "Resolution",
                                                   mm::smoothingNames(), mm::kDefaultSmoothing));
    l.add (std::make_unique<AudioParameterFloat> (ParameterID { ParamIDs::maxBoost, 1 }, "Max Boost",
                                                  NormalisableRange<float> (0.0f, 30.0f, 0.5f), 24.0f,
                                                  AudioParameterFloatAttributes().withStringFromValueFunction (db)));
    NormalisableRange<float> lowRange (10.0f, 300.0f, 1.0f);
    lowRange.setSkewForCentre (50.0f);
    l.add (std::make_unique<AudioParameterFloat> (ParameterID { ParamIDs::lowLimit, 1 }, "Low Limit", lowRange, 20.0f,
                                                  AudioParameterFloatAttributes().withStringFromValueFunction (hz)));
    NormalisableRange<float> highRange (2000.0f, 24000.0f, 10.0f);
    highRange.setSkewForCentre (8000.0f);
    l.add (std::make_unique<AudioParameterFloat> (ParameterID { ParamIDs::highLimit, 1 }, "High Limit", highRange, 20000.0f,
                                                  AudioParameterFloatAttributes().withStringFromValueFunction (hz)));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { ParamIDs::levelMatch, 1 }, "Level Match", true));
    l.add (std::make_unique<AudioParameterFloat> (ParameterID { ParamIDs::outGain, 1 }, "Output",
                                                  NormalisableRange<float> (-24.0f, 24.0f, 0.1f), 0.0f,
                                                  AudioParameterFloatAttributes().withStringFromValueFunction (db)));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { ParamIDs::bypass, 1 }, "Bypass", false));
    return l;
}

mm::Settings MicMatcherAudioProcessor::readSettings() const
{
    mm::Settings s;
    s.smoothing  = juce::roundToInt (smoothingParam->load());
    s.maxBoostDb = maxBoostParam->load();
    s.lowHz      = lowLimitParam->load();
    s.highHz     = highLimitParam->load();
    s.levelMatch = levelMatchParam->load() > 0.5f;
    return s;
}

//==============================================================================
bool MicMatcherAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo())
        return false;
    return layouts.getMainInputChannelSet() == out;
}

void MicMatcherAudioProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    const auto numCh = (juce::uint32) juce::jmax (1, getTotalNumOutputChannels());
    currentSampleRate = sampleRate;

    // make sure parameter changes made before playback starts are reflected right away (cheap)
    recomputeCurveIfNeeded();

    {
        // design synchronously so the correct filter is active from the very first block
        std::lock_guard<std::mutex> lg (designMutex);
        mm::Curve c;
        int cv;
        {
            const juce::ScopedLock sl (dataLock);
            c = curve;
            cv = curveVersion;
        }
        const double amount = amountParam->load() / 100.0;
        auto ir = mm::designFir (c, amount, sampleRate);
        {
            const juce::SpinLock::ScopedLockType l (irLock);
            pendingIr.reset();
            irPending = false;
        }
        convolution.loadImpulseResponse (std::move (ir), sampleRate, juce::dsp::Convolution::Stereo::no,
                                         juce::dsp::Convolution::Trim::no, juce::dsp::Convolution::Normalise::no);
        convolution.prepare ({ sampleRate, (juce::uint32) samplesPerBlock, numCh });
        firCurveVersion = cv;
        firAmount = amount;
        firSampleRate = sampleRate;
    }

    dryBuffer.setSize ((int) numCh, samplesPerBlock);
    outGainSmoothed.reset (sampleRate, 0.05);
    outGainSmoothed.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (outGainParam->load()));
    bypassMix.reset (sampleRate, 0.03);
    bypassMix.setCurrentAndTargetValue (bypassParam->get() ? 1.0f : 0.0f);
    setLatencySamples (0);
}

double MicMatcherAudioProcessor::getTailLengthSeconds() const
{
    const double sr = currentSampleRate.load() > 0 ? currentSampleRate.load() : 48000.0;
    return mm::firLengthFor (sr) / sr;
}

void MicMatcherAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int numCh = getTotalNumOutputChannels();
    const int n = buffer.getNumSamples();

    for (int ch = getTotalNumInputChannels(); ch < numCh; ++ch)
        buffer.clear (ch, 0, n);

    // pick up a newly designed filter (wait-free for the audio thread)
    if (irPending.load (std::memory_order_acquire))
    {
        const juce::SpinLock::ScopedTryLockType l (irLock);
        if (l.isLocked() && pendingIr != nullptr)
        {
            convolution.loadImpulseResponse (std::move (*pendingIr), pendingIrSampleRate, juce::dsp::Convolution::Stereo::no,
                                             juce::dsp::Convolution::Trim::no, juce::dsp::Convolution::Normalise::no);
            irPending = false;
        }
    }

    bypassMix.setTargetValue (bypassParam->get() ? 1.0f : 0.0f);
    const bool mixing = bypassMix.isSmoothing() || bypassMix.getTargetValue() > 0.0f;
    if (mixing && dryBuffer.getNumSamples() >= n)
        for (int ch = 0; ch < numCh; ++ch)
            dryBuffer.copyFrom (ch, 0, buffer, ch, 0, n);

    juce::dsp::AudioBlock<float> block (buffer);
    auto sub = block.getSubsetChannelBlock (0, (size_t) numCh);
    convolution.process (juce::dsp::ProcessContextReplacing<float> (sub));

    outGainSmoothed.setTargetValue (juce::Decibels::decibelsToGain (outGainParam->load()));
    if (outGainSmoothed.isSmoothing())
    {
        for (int i = 0; i < n; ++i)
        {
            const float g = outGainSmoothed.getNextValue();
            for (int ch = 0; ch < numCh; ++ch)
                buffer.getWritePointer (ch)[i] *= g;
        }
    }
    else if (std::abs (outGainSmoothed.getCurrentValue() - 1.0f) > 1e-6f)
    {
        buffer.applyGain (0, n, outGainSmoothed.getCurrentValue());
    }

    if (mixing && dryBuffer.getNumSamples() >= n)
    {
        for (int i = 0; i < n; ++i)
        {
            const float b = bypassMix.getNextValue();
            for (int ch = 0; ch < numCh; ++ch)
            {
                auto* w = buffer.getWritePointer (ch);
                w[i] = w[i] * (1.0f - b) + dryBuffer.getSample (ch, i) * b;
            }
        }
    }
}

//==============================================================================
void MicMatcherAudioProcessor::loadFile (Slot slot, const juce::File& file)
{
    {
        const juce::ScopedLock sl (dataLock);
        pendingFiles[slot] = file;
        pendingLoad[slot] = true;
        slots[slot].busy = true;
        slots[slot].progress = 0.0f;
        slots[slot].status = "Analysing " + file.getFileName() + " ...";
    }
    cancelAnalysis[slot] = true; // abort a running analysis of this slot, if any
    ++changeCount;
    notify();
}

void MicMatcherAudioProcessor::clearSlot (Slot slot)
{
    {
        const juce::ScopedLock sl (dataLock);
        pendingLoad[slot] = false;
        slots[slot] = {};
        slots[slot].status = "No file loaded";
        revertToOwnStatsLocked (1 - slot);
        pairInfo = {};
        jointPending = false;
        ++statsVersion;
    }
    cancelAnalysis[slot] = true;
    ++changeCount;
    notify();
}

juce::String MicMatcherAudioProcessor::describe (const mm::FileStats& s)
{
    juce::String t;
    t << s.fileName << "\n"
      << juce::String (s.durationSec, 1) << " s, " << juce::String (s.sampleRate / 1000.0, 1) << " kHz, "
      << (s.numChannels == 1 ? juce::String ("mono") : juce::String (s.numChannels) + " ch"
          + (s.channelUsed >= 0 ? " (using ch " + juce::String (s.channelUsed + 1) + ")" : juce::String (" (mixed)")))
      << ", voice " << juce::String (juce::roundToInt (s.activeSec)) << " s";
    if (s.clippedFraction > 1e-5)
        t << "\nWarning: clipping detected (" << juce::String (s.clippedFraction * 100.0, 3) << " % of samples)";
    if (s.activeSec < 20.0)
        t << "\nWarning: little voice material - 30 s or more gives a more reliable match";
    return t;
}

void MicMatcherAudioProcessor::run()
{
    while (! threadShouldExit())
    {
        for (int slot = 0; slot < 2; ++slot)
        {
            juce::File f;
            {
                const juce::ScopedLock sl (dataLock);
                if (! pendingLoad[slot])
                    continue;
                f = pendingFiles[slot];
                pendingLoad[slot] = false;
            }
            cancelAnalysis[slot] = false;
            runAnalysis (slot, f);
        }

        runJointAnalysisIfNeeded();
        recomputeCurveIfNeeded();
        redesignFirIfNeeded();
        wait (40);
    }
}

void MicMatcherAudioProcessor::runAnalysis (int slot, const juce::File& file)
{
    auto stats = std::make_shared<mm::FileStats>();
    auto progress = [this, slot] (float p)
    {
        {
            const juce::ScopedLock sl (dataLock);
            slots[slot].progress = p;
        }
        ++changeCount;
        return ! cancelAnalysis[slot].load() && ! threadShouldExit();
    };

    const auto result = mm::analyseFile (file, *stats, progress);

    const juce::ScopedLock sl (dataLock);
    if (pendingLoad[slot]) // a newer file was requested meanwhile
        return;
    slots[slot].busy = false;
    slots[slot].progress = 1.0f;
    if (result.wasOk())
    {
        slots[slot].stats = stats;
        slots[slot].ownStats = stats;
        slots[slot].status = describe (*stats);
    }
    else
    {
        slots[slot].stats.reset();
        slots[slot].ownStats.reset();
        slots[slot].status = "Error: " + result.getErrorMessage();
    }
    revertToOwnStatsLocked (1 - slot); // a joint analysis with the previous partner no longer applies
    updatePairInfoLocked();
    ++statsVersion;
    ++changeCount;
}

void MicMatcherAudioProcessor::revertToOwnStatsLocked (int slot)
{
    auto& s = slots[slot];
    if (s.ownStats != nullptr && s.stats != s.ownStats)
    {
        s.stats = s.ownStats;
        s.status = describe (*s.stats);
    }
}

void MicMatcherAudioProcessor::updatePairInfoLocked()
{
    pairInfo = {};
    jointPending = false;
    const auto& a = slots[sourceSlot].ownStats;
    const auto& b = slots[targetSlot].ownStats;
    if (a == nullptr || b == nullptr)
        return;
    if (a->envelope.empty() || b->envelope.empty())
        return;
    const auto [corr, lagMs] = mm::envelopeCorrelation (*a, *b);
    if (corr > mm::kSimultaneousCorrelation)
    {
        pairInfo << "Recorded simultaneously (offset " << juce::String (lagMs, 0) << " ms) - lining up both files ...";
        jointPending = true;
        pairLagMs = lagMs;
    }
    else
    {
        pairInfo << "Files do not look like a simultaneous recording. Results are only accurate if both takes contain "
                    "the same text, spoken the same way at the same distance.";
    }
}

void MicMatcherAudioProcessor::runJointAnalysisIfNeeded()
{
    std::shared_ptr<const mm::FileStats> a, b;
    double lagMs;
    {
        const juce::ScopedLock sl (dataLock);
        if (! jointPending || pendingLoad[0] || pendingLoad[1])
            return;
        jointPending = false;
        a = slots[sourceSlot].ownStats;
        b = slots[targetSlot].ownStats;
        lagMs = pairLagMs;
        if (a == nullptr || b == nullptr)
            return;
    }

    auto ja = std::make_shared<mm::FileStats>(), jb = std::make_shared<mm::FileStats>();
    auto progress = [this] (float)
    {
        const juce::ScopedLock sl (dataLock);
        return ! pendingLoad[0] && ! pendingLoad[1] && ! threadShouldExit();
    };
    const auto result = mm::analyseJointly (*a, *b, lagMs, *ja, *jb, progress);

    const juce::ScopedLock sl (dataLock);
    if (slots[sourceSlot].ownStats != a || slots[targetSlot].ownStats != b || pendingLoad[0] || pendingLoad[1])
        return; // the files changed meanwhile; their own analysis decides what happens next

    const juce::String head = "Recorded simultaneously (offset " + juce::String (lagMs, 0) + " ms)";
    if (result.wasOk())
    {
        slots[sourceSlot].stats = ja;
        slots[targetSlot].stats = jb;
        slots[sourceSlot].status = describe (*ja);
        slots[targetSlot].status = describe (*jb);
        pairInfo = head + " - ideal for matching.";
        ++statsVersion;
    }
    else
    {
        pairInfo = head + " - files analysed separately (" + result.getErrorMessage() + ").";
    }
    ++changeCount;
}

void MicMatcherAudioProcessor::recomputeCurveIfNeeded()
{
    const auto settings = readSettings();
    std::shared_ptr<const mm::FileStats> a, b;
    int sv;
    {
        const juce::ScopedLock sl (dataLock);
        if (statsVersion == curveStatsVersion && settings == curveSettings)
            return;
        a = slots[sourceSlot].stats;
        b = slots[targetSlot].stats;
        sv = statsVersion;
    }

    mm::Curve c;
    if (a != nullptr && b != nullptr)
        c = mm::computeCurve (*a, *b, settings);

    {
        const juce::ScopedLock sl (dataLock);
        curve = std::move (c);
        curveSettings = settings;
        curveStatsVersion = sv;
        ++curveVersion;
    }
    ++changeCount;
}

void MicMatcherAudioProcessor::redesignFirIfNeeded()
{
    std::lock_guard<std::mutex> lg (designMutex);
    const double sr = currentSampleRate.load();
    const double amount = amountParam->load() / 100.0;
    mm::Curve c;
    int cv;
    {
        const juce::ScopedLock sl (dataLock);
        cv = curveVersion;
        if (sr <= 0.0 || (cv == firCurveVersion && amount == firAmount && sr == firSampleRate))
            return;
        c = curve;
    }

    auto ir = std::make_unique<juce::AudioBuffer<float>> (mm::designFir (c, amount, sr));
    std::unique_ptr<juce::AudioBuffer<float>> old;
    {
        const juce::SpinLock::ScopedLockType l (irLock);
        old = std::move (pendingIr);
        pendingIr = std::move (ir);
        pendingIrSampleRate = sr;
        irPending = true;
    }
    firCurveVersion = cv;
    firAmount = amount;
    firSampleRate = sr;
}

MicMatcherAudioProcessor::Snapshot MicMatcherAudioProcessor::getSnapshot() const
{
    Snapshot s;
    const juce::ScopedLock sl (dataLock);
    s.slots[0] = slots[0];
    s.slots[1] = slots[1];
    s.curve = curve;
    s.pairInfo = pairInfo;
    s.amount = amountParam->load() / 100.0;
    return s;
}

juce::Result MicMatcherAudioProcessor::exportImpulseResponse (const juce::File& file, double sampleRate)
{
    mm::Curve c;
    {
        const juce::ScopedLock sl (dataLock);
        c = curve;
    }
    if (! c.valid)
        return juce::Result::fail ("Nothing to export yet - load both recordings first.");

    auto ir = mm::designFir (c, amountParam->load() / 100.0, sampleRate);
    ir.applyGain (juce::Decibels::decibelsToGain (outGainParam->load()));
    file.deleteFile();
    std::unique_ptr<juce::OutputStream> os (file.createOutputStream().release());
    if (os == nullptr)
        return juce::Result::fail ("Cannot write " + file.getFullPathName());

    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor (os, juce::AudioFormatWriterOptions {}
                                               .withSampleRate (sampleRate)
                                               .withNumChannels (1)
                                               .withBitsPerSample (32)
                                               .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
    if (writer == nullptr)
        return juce::Result::fail ("Cannot create wav writer");
    writer->writeFromAudioSampleBuffer (ir, 0, ir.getNumSamples());
    return juce::Result::ok();
}

//==============================================================================
void MicMatcherAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    juce::ValueTree root ("MicMatcherState");
    root.appendChild (apvts.copyState(), nullptr);

    juce::ValueTree data ("MatchData");
    {
        const juce::ScopedLock sl (dataLock);
        if (slots[sourceSlot].stats != nullptr)
            data.setProperty ("source", slots[sourceSlot].stats->serialise().toBase64Encoding(), nullptr);
        if (slots[targetSlot].stats != nullptr)
            data.setProperty ("target", slots[targetSlot].stats->serialise().toBase64Encoding(), nullptr);
        data.setProperty ("pairInfo", pairInfo, nullptr);
    }
    root.appendChild (data, nullptr);

    if (auto xml = root.createXml())
        copyXmlToBinary (*xml, destData);
}

void MicMatcherAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    const auto xml = getXmlFromBinary (data, sizeInBytes);
    if (xml == nullptr)
        return;
    const auto root = juce::ValueTree::fromXml (*xml);
    if (! root.isValid())
        return;

    const auto params = root.getChildWithName (apvts.state.getType());
    if (params.isValid())
        apvts.replaceState (params);

    const auto md = root.getChildWithName ("MatchData");
    if (md.isValid())
    {
        auto decode = [] (const juce::var& v) -> std::shared_ptr<const mm::FileStats>
        {
            if (v.toString().isEmpty())
                return nullptr;
            juce::MemoryBlock mb;
            if (! mb.fromBase64Encoding (v.toString()))
                return nullptr;
            auto s = std::make_shared<mm::FileStats>();
            return mm::FileStats::deserialise (mb, *s) ? s : nullptr;
        };

        auto a = decode (md.getProperty ("source"));
        auto b = decode (md.getProperty ("target"));
        {
            const juce::ScopedLock sl (dataLock);
            pendingLoad[0] = pendingLoad[1] = false;
            const std::shared_ptr<const mm::FileStats> st[2] = { a, b };
            for (int i = 0; i < 2; ++i)
            {
                slots[i] = {};
                slots[i].stats = st[i];
                slots[i].ownStats = st[i];
                slots[i].status = st[i] != nullptr ? describe (*st[i]) : juce::String ("No file loaded");
            }
            pairInfo = md.getProperty ("pairInfo").toString();
            jointPending = false;
            ++statsVersion;
        }
        cancelAnalysis[0] = cancelAnalysis[1] = true;
    }

    // cheap: make the curve available right away (e.g. for a following prepareToPlay)
    recomputeCurveIfNeeded();
    ++changeCount;
    notify();
}

//==============================================================================
juce::AudioProcessorEditor* MicMatcherAudioProcessor::createEditor()
{
    return new MicMatcherAudioProcessorEditor (*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new MicMatcherAudioProcessor();
}
