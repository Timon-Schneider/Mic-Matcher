#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>

#include <atomic>
#include <memory>
#include <mutex>

#include "MatchEngine.h"

namespace ParamIDs
{
    inline constexpr const char* amount     = "amount";
    inline constexpr const char* smoothing  = "smoothing";
    inline constexpr const char* maxBoost   = "maxBoost";
    inline constexpr const char* lowLimit   = "lowLimit";
    inline constexpr const char* highLimit  = "highLimit";
    inline constexpr const char* levelMatch = "levelMatch";
    inline constexpr const char* outGain    = "outGain";
    inline constexpr const char* bypass     = "bypass";
}

class MicMatcherAudioProcessor final : public juce::AudioProcessor,
                                       private juce::Thread
{
public:
    enum Slot { sourceSlot = 0, targetSlot = 1 };

    MicMatcherAudioProcessor();
    ~MicMatcherAudioProcessor() override;

    //==============================================================================
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override;

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioProcessorParameter* getBypassParameter() const override { return bypassParam; }

    //==============================================================================
    /** Queue a recording for analysis (message thread). */
    void loadFile (Slot slot, const juce::File& file);
    void clearSlot (Slot slot);
    /** Write the current correction as an impulse response (wav). */
    juce::Result exportImpulseResponse (const juce::File& file, double sampleRate);

    struct SlotState
    {
        std::shared_ptr<const mm::FileStats> stats;    // used for matching (joint analysis if simultaneous)
        std::shared_ptr<const mm::FileStats> ownStats; // the file analysed on its own
        juce::String status;
        bool busy = false;
        float progress = 0.0f;
    };

    struct Snapshot
    {
        SlotState slots[2];
        mm::Curve curve;
        juce::String pairInfo;
        double amount = 1.0;
    };
    Snapshot getSnapshot() const;
    /** Increments whenever anything shown in the editor changes. */
    int getChangeCount() const noexcept { return changeCount.load(); }

    juce::AudioProcessorValueTreeState apvts;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    mm::Settings readSettings() const;
    void run() override;
    void runAnalysis (int slot, const juce::File& file);
    void updatePairInfoLocked();
    void runJointAnalysisIfNeeded();
    void revertToOwnStatsLocked (int slot);
    void recomputeCurveIfNeeded();
    void redesignFirIfNeeded();
    static juce::String describe (const mm::FileStats&);

    //============================================================================== shared state (dataLock)
    mutable juce::CriticalSection dataLock;
    SlotState slots[2];
    juce::File pendingFiles[2];
    bool pendingLoad[2] {};
    juce::String pairInfo;
    bool jointPending = false;
    double pairLagMs = 0.0;
    mm::Curve curve;
    int statsVersion = 0;
    int curveVersion = 0;
    mm::Settings curveSettings;
    int curveStatsVersion = -1;
    std::atomic<int> changeCount { 0 };
    std::atomic<bool> cancelAnalysis[2] {};

    //============================================================================== FIR design (designMutex)
    std::mutex designMutex;
    int firCurveVersion = -1;
    double firAmount = -1.0;
    double firSampleRate = 0.0;
    std::atomic<double> currentSampleRate { 0.0 };

    // hand-over of a freshly designed IR to the audio thread
    juce::SpinLock irLock;
    std::unique_ptr<juce::AudioBuffer<float>> pendingIr;
    double pendingIrSampleRate = 0.0;
    std::atomic<bool> irPending { false };

    //============================================================================== audio thread
    juce::dsp::Convolution convolution; // default: zero latency, uniformly partitioned
    juce::AudioBuffer<float> dryBuffer;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Multiplicative> outGainSmoothed { 1.0f };
    juce::SmoothedValue<float> bypassMix { 0.0f };

    std::atomic<float>* amountParam = nullptr;
    std::atomic<float>* smoothingParam = nullptr;
    std::atomic<float>* maxBoostParam = nullptr;
    std::atomic<float>* lowLimitParam = nullptr;
    std::atomic<float>* highLimitParam = nullptr;
    std::atomic<float>* levelMatchParam = nullptr;
    std::atomic<float>* outGainParam = nullptr;
    juce::AudioParameterBool* bypassParam = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MicMatcherAudioProcessor)
};
