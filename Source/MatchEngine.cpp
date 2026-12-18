#include "MatchEngine.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <numeric>

namespace mm
{
namespace
{
    constexpr double kPi = 3.14159265358979323846;

    double erb (double hz) noexcept { return 24.7 * (4.37 * hz / 1000.0 + 1.0); }

    int nearestPow2 (double n) noexcept { return 1 << (int) std::lround (std::log2 (n)); }

    double percentile (std::vector<double> v, double p)
    {
        if (v.empty())
            return 0.0;
        std::sort (v.begin(), v.end());
        const double pos = p / 100.0 * (double) (v.size() - 1);
        const auto lo = (size_t) std::floor (pos);
        const auto hi = std::min (lo + 1, v.size() - 1);
        return v[lo] + (v[hi] - v[lo]) * (pos - (double) lo);
    }

    /** 10 ms hop of the envelope / activity frames. */
    int envelopeHop (double sr) noexcept { return std::max (1, (int) std::lround (0.01 * sr)); }

    /** Voice activity on 10 ms frames (20 ms windows of the voice-band signal).
        Short frames still contain the gaps between words, so the 5th percentile sits near the
        noise floor even when a recording has no real pauses; this keeps the detector working
        on continuous speech (a long-frame percentile rule would keep only the loudest frames). */
    std::vector<uint8_t> voiceActivity (const std::vector<float>& env)
    {
        std::vector<double> db (env.size());
        for (size_t i = 0; i < env.size(); ++i)
            db[i] = 20.0 * std::log10 ((double) env[i] + 1e-9);
        const double thr = std::max (percentile (db, 95.0) - 40.0, percentile (db, 5.0) + 10.0);
        std::vector<uint8_t> m (env.size());
        for (size_t i = 0; i < env.size(); ++i)
            m[i] = db[i] > thr ? 1 : 0;
        return m;
    }

    /** Fraction of active 10 ms frames in the central half of each analysis frame
        (where the Hann window carries most of the weight). */
    std::vector<double> activeFraction (const std::vector<uint8_t>& act, int numFrames, int frameLen,
                                        int hop, int envHop)
    {
        std::vector<double> fr ((size_t) numFrames, 0.0);
        for (int f = 0; f < numFrames; ++f)
        {
            const auto start = (juce::int64) f * hop;
            const auto c0 = (size_t) ((start + frameLen / 4) / envHop);
            const auto c1 = std::min ((size_t) ((start + 3 * frameLen / 4) / envHop), act.size());
            if (c1 <= c0)
                continue;
            size_t n = 0;
            for (size_t i = c0; i < c1; ++i)
                n += act[i];
            fr[(size_t) f] = (double) n / (double) (c1 - c0);
        }
        return fr;
    }

    /** Fallback noise frames: the quietest 10 % (by voice-band energy). */
    std::vector<uint8_t> noiseMask (const std::vector<double>& eDb)
    {
        const double floor = percentile (eDb, 10.0);
        std::vector<uint8_t> m (eDb.size());
        for (size_t i = 0; i < eDb.size(); ++i)
            m[i] = eDb[i] <= floor ? 1 : 0;
        return m;
    }

    std::vector<float> hannPeriodic (int n)
    {
        std::vector<float> w ((size_t) n);
        for (int i = 0; i < n; ++i)
            w[(size_t) i] = (float) (0.5 - 0.5 * std::cos (2.0 * kPi * i / n));
        return w;
    }

    /** Simple RBJ biquad used for the voice-band energy detector. */
    struct Biquad
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;

        static Biquad highpass (double fc, double sr)
        {
            const double w0 = 2 * kPi * fc / sr, al = std::sin (w0) / (2 * std::sqrt (0.5)), c = std::cos (w0);
            const double a0 = 1 + al;
            return { (1 + c) / 2 / a0, -(1 + c) / a0, (1 + c) / 2 / a0, -2 * c / a0, (1 - al) / a0 };
        }
        static Biquad lowpass (double fc, double sr)
        {
            const double w0 = 2 * kPi * fc / sr, al = std::sin (w0) / (2 * std::sqrt (0.5)), c = std::cos (w0);
            const double a0 = 1 + al;
            return { (1 - c) / 2 / a0, (1 - c) / a0, (1 - c) / 2 / a0, -2 * c / a0, (1 - al) / a0 };
        }
        double process (double x) noexcept
        {
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
    };

    /** Bin ranges [i0, i1] for smoothing a linear spectrum onto the grid. */
    struct Ranges { std::vector<int> i0, i1; };

    Ranges makeRanges (int numBins, double binHz, double maxHz, double widthOct, double erbFraction, double minBins)
    {
        const auto& g = grid();
        Ranges r;
        r.i0.assign (g.size(), -1);
        r.i1.assign (g.size(), -1);
        const double octFactor = (std::pow (2.0, widthOct / 2) - std::pow (2.0, -widthOct / 2)) / 2;

        for (size_t i = 0; i < g.size(); ++i)
        {
            const double c = g[i];
            if (c > maxHz)
                continue;
            const double half = std::max ({ c * octFactor, erbFraction * erb (c) / 2, minBins * binHz });
            int i0 = (int) std::ceil ((c - half) / binHz);
            int i1 = (int) std::floor ((c + half) / binHz);
            i0 = std::clamp (i0, 0, numBins - 1);
            i1 = std::clamp (i1, 0, numBins - 1);
            if (i1 < i0)
                i0 = i1 = std::clamp ((int) std::lround (c / binHz), 0, numBins - 1);
            r.i0[i] = i0;
            r.i1[i] = i1;
        }
        return r;
    }

    void smoothOntoGrid (const std::vector<double>& prefix, const Ranges& r, std::vector<float>& out)
    {
        out.assign (r.i0.size(), 0.0f);
        for (size_t i = 0; i < r.i0.size(); ++i)
            if (r.i0[i] >= 0)
                out[i] = (float) ((prefix[(size_t) r.i1[i] + 1] - prefix[(size_t) r.i0[i]]) / (double) (r.i1[i] - r.i0[i] + 1));
    }

    void prefixSum (const double* p, int n, std::vector<double>& prefix)
    {
        prefix.resize ((size_t) n + 1);
        prefix[0] = 0.0;
        for (int i = 0; i < n; ++i)
            prefix[(size_t) i + 1] = prefix[(size_t) i] + p[i];
    }

    /** Windowed energy (dB) per frame of a band-limited signal. */
    std::vector<double> frameEnergiesDb (const std::vector<float>& xf, int frameLen, int hop, const std::vector<float>& w)
    {
        const int n = (int) xf.size();
        const int numFrames = n >= frameLen ? 1 + (n - frameLen) / hop : 0;
        std::vector<double> e ((size_t) numFrames);
        for (int f = 0; f < numFrames; ++f)
        {
            const float* p = xf.data() + (size_t) f * (size_t) hop;
            double s = 0;
            for (int i = 0; i < frameLen; ++i)
            {
                const double v = (double) p[i] * w[(size_t) i];
                s += v * v;
            }
            e[(size_t) f] = 10.0 * std::log10 (s + 1e-30);
        }
        return e;
    }

    /** Power spectrum (PSD-normalised) of one windowed frame. */
    struct FramePsd
    {
        explicit FramePsd (int n)
            : size (n), fft ((int) std::lround (std::log2 (n))), window (hannPeriodic (n)),
              buffer ((size_t) n * 2), psd ((size_t) n / 2 + 1)
        {
            windowPower = 0;
            for (auto v : window)
                windowPower += (double) v * v;
        }

        void compute (const float* x, double sampleRate)
        {
            for (int i = 0; i < size; ++i)
                buffer[(size_t) i] = x[i] * window[(size_t) i];
            std::fill (buffer.begin() + size, buffer.end(), 0.0f);
            fft.performRealOnlyForwardTransform (buffer.data(), true);
            const double norm = 1.0 / (windowPower * sampleRate);
            for (int k = 0; k <= size / 2; ++k)
            {
                const double re = buffer[(size_t) (2 * k)], im = buffer[(size_t) (2 * k + 1)];
                psd[(size_t) k] = (re * re + im * im) * norm;
            }
        }

        int size;
        juce::dsp::FFT fft;
        std::vector<float> window, buffer;
        std::vector<double> psd;
        double windowPower;
    };

    template <typename T>
    void writeVector (juce::OutputStream& out, const std::vector<T>& v)
    {
        out.writeInt ((int) v.size());
        out.write (v.data(), v.size() * sizeof (T));
    }

    template <typename T>
    bool readVector (juce::InputStream& in, std::vector<T>& v)
    {
        const int n = in.readInt();
        if (n < 0 || n > 1 << 20)
            return false;
        v.resize ((size_t) n);
        return in.read (v.data(), (int) (v.size() * sizeof (T))) == (int) (v.size() * sizeof (T));
    }

    constexpr int kSerialMagic = 0x4d4d5331; // "MMS1"
} // namespace

//==============================================================================
const std::vector<double>& grid()
{
    static const std::vector<double> g = []
    {
        std::vector<double> v ((size_t) kGridSize);
        for (int i = 0; i < kGridSize; ++i)
            v[(size_t) i] = kGridMinHz * std::pow (kGridMaxHz / kGridMinHz, (double) i / (kGridSize - 1));
        return v;
    }();
    return g;
}

//==============================================================================
juce::MemoryBlock FileStats::serialise() const
{
    juce::MemoryOutputStream out;
    out.writeInt (kSerialMagic);
    out.writeInt (kGridSize);
    out.writeString (fileName);
    out.writeString (fullPath);
    out.writeDouble (sampleRate);
    out.writeDouble (durationSec);
    out.writeDouble (activeSec);
    out.writeInt (numChannels);
    out.writeInt (channelUsed);
    out.writeFloat (peakDb);
    out.writeDouble (clippedFraction);
    for (int k = 0; k < kNumSmoothings; ++k)
    {
        writeVector (out, speech[(size_t) k]);
        writeVector (out, noise[(size_t) k]);
    }
    writeVector (out, meanSqrtBand);
    writeVector (out, meanBand);
    return out.getMemoryBlock();
}

bool FileStats::deserialise (const juce::MemoryBlock& block, FileStats& s)
{
    juce::MemoryInputStream in (block, false);
    if (in.readInt() != kSerialMagic || in.readInt() != kGridSize)
        return false;
    s = {};
    s.fileName        = in.readString();
    s.fullPath        = in.readString();
    s.sampleRate      = in.readDouble();
    s.durationSec     = in.readDouble();
    s.activeSec       = in.readDouble();
    s.numChannels     = in.readInt();
    s.channelUsed     = in.readInt();
    s.peakDb          = in.readFloat();
    s.clippedFraction = in.readDouble();
    for (int k = 0; k < kNumSmoothings; ++k)
        if (! readVector (in, s.speech[(size_t) k]) || ! readVector (in, s.noise[(size_t) k]))
            return false;
    if (! readVector (in, s.meanSqrtBand) || ! readVector (in, s.meanBand))
        return false;
    for (int k = 0; k < kNumSmoothings; ++k)
        if (s.speech[(size_t) k].size() != (size_t) kGridSize || s.noise[(size_t) k].size() != (size_t) kGridSize)
            return false;
    return s.meanSqrtBand.size() == (size_t) kGridSize && s.meanBand.size() == (size_t) kGridSize && s.sampleRate > 0;
}

//==============================================================================
namespace
{
    struct MonoFile
    {
        std::vector<float> samples;
        double sampleRate = 0, durationSec = 0, clippedFraction = 0;
        int numChannels = 0, channelUsed = -1;
        float peak = 0;
    };

    /** Reads a file as mono: channels more than 30 dB below the loudest one are ignored,
        the others are mixed. Reports progress 0..0.2. */
    juce::Result readMono (const juce::File& file, MonoFile& m, const ProgressFn& progress)
    {
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (file));
        if (reader == nullptr)
            return juce::Result::fail ("Could not open " + file.getFileName() + " (unsupported or missing file)");

        const double sr = reader->sampleRate;
        const int numCh = (int) reader->numChannels;
        if (sr < 8000.0 || numCh < 1)
            return juce::Result::fail ("Unsupported audio format in " + file.getFileName());

        const auto maxSamples = (juce::int64) (sr * 60.0 * 15.0); // analyse at most 15 minutes
        const auto total = std::min (reader->lengthInSamples, maxSamples);
        if (total < (juce::int64) (sr * 2.0))
            return juce::Result::fail (file.getFileName() + " is too short (need at least a few seconds, 30 s+ recommended)");

        const int chunk = 1 << 16;
        juce::AudioBuffer<float> buf (numCh, chunk);

        // pass 1: per-channel energy, to ignore channels that are (nearly) silent
        std::vector<double> chEnergy ((size_t) numCh, 0.0);
        for (juce::int64 pos = 0; pos < total; pos += chunk)
        {
            const int n = (int) std::min<juce::int64> (chunk, total - pos);
            reader->read (&buf, 0, n, pos, true, true);
            for (int c = 0; c < numCh; ++c)
            {
                const float* p = buf.getReadPointer (c);
                double s = 0;
                for (int i = 0; i < n; ++i)
                    s += (double) p[i] * p[i];
                chEnergy[(size_t) c] += s;
            }
            if (progress && ! progress (0.1f * (float) pos / (float) total))
                return juce::Result::fail ("cancelled");
        }

        const double maxE = *std::max_element (chEnergy.begin(), chEnergy.end());
        if (maxE <= 0.0)
            return juce::Result::fail (file.getFileName() + " is silent");

        std::vector<int> used;
        for (int c = 0; c < numCh; ++c)
            if (chEnergy[(size_t) c] > maxE * 1e-3) // within 30 dB of the loudest channel
                used.push_back (c);

        // pass 2: mix used channels to mono
        std::vector<float> mono ((size_t) total);
        double clipped = 0;
        float peak = 0;
        for (juce::int64 pos = 0; pos < total; pos += chunk)
        {
            const int n = (int) std::min<juce::int64> (chunk, total - pos);
            reader->read (&buf, 0, n, pos, true, true);
            for (int i = 0; i < n; ++i)
            {
                float s = 0;
                for (int c : used)
                {
                    const float v = buf.getSample (c, i);
                    s += v;
                    if (std::abs (v) >= 0.999f)
                        clipped += 1;
                    peak = std::max (peak, std::abs (v));
                }
                mono[(size_t) (pos + i)] = s / (float) used.size();
            }
            if (progress && ! progress (0.1f + 0.1f * (float) pos / (float) total))
                return juce::Result::fail ("cancelled");
        }

        m.samples         = std::move (mono);
        m.sampleRate      = sr;
        m.durationSec     = (double) reader->lengthInSamples / sr;
        m.numChannels     = numCh;
        m.channelUsed     = used.size() == 1 ? used[0] : -1;
        m.peak            = peak;
        m.clippedFraction = clipped / ((double) total * (double) used.size());
        return juce::Result::ok();
    }
} // namespace

juce::Result analyseFile (const juce::File& file, FileStats& out, const ProgressFn& progress)
{
    MonoFile m;
    auto res = readMono (file, m, progress);
    if (res.failed())
        return res;

    auto sub = [&] (float p) { return ! progress || progress (0.2f + 0.8f * p); };
    res = analyseSignal (m.samples.data(), (int) m.samples.size(), m.sampleRate, out, sub);
    if (res.failed())
        return res;

    out.fileName        = file.getFileName();
    out.fullPath        = file.getFullPathName();
    out.durationSec     = m.durationSec;
    out.numChannels     = m.numChannels;
    out.channelUsed     = m.channelUsed;
    out.peakDb          = m.peak > 0 ? 20.0f * std::log10 (m.peak) : -200.0f;
    out.clippedFraction = m.clippedFraction;
    return juce::Result::ok();
}

//==============================================================================
juce::Result analyseSignal (const float* x, int n, double sr, FileStats& out, const ProgressFn& progress,
                            const std::vector<uint8_t>* speechActivity)
{
    out = {};
    out.sampleRate  = sr;
    out.durationSec = n / sr;

    const int nL = nearestPow2 (32768.0 * sr / 48000.0), hopL = nL / 4;
    const int nS = nearestPow2 (8192.0 * sr / 48000.0),  hopS = nS / 2;
    if (n < nL + hopL * 2)
        return juce::Result::fail ("Recording is too short (need at least a few seconds, 30 s+ recommended)");

    // voice band signal used only for activity detection / envelope
    std::vector<float> xf ((size_t) n);
    {
        auto hp1 = Biquad::highpass (80.0, sr), hp2 = Biquad::highpass (80.0, sr);
        auto lp1 = Biquad::lowpass (std::min (12000.0, 0.45 * sr), sr), lp2 = lp1;
        for (int i = 0; i < n; ++i)
            xf[(size_t) i] = (float) lp2.process (lp1.process (hp2.process (hp1.process (x[i]))));
    }

    // envelope (10 ms hop, 20 ms window): simultaneity detection and voice activity
    const int envHop = envelopeHop (sr);
    {
        const int win = envHop * 2;
        for (int start = 0; start + win <= n; start += envHop)
        {
            double s = 0;
            for (int i = 0; i < win; ++i)
                s += (double) xf[(size_t) (start + i)] * xf[(size_t) (start + i)];
            out.envelope.push_back ((float) std::sqrt (s / win));
        }
    }
    out.activity = voiceActivity (out.envelope);
    const auto& speechAct = speechActivity != nullptr ? *speechActivity : out.activity;

    const auto& g = grid();
    const double maxHz = out.maxValidHz();

    //------------------------------------------------------------------ long frames
    {
        const auto wL = hannPeriodic (nL);
        const auto eL = frameEnergiesDb (xf, nL, hopL, wL);
        const int numFrames = (int) eL.size();

        // speech: frames that are mostly voice; noise: frames without any voice (own detection),
        // falling back to the quietest 10 % if the recording has (almost) no pauses
        const auto speechFr = activeFraction (speechAct, numFrames, nL, hopL, envHop);
        const auto ownFr    = activeFraction (out.activity, numFrames, nL, hopL, envHop);
        std::vector<uint8_t> act ((size_t) numFrames), quiet ((size_t) numFrames);
        for (size_t f = 0; f < (size_t) numFrames; ++f)
        {
            act[f]   = speechFr[f] >= 0.5 ? 1 : 0;
            quiet[f] = ownFr[f] == 0.0 ? 1 : 0;
        }
        if (std::count (quiet.begin(), quiet.end(), (uint8_t) 1) < 2)
            quiet = noiseMask (eL);
        for (size_t f = 0; f < (size_t) numFrames; ++f)
            if (act[f])
                quiet[f] = 0;
        const int numActive = (int) std::count (act.begin(), act.end(), (uint8_t) 1);
        const int numQuiet  = (int) std::count (quiet.begin(), quiet.end(), (uint8_t) 1);
        if (numActive < 3)
            return juce::Result::fail ("Not enough voice found in the recording");

        out.activeSec = (double) numActive * hopL / sr;

        const int nb = nL / 2 + 1;
        std::vector<double> sumS ((size_t) nb, 0.0), sumN ((size_t) nb, 0.0);
        FramePsd psd (nL);
        for (int f = 0; f < numFrames; ++f)
        {
            if (! act[(size_t) f] && ! quiet[(size_t) f])
                continue;
            psd.compute (x + (size_t) f * (size_t) hopL, sr);
            auto& acc = act[(size_t) f] ? sumS : sumN;
            for (int k = 0; k < nb; ++k)
                acc[(size_t) k] += psd.psd[(size_t) k];
            if (progress && (f & 15) == 0 && ! progress (0.7f * (float) f / (float) numFrames))
                return juce::Result::fail ("cancelled");
        }
        for (int k = 0; k < nb; ++k)
        {
            sumS[(size_t) k] /= numActive;
            sumN[(size_t) k] /= std::max (1, numQuiet);
        }

        std::vector<double> preS, preN;
        prefixSum (sumS.data(), nb, preS);
        prefixSum (sumN.data(), nb, preN);
        const double binHz = sr / nL;
        for (int k = 0; k < kNumSmoothings; ++k)
        {
            const auto r = makeRanges (nb, binHz, maxHz, kSmoothingOct[(size_t) k], 0.25, 1.0);
            smoothOntoGrid (preS, r, out.speech[(size_t) k]);
            smoothOntoGrid (preN, r, out.noise[(size_t) k]);
        }
    }

    //------------------------------------------------------------------ short frames (loudness-domain statistics)
    {
        const int numFrames = n >= nS ? 1 + (n - nS) / hopS : 0;
        const auto fr = activeFraction (speechAct, numFrames, nS, hopS, envHop);
        std::vector<uint8_t> act ((size_t) numFrames);
        for (size_t f = 0; f < (size_t) numFrames; ++f)
            act[f] = fr[f] >= 0.5 ? 1 : 0;
        const int nb = nS / 2 + 1;
        const auto r = makeRanges (nb, sr / nS, maxHz, 1.0 / 3.0, 1.0, 2.0);

        std::vector<double> sumSqrt (g.size(), 0.0), sum (g.size(), 0.0), pre;
        int numActive = 0;
        FramePsd psd (nS);
        for (int f = 0; f < numFrames; ++f)
        {
            if (! act[(size_t) f])
                continue;
            ++numActive;
            psd.compute (x + (size_t) f * (size_t) hopS, sr);
            prefixSum (psd.psd.data(), nb, pre);
            for (size_t i = 0; i < g.size(); ++i)
            {
                if (r.i0[i] < 0)
                    continue;
                const double b = (pre[(size_t) r.i1[i] + 1] - pre[(size_t) r.i0[i]]) / (double) (r.i1[i] - r.i0[i] + 1);
                sumSqrt[i] += std::sqrt (b);
                sum[i] += b;
            }
            if (progress && (f & 31) == 0 && ! progress (0.7f + 0.3f * (float) f / (float) numFrames))
                return juce::Result::fail ("cancelled");
        }
        if (numActive < 3)
            return juce::Result::fail ("Not enough voice found in the recording");

        out.meanSqrtBand.assign (g.size(), 0.0f);
        out.meanBand.assign (g.size(), 0.0f);
        for (size_t i = 0; i < g.size(); ++i)
        {
            out.meanSqrtBand[i] = (float) (sumSqrt[i] / numActive);
            out.meanBand[i]     = (float) (sum[i] / numActive);
        }
    }

    if (progress)
        progress (1.0f);
    return juce::Result::ok();
}

//==============================================================================
std::pair<double, double> envelopeCorrelation (const FileStats& a, const FileStats& b)
{
    const auto& x = a.envelope;
    const auto& y = b.envelope;
    const int n = (int) std::min (x.size(), y.size());
    if (n < 200)
        return { 0.0, 0.0 };

    auto prep = [n] (const std::vector<float>& v)
    {
        std::vector<double> r (v.begin(), v.begin() + n);
        const double m = std::accumulate (r.begin(), r.end(), 0.0) / n;
        for (auto& e : r)
            e -= m;
        return r;
    };
    const auto xa = prep (x), ya = prep (y);
    double ex = 0, ey = 0;
    for (int i = 0; i < n; ++i)
    {
        ex += xa[(size_t) i] * xa[(size_t) i];
        ey += ya[(size_t) i] * ya[(size_t) i];
    }
    if (ex <= 0 || ey <= 0)
        return { 0.0, 0.0 };

    const int maxLag = std::min (300, n / 4); // +-3 s
    double best = -1.0;
    int bestLag = 0;
    for (int lag = -maxLag; lag <= maxLag; ++lag)
    {
        double s = 0;
        for (int i = std::max (0, -lag); i < std::min (n, n - lag); ++i)
            s += xa[(size_t) i] * ya[(size_t) (i + lag)];
        if (s > best)
        {
            best = s;
            bestLag = lag;
        }
    }
    return { best / std::sqrt (ex * ey), bestLag * 10.0 };
}

//==============================================================================
juce::Result analyseJointly (const FileStats& src, const FileStats& tgt, double lagMs,
                             FileStats& srcOut, FileStats& tgtOut, const ProgressFn& progress)
{
    if (src.activity.empty() || tgt.activity.empty() || src.fullPath.isEmpty() || tgt.fullPath.isEmpty())
        return juce::Result::fail ("voice activity not available");

    // joint mask in each file's own 10 ms time base (positive lag = target later)
    const int lag = (int) std::lround (lagMs / 10.0);
    const auto nS = src.activity.size(), nT = tgt.activity.size();
    std::vector<uint8_t> jointS (nS, 0), jointT (nT, 0);
    for (size_t i = 0; i < nS; ++i)
    {
        const auto j = (juce::int64) i + lag;
        if (j >= 0 && j < (juce::int64) nT && src.activity[i] != 0 && tgt.activity[(size_t) j] != 0)
            jointS[i] = jointT[(size_t) j] = 1;
    }

    // the later file is analysed from the moment the earlier one starts, so frames line up in time
    auto reanalyse = [&progress] (const FileStats& own, const std::vector<uint8_t>& joint, int skipFrames,
                                  FileStats& out, float p0, float p1) -> juce::Result
    {
        auto sub = [&] (float p) { return ! progress || progress (p0 + (p1 - p0) * p); };
        MonoFile m;
        auto r = readMono (juce::File (own.fullPath), m, sub);
        if (r.failed())
            return r;
        if (m.sampleRate != own.sampleRate || std::abs (m.durationSec - own.durationSec) > 1e-6)
            return juce::Result::fail (own.fileName + " has changed on disk");

        const auto skip = (size_t) skipFrames * (size_t) envelopeHop (m.sampleRate);
        if (skip >= m.samples.size())
            return juce::Result::fail ("recordings do not overlap");
        const std::vector<uint8_t> act (joint.begin() + (std::ptrdiff_t) std::min ((size_t) skipFrames, joint.size()), joint.end());

        FileStats s;
        r = analyseSignal (m.samples.data() + skip, (int) (m.samples.size() - skip), m.sampleRate, s,
                           [&] (float p) { return sub (0.2f + 0.8f * p); }, &act);
        if (r.failed())
            return r;

        out = own; // metadata, envelope and own activity stay those of the whole file
        out.speech       = std::move (s.speech);
        out.noise        = std::move (s.noise);
        out.meanSqrtBand = std::move (s.meanSqrtBand);
        out.meanBand     = std::move (s.meanBand);
        out.activeSec    = s.activeSec;
        return juce::Result::ok();
    };

    FileStats a, b;
    auto r = reanalyse (src, jointS, lag < 0 ? -lag : 0, a, 0.0f, 0.5f);
    if (r.failed())
        return r;
    r = reanalyse (tgt, jointT, lag > 0 ? lag : 0, b, 0.5f, 1.0f);
    if (r.failed())
        return r;
    srcOut = std::move (a);
    tgtOut = std::move (b);
    return juce::Result::ok();
}

//==============================================================================
Curve computeCurve (const FileStats& src, const FileStats& tgt, const Settings& st)
{
    Curve c;
    if (! src.isValid() || ! tgt.isValid())
        return c;

    const auto& g = grid();
    const auto N = g.size();
    const int k = std::clamp (st.smoothing, 0, kNumSmoothings - 1);
    const auto& Ss = src.speech[(size_t) k];
    const auto& St = tgt.speech[(size_t) k];
    const auto& Ns = src.noise[(size_t) k];
    const auto& Nt = tgt.noise[(size_t) k];

    c.analysisMaxHz = std::min (src.maxValidHz(), tgt.maxValidHz());
    const double hiLimit = std::min (st.highHz, 0.95 * c.analysisMaxHz);
    const double loLimit = std::max (st.lowHz, kGridMinHz);

    std::vector<double> raw (N, 0.0);
    std::vector<uint8_t> ok (N, 0);
    c.srcSpeechDb.assign (N, -200.0f);
    c.tgtSpeechDb.assign (N, -200.0f);

    for (size_t i = 0; i < N; ++i)
    {
        if (g[i] > c.analysisMaxHz)
            continue;
        if (Ss[i] <= 0 || St[i] <= 0 || src.meanSqrtBand[i] <= 0 || tgt.meanSqrtBand[i] <= 0)
            continue;

        c.srcSpeechDb[i] = (float) (10.0 * std::log10 (Ss[i]));
        c.tgtSpeechDb[i] = (float) (10.0 * std::log10 (St[i]));

        // power-domain ratio at full resolution ...
        double r = 10.0 * std::log10 ((double) St[i] / Ss[i]);
        // ... corrected towards an amplitude-domain (loudness-like) average, which weighs
        // quiet and loud passages more evenly (smooth, ~1 ERB resolution)
        r += 20.0 * std::log10 ((double) tgt.meanSqrtBand[i] / src.meanSqrtBand[i])
           - 10.0 * std::log10 ((double) tgt.meanBand[i] / src.meanBand[i]);
        raw[i] = r;

        const double snrS = Ns[i] > 0 ? 10.0 * std::log10 ((double) Ss[i] / Ns[i]) : 100.0;
        const double snrT = Nt[i] > 0 ? 10.0 * std::log10 ((double) St[i] / Nt[i]) : 100.0;
        ok[i] = (std::min (snrS, snrT) >= 3.0 && g[i] >= loLimit && g[i] <= hiLimit) ? 1 : 0;
    }

    std::vector<int> idx;
    for (size_t i = 0; i < N; ++i)
        if (ok[i])
            idx.push_back ((int) i);
    if (idx.empty())
        return c;

    // outside the reliable range: hold the nearest reliable value
    std::vector<double> cv (N);
    for (size_t i = 0; i < N; ++i)
    {
        if (ok[i])
        {
            cv[i] = raw[i];
            continue;
        }
        auto it = std::lower_bound (idx.begin(), idx.end(), (int) i);
        int right = it == idx.end() ? idx.back() : *it;
        int left = it == idx.begin() ? idx.front() : *(it - 1);
        const int pick = std::abs (left - (int) i) < std::abs (right - (int) i) ? left : right;
        cv[(size_t) i] = raw[(size_t) pick];
    }

    for (size_t i = 0; i < N; ++i)
    {
        // subsonic taper: fade the correction out below lowHz over one octave
        const double t = std::clamp (std::log2 (g[i] / (loLimit / 2.0)), 0.0, 1.0);
        double w = 0.5 - 0.5 * std::cos (kPi * t);
        // above what the files contain (relevant at higher host sample rates): there is nothing to
        // match there, so fade the correction out within a third of an octave
        if (g[i] > c.analysisMaxHz)
        {
            const double u = std::clamp (3.0 * std::log2 (g[i] / c.analysisMaxHz), 0.0, 1.0);
            w *= 0.5 + 0.5 * std::cos (kPi * u);
        }
        cv[i] *= w;
    }

    // broadband level difference (speech weighted, 100 Hz - 8 kHz, linear-frequency integration)
    {
        double ps = 0, pt = 0, pc = 0;
        for (size_t i = 0; i < N; ++i)
            if (g[i] >= 100.0 && g[i] <= 8000.0 && g[i] <= c.analysisMaxHz)
            {
                ps += Ss[i] * g[i];
                pt += St[i] * g[i];
                pc += Ss[i] * g[i] * std::pow (10.0, cv[i] / 10.0);
            }
        c.levelDiffDb = ps > 0 && pt > 0 ? 10.0 * std::log10 (pt / ps) : 0.0;
        if (! st.levelMatch && ps > 0 && pc > 0)
        {
            const double gainDb = 10.0 * std::log10 (pc / ps);
            for (auto& v : cv)
                v -= gainDb;
        }
    }

    c.db.resize (N);
    c.reliable = ok;
    for (size_t i = 0; i < N; ++i)
        c.db[i] = (float) std::clamp (cv[i], -st.maxCutDb, st.maxBoostDb);
    c.valid = true;
    return c;
}

double curveAt (const Curve& c, double hz)
{
    const auto& g = grid();
    if (! c.valid || c.db.empty())
        return 0.0;
    if (hz <= g.front())
        return c.db.front();
    if (hz >= g.back())
        return c.db.back();
    const double pos = std::log (hz / kGridMinHz) / std::log (kGridMaxHz / kGridMinHz) * (kGridSize - 1);
    const auto i = (size_t) std::floor (pos);
    const double t = pos - (double) i;
    return c.db[i] * (1.0 - t) + c.db[std::min (i + 1, c.db.size() - 1)] * t;
}

int firLengthFor (double sampleRate)
{
    return nearestPow2 (8192.0 * sampleRate / 48000.0);
}

juce::AudioBuffer<float> identityFir()
{
    juce::AudioBuffer<float> b (1, 1);
    b.setSample (0, 0, 1.0f);
    return b;
}

juce::AudioBuffer<float> designFir (const Curve& curve, double amount, double sr)
{
    if (! curve.valid)
        return identityFir();

    using C = std::complex<float>;
    const int taps = firLengthFor (sr);
    const int nC = taps * 8;
    const int order = (int) std::lround (std::log2 (nC));
    juce::dsp::FFT fft (order);
    std::vector<C> a ((size_t) nC), b ((size_t) nC);

    // ln|H| on the FFT grid (real, even)
    const double ln10over20 = std::log (10.0) / 20.0;
    for (int k = 0; k <= nC / 2; ++k)
    {
        const double hz = (double) k * sr / nC;
        const float v = (float) (amount * curveAt (curve, std::max (hz, kGridMinHz)) * ln10over20);
        a[(size_t) k] = { v, 0.0f };
        if (k > 0 && k < nC / 2)
            a[(size_t) (nC - k)] = { v, 0.0f };
    }
    fft.perform (a.data(), b.data(), true); // real cepstrum (scaled by 1/N)

    // fold the cepstrum -> minimum phase
    std::fill (a.begin(), a.end(), C {});
    a[0] = { b[0].real(), 0.0f };
    for (int n = 1; n < nC / 2; ++n)
        a[(size_t) n] = { 2.0f * b[(size_t) n].real(), 0.0f };
    a[(size_t) (nC / 2)] = { b[(size_t) (nC / 2)].real(), 0.0f };
    fft.perform (a.data(), b.data(), false);
    for (auto& v : b)
        v = std::exp (v);
    fft.perform (b.data(), a.data(), true);

    juce::AudioBuffer<float> h (1, taps);
    auto* p = h.getWritePointer (0);
    for (int i = 0; i < taps; ++i)
        p[i] = a[(size_t) i].real();

    const int fade = std::max (taps / 8, 16);
    for (int i = 0; i < fade; ++i)
        p[taps - fade + i] *= (float) (0.5 * (1.0 + std::cos (kPi * i / fade)));
    return h;
}

} // namespace mm
