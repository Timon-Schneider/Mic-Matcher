/*
    Mic Matcher - analysis and filter design engine.

    The engine is independent of the plugin so it can be shared with the
    command line test harness.

    Pipeline
      1. analyseFile()     : per file long-term statistics (speech + noise spectra)
      1b. analyseJointly() : simultaneous recordings only - re-analyse both files counting
                             only the moments in which both contain voice
      2. computeCurve()    : correction curve (dB on a log-frequency grid)
      3. designFir()       : minimum-phase FIR for a given sample rate
*/
#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_dsp/juce_dsp.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

namespace mm
{
//==============================================================================
// Common log-spaced frequency grid all spectra / curves live on.
constexpr int    kGridSize  = 1024;
constexpr double kGridMinHz = 5.0;
constexpr double kGridMaxHz = 48000.0;
const std::vector<double>& grid();

// Fractional-octave smoothing choices offered to the user.
constexpr int kNumSmoothings = 4;
constexpr std::array<double, kNumSmoothings> kSmoothingOct { 1.0 / 3.0, 1.0 / 6.0, 1.0 / 12.0, 1.0 / 24.0 };
inline juce::StringArray smoothingNames() { return { "1/3 oct", "1/6 oct", "1/12 oct", "1/24 oct" }; }
constexpr int kDefaultSmoothing = 2; // 1/12 octave

//==============================================================================
/** Long-term statistics of one recording. Everything is stored on the common grid
    (power spectral density, linear units), so files with different sample rates
    can be compared directly. */
struct FileStats
{
    juce::String fileName;
    juce::String fullPath;
    double sampleRate      = 0.0;
    double durationSec     = 0.0;
    double activeSec       = 0.0;   // amount of detected voice activity
    int    numChannels     = 0;
    int    channelUsed     = -1;    // -1 = mix of all channels
    float  peakDb          = -200.0f;
    double clippedFraction = 0.0;

    // Per smoothing option: active-speech PSD and noise-floor PSD on the grid
    std::array<std::vector<float>, kNumSmoothings> speech, noise;
    // Amplitude-domain statistics on short frames (for the loudness-domain correction)
    std::vector<float> meanSqrtBand, meanBand;

    // Speech envelope and voice activity on 10 ms frames (not serialised). Used to detect
    // simultaneous recordings and to build the joint voice mask for them.
    std::vector<float> envelope;
    std::vector<uint8_t> activity;

    bool isValid() const noexcept { return sampleRate > 0.0 && ! speech[0].empty(); }
    double maxValidHz() const noexcept { return sampleRate * 0.5 * 0.999; }

    juce::MemoryBlock serialise() const;
    static bool deserialise (const juce::MemoryBlock&, FileStats& out);
};

/** progress callback: receives 0..1; returns false to cancel */
using ProgressFn = std::function<bool (float)>;

/** Load an audio file (wav/aiff/flac/...) and analyse it. */
juce::Result analyseFile (const juce::File& file, FileStats& out, const ProgressFn& progress = {});

/** Analyse a mono signal. If speechActivity is given (10 ms frames, as FileStats::activity),
    it decides which moments count as speech instead of the signal's own voice detection. */
juce::Result analyseSignal (const float* x, int numSamples, double sampleRate, FileStats& out,
                            const ProgressFn& progress = {},
                            const std::vector<uint8_t>* speechActivity = nullptr);

/** Envelope correlation above which two files are treated as one simultaneous recording. */
constexpr double kSimultaneousCorrelation = 0.6;

/** Returns the normalised envelope cross-correlation peak (0..1) and the lag in ms
    (positive = target later). Values > kSimultaneousCorrelation mean the files were
    recorded simultaneously. */
std::pair<double, double> envelopeCorrelation (const FileStats& src, const FileStats& tgt);

/** For simultaneous recordings: re-reads both files (FileStats::fullPath) and re-analyses
    them using only the moments in which BOTH contain voice, with time-aligned frames.
    Without this, a few moments that count as voice in one file but not in the other can
    shift short recordings by several dB. The outputs keep the inputs' metadata, envelope
    and activity, so they can be paired again later. */
juce::Result analyseJointly (const FileStats& src, const FileStats& tgt, double lagMs,
                             FileStats& srcOut, FileStats& tgtOut, const ProgressFn& progress = {});

//==============================================================================
struct Settings
{
    int    smoothing   = kDefaultSmoothing;
    double maxBoostDb  = 24.0;
    double maxCutDb    = 30.0;
    double lowHz       = 20.0;
    double highHz      = 20000.0;
    bool   levelMatch  = true;

    bool operator== (const Settings& o) const noexcept
    {
        return smoothing == o.smoothing && maxBoostDb == o.maxBoostDb && maxCutDb == o.maxCutDb
            && lowHz == o.lowHz && highHz == o.highHz && levelMatch == o.levelMatch;
    }
    bool operator!= (const Settings& o) const noexcept { return ! operator== (o); }
};

struct Curve
{
    bool valid = false;
    std::vector<float> db;           // correction on the grid (amount = 100 %)
    std::vector<uint8_t> reliable;   // 1 where the estimate is backed by enough signal
    std::vector<float> srcSpeechDb, tgtSpeechDb; // for display (smoothed)
    double analysisMaxHz = 0.0;      // highest frequency covered by both files
    double levelDiffDb   = 0.0;      // broadband level difference target - source (speech weighted)
};

Curve computeCurve (const FileStats& src, const FileStats& tgt, const Settings& settings);

/** Interpolated curve value (dB) at an arbitrary frequency. */
double curveAt (const Curve& curve, double hz);

/** Number of FIR taps used at a sample rate (~170 ms). */
int firLengthFor (double sampleRate);

/** Minimum-phase FIR realising curve * amount at the given sample rate. */
juce::AudioBuffer<float> designFir (const Curve& curve, double amount, double sampleRate);

/** A single-tap identity filter. */
juce::AudioBuffer<float> identityFir();

} // namespace mm
