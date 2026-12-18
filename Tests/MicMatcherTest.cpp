/*
    Mic Matcher test harness.

      MicMatcherTest selftest [plugin.vst3]
          Self-contained end-to-end test with synthetic recordings (no audio files needed):
          a speech-like signal is "recorded" through a known mic response, and the analysis,
          the filter design and (if given) the built VST3 must reproduce that response.
          Returns non-zero if any check fails. This is what CI runs on every platform.

      MicMatcherTest analyse <source.wav> <target.wav> <outDir>
          Runs the plugin's analysis engine, writes curve.csv, ir_48000.wav and
          state.bin (a plugin state containing the analysis).

      MicMatcherTest host <plugin.vst3> <state> <in.wav> <out.wav> [blockSize|random] [stereo] [ParamName=value ...]
          Loads the built VST3 like a DAW would, restores the state, renders
          <in.wav> through it and writes the result (32-bit float). Then checks
          that a second instance restored from the saved state sounds identical.
          <state> is a state.bin, a plain XML state (.xml) or the Standalone
          app's settings file (.settings).
*/
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_events/juce_events.h>

#include "../Source/MatchEngine.h"

#include <cmath>
#include <complex>
#include <iostream>
#include <tuple>
#include <vector>

namespace
{
    int fail (const juce::String& msg)
    {
        std::cerr << "ERROR: " << msg << std::endl;
        return 1;
    }

    bool readWav (const juce::File& f, juce::AudioBuffer<float>& out, double& sr)
    {
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (f));
        if (r == nullptr)
            return false;
        sr = r->sampleRate;
        out.setSize ((int) r->numChannels, (int) r->lengthInSamples);
        return r->read (&out, 0, (int) r->lengthInSamples, 0, true, true);
    }

    bool writeWav (const juce::File& f, const juce::AudioBuffer<float>& b, double sr)
    {
        f.deleteFile();
        std::unique_ptr<juce::OutputStream> os (f.createOutputStream().release());
        if (os == nullptr)
            return false;
        juce::WavAudioFormat wav;
        auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions {}
                                              .withSampleRate (sr)
                                              .withNumChannels (b.getNumChannels())
                                              .withBitsPerSample (32)
                                              .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
        return w != nullptr && w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    }

    /** A plugin state in the format the processor writes (analysis of both files). */
    juce::MemoryBlock makeState (const mm::FileStats& a, const mm::FileStats& b, const juce::String& info)
    {
        juce::ValueTree root ("MicMatcherState");
        juce::ValueTree data ("MatchData");
        data.setProperty ("source", a.serialise().toBase64Encoding(), nullptr);
        data.setProperty ("target", b.serialise().toBase64Encoding(), nullptr);
        data.setProperty ("pairInfo", info, nullptr);
        root.appendChild (data, nullptr);
        juce::MemoryBlock mb;
        juce::AudioProcessor::copyXmlToBinary (*root.createXml(), mb);
        return mb;
    }

    /** Analyses a pair the way the plugin does (joint analysis for simultaneous recordings). */
    juce::Result analysePair (const juce::File& src, const juce::File& tgt, mm::FileStats& a, mm::FileStats& b,
                              double& corr, double& lagMs, bool verbose)
    {
        auto r = mm::analyseFile (src, a);
        if (r.failed())
            return r;
        r = mm::analyseFile (tgt, b);
        if (r.failed())
            return r;
        std::tie (corr, lagMs) = mm::envelopeCorrelation (a, b);
        if (verbose)
            std::cout << "envelope correlation " << corr << " lag " << lagMs << " ms" << std::endl;
        if (corr <= mm::kSimultaneousCorrelation)
            return juce::Result::ok();

        mm::FileStats ja, jb;
        r = mm::analyseJointly (a, b, lagMs, ja, jb);
        if (r.failed())
            return juce::Result::fail ("joint analysis: " + r.getErrorMessage());
        a = std::move (ja);
        b = std::move (jb);
        return juce::Result::ok();
    }

    int analyse (const juce::File& src, const juce::File& tgt, const juce::File& outDir)
    {
        outDir.createDirectory();
        mm::FileStats a, b;
        double corr = 0, lag = 0;
        auto t0 = juce::Time::getMillisecondCounterHiRes();
        auto r = analysePair (src, tgt, a, b, corr, lag, true);
        if (r.failed())
            return fail (r.getErrorMessage());
        auto t1 = juce::Time::getMillisecondCounterHiRes();
        std::cout << "analysis " << (t1 - t0) << " ms, "
                  << (corr > mm::kSimultaneousCorrelation ? "simultaneous: joint analysis" : "separate takes: each file on its own") << std::endl;
        std::cout << "source voice " << a.activeSec << " s of " << a.durationSec << " s, peak " << a.peakDb << " dB" << std::endl;
        std::cout << "target voice " << b.activeSec << " s of " << b.durationSec << " s, peak " << b.peakDb << " dB" << std::endl;

        const auto curve = mm::computeCurve (a, b, mm::Settings {});
        if (! curve.valid)
            return fail ("curve invalid");
        std::cout << "level difference (target - source) " << curve.levelDiffDb << " dB" << std::endl;

        juce::String csv ("hz,db,reliable\n");
        for (size_t i = 0; i < mm::grid().size(); ++i)
            csv << juce::String (mm::grid()[i], 4) << "," << juce::String (curve.db[i], 5) << "," << (int) curve.reliable[i] << "\n";
        outDir.getChildFile ("curve.csv").replaceWithText (csv);

        auto t3 = juce::Time::getMillisecondCounterHiRes();
        auto ir = mm::designFir (curve, 1.0, 48000.0);
        auto t4 = juce::Time::getMillisecondCounterHiRes();
        std::cout << "FIR design (48 kHz, " << ir.getNumSamples() << " taps): " << (t4 - t3) << " ms" << std::endl;
        writeWav (outDir.getChildFile ("ir_48000.wav"), ir, 48000.0);

        const auto state = makeState (a, b, "created by MicMatcherTest");
        outDir.getChildFile ("state.bin").replaceWithData (state.getData(), state.getSize());
        std::cout << "wrote curve.csv, ir_48000.wav, state.bin to " << outDir.getFullPathName() << std::endl;
        return 0;
    }

    //==============================================================================
    // Plugin hosting
    struct Rendered
    {
        juce::AudioBuffer<float> audio;
        double totalMs = 0, worstMs = 0;
        int latency = -1;
    };

    bool forceStereo = false;

    std::unique_ptr<juce::AudioPluginInstance> makeInstance (juce::AudioPluginFormatManager& fm, const juce::PluginDescription& desc,
                                                             double sr, int maxBlock)
    {
        juce::String err;
        auto plugin = fm.createPluginInstance (desc, sr, maxBlock, err);
        if (plugin == nullptr)
        {
            std::cerr << "cannot instantiate: " << err << std::endl;
            return nullptr;
        }
        // try mono in/out, fall back to stereo
        auto layout = plugin->getBusesLayout();
        layout.inputBuses.getReference (0) = juce::AudioChannelSet::mono();
        layout.outputBuses.getReference (0) = juce::AudioChannelSet::mono();
        if (forceStereo || ! plugin->setBusesLayout (layout))
        {
            layout.inputBuses.getReference (0) = juce::AudioChannelSet::stereo();
            layout.outputBuses.getReference (0) = juce::AudioChannelSet::stereo();
            plugin->setBusesLayout (layout);
        }
        return plugin;
    }

    /** Restores a raw plugin state, wrapped the way JUCE's VST3 host expects it. */
    void restoreState (juce::AudioPluginInstance& plugin, const juce::MemoryBlock& state)
    {
        juce::XmlElement vst3State ("VST3PluginState");
        vst3State.createNewChildElement ("IComponent")->addTextElement (state.toBase64Encoding());
        juce::MemoryBlock wrapped;
        juce::AudioProcessor::copyXmlToBinary (vst3State, wrapped);
        plugin.setStateInformation (wrapped.getData(), (int) wrapped.getSize());
    }

    Rendered render (juce::AudioPluginInstance& plugin, const juce::AudioBuffer<float>& input, int numSamples, double sr,
                     int maxBlock, bool randomBlocks)
    {
        Rendered r;
        plugin.setRateAndBufferSizeDetails (sr, maxBlock);
        plugin.prepareToPlay (sr, maxBlock);
        r.latency = plugin.getLatencySamples();
        const int numCh = juce::jmax (plugin.getTotalNumInputChannels(), plugin.getTotalNumOutputChannels());
        r.audio.setSize (1, numSamples);
        juce::AudioBuffer<float> block (numCh, maxBlock);
        juce::MidiBuffer midi;
        juce::Random rng (1234);
        for (int pos = 0; pos < numSamples;)
        {
            const int len = juce::jmin (numSamples - pos, randomBlocks ? 1 + rng.nextInt (maxBlock) : maxBlock);
            for (int ch = 0; ch < numCh; ++ch)
                block.copyFrom (ch, 0, input, juce::jmin (ch, input.getNumChannels() - 1), pos, len);
            juce::AudioBuffer<float> view (block.getArrayOfWritePointers(), numCh, len);
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            plugin.processBlock (view, midi);
            const auto dt = juce::Time::getMillisecondCounterHiRes() - t0;
            r.worstMs = juce::jmax (r.worstMs, dt);
            r.totalMs += dt;
            r.audio.copyFrom (0, pos, view, 0, 0, len);
            pos += len;
        }
        plugin.releaseResources();
        return r;
    }

    /** Saves the plugin's state, restores it into a fresh instance and returns the largest
        output difference over the first (up to) 10 s. Negative if the second instance fails. */
    float roundTripDifference (juce::AudioPluginFormatManager& fm, const juce::PluginDescription& desc,
                               std::unique_ptr<juce::AudioPluginInstance>& plugin, const Rendered& first,
                               const juce::AudioBuffer<float>& input, double sr, int maxBlock, bool randomBlocks,
                               size_t& stateBytes)
    {
        juce::MemoryBlock saved;
        plugin->getStateInformation (saved);
        stateBytes = saved.getSize();
        plugin.reset();
        auto second = makeInstance (fm, desc, sr, maxBlock);
        if (second == nullptr)
            return -1.0f;
        second->setStateInformation (saved.getData(), (int) saved.getSize());
        const int m = juce::jmin (first.audio.getNumSamples(), (int) (sr * 10.0));
        auto r2 = render (*second, input, m, sr, maxBlock, randomBlocks);
        float maxDiff = 0;
        for (int i = 0; i < m; ++i)
            maxDiff = juce::jmax (maxDiff, std::abs (r2.audio.getSample (0, i) - first.audio.getSample (0, i)));
        return maxDiff;
    }

    bool findPlugin (juce::AudioPluginFormatManager& fm, const juce::File& pluginFile, juce::PluginDescription& desc)
    {
        fm.addFormat (std::make_unique<juce::VST3PluginFormat>());
        juce::OwnedArray<juce::PluginDescription> types;
        fm.getFormat (0)->findAllTypesForFile (types, pluginFile.getFullPathName());
        if (types.isEmpty())
            return false;
        desc = *types[0];
        return true;
    }

    int host (const juce::File& pluginFile, const juce::File& stateFile, const juce::File& in, const juce::File& out,
              const juce::String& blockArg, const juce::StringArray& paramArgs)
    {
        juce::AudioPluginFormatManager fm;
        juce::PluginDescription desc;
        if (! findPlugin (fm, pluginFile, desc))
            return fail ("no plugin found in " + pluginFile.getFullPathName());

        juce::AudioBuffer<float> input;
        double sr = 0;
        if (! readWav (in, input, sr))
            return fail ("cannot read " + in.getFullPathName());

        const bool randomBlocks = blockArg == "random";
        const int maxBlock = randomBlocks ? 1024 : juce::jmax (1, blockArg.getIntValue());

        auto plugin = makeInstance (fm, desc, sr, maxBlock);
        if (plugin == nullptr)
            return 1;
        std::cout << "loaded " << plugin->getName() << ", channels "
                  << juce::jmax (plugin->getTotalNumInputChannels(), plugin->getTotalNumOutputChannels()) << std::endl;

        if (stateFile.existsAsFile())
        {
            juce::MemoryBlock state;
            if (stateFile.hasFileExtension ("xml"))
            {
                // plain XML state (any JUCE plugin that stores its state with copyXmlToBinary)
                const auto xml = juce::XmlDocument::parse (stateFile);
                if (xml == nullptr)
                    return fail ("cannot parse " + stateFile.getFullPathName());
                juce::AudioProcessor::copyXmlToBinary (*xml, state);
            }
            else if (stateFile.hasFileExtension ("settings"))
            {
                // state saved by the Standalone app on exit (filterState in its settings file)
                const auto xml = juce::XmlDocument::parse (stateFile);
                const auto* v = xml != nullptr ? xml->getChildByAttribute ("name", "filterState") : nullptr;
                if (v == nullptr || ! state.fromBase64Encoding (v->getStringAttribute ("val")))
                    return fail ("no plugin state in " + stateFile.getFullPathName());
            }
            else
            {
                stateFile.loadFileAsData (state);
            }
            restoreState (*plugin, state);
        }

        // parameter overrides: name=text
        for (auto& a : paramArgs)
        {
            const auto id = a.upToFirstOccurrenceOf ("=", false, false), text = a.fromFirstOccurrenceOf ("=", false, false);
            bool found = false;
            for (auto* p : plugin->getParameters())
                if (p->getName (100).removeCharacters (" ").equalsIgnoreCase (id))
                {
                    p->setValueNotifyingHost (p->getValueForText (text));
                    std::cout << "param " << id << " = " << p->getCurrentValueAsText() << std::endl;
                    found = true;
                }
            if (! found)
                return fail ("unknown parameter " + id);
        }

        const int n = input.getNumSamples();
        auto r = render (*plugin, input, n, sr, maxBlock, randomBlocks);
        std::cout << "reported latency " << r.latency << " samples" << std::endl;
        std::cout << "processed " << n / sr << " s audio in " << r.totalMs << " ms (" << (r.totalMs / 1000.0) / (n / sr) * 100.0
                  << " % CPU of one core), worst block " << r.worstMs << " ms" << std::endl;
        if (! writeWav (out, r.audio, sr))
            return fail ("cannot write " + out.getFullPathName());
        std::cout << "wrote " << out.getFullPathName() << std::endl;

        size_t bytes = 0;
        const float maxDiff = roundTripDifference (fm, desc, plugin, r, input, sr, maxBlock, randomBlocks, bytes);
        if (maxDiff < 0)
            return 1;
        std::cout << "state round trip (" << bytes << " bytes): max difference " << maxDiff
                  << (maxDiff < 1e-5f ? "  OK" : "  MISMATCH") << std::endl;
        return maxDiff < 1e-5f ? 0 : 1;
    }

    //==============================================================================
    // Self-test with synthetic recordings
    namespace synth
    {
        constexpr double pi = juce::MathConstants<double>::pi;

        /** RBJ cookbook biquad in double precision. */
        struct Biquad
        {
            enum Type { highPass, peak, lowShelf, highShelf };
            double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;

            static Biquad make (Type type, double f0, double q, double gainDb, double sr)
            {
                const double w = 2 * pi * f0 / sr, c = std::cos (w), al = std::sin (w) / (2 * q);
                const double A = std::pow (10.0, gainDb / 40.0), s = 2 * std::sqrt (A) * al;
                double B0 = 1, B1 = 0, B2 = 0, A0 = 1, A1 = 0, A2 = 0;
                switch (type)
                {
                    case highPass:  B0 = (1 + c) / 2; B1 = -(1 + c); B2 = (1 + c) / 2; A0 = 1 + al; A1 = -2 * c; A2 = 1 - al; break;
                    case peak:      B0 = 1 + al * A; B1 = -2 * c; B2 = 1 - al * A; A0 = 1 + al / A; A1 = -2 * c; A2 = 1 - al / A; break;
                    case lowShelf:  B0 = A * ((A + 1) - (A - 1) * c + s); B1 = 2 * A * ((A - 1) - (A + 1) * c);
                                    B2 = A * ((A + 1) - (A - 1) * c - s); A0 = (A + 1) + (A - 1) * c + s;
                                    A1 = -2 * ((A - 1) + (A + 1) * c);    A2 = (A + 1) + (A - 1) * c - s; break;
                    case highShelf: B0 = A * ((A + 1) + (A - 1) * c + s); B1 = -2 * A * ((A - 1) + (A + 1) * c);
                                    B2 = A * ((A + 1) + (A - 1) * c - s); A0 = (A + 1) - (A - 1) * c + s;
                                    A1 = 2 * ((A - 1) - (A + 1) * c);     A2 = (A + 1) - (A - 1) * c - s; break;
                }
                Biquad b;
                b.b0 = B0 / A0; b.b1 = B1 / A0; b.b2 = B2 / A0; b.a1 = A1 / A0; b.a2 = A2 / A0;
                return b;
            }

            double process (double x) noexcept
            {
                const double y = b0 * x + z1;
                z1 = b1 * x - a1 * y + z2;
                z2 = b2 * x - a2 * y;
                return y;
            }

            double responseDb (double f, double sr) const
            {
                const std::complex<double> e1 = std::polar (1.0, -2 * pi * f / sr), e2 = e1 * e1;
                return 20 * std::log10 (std::abs ((b0 + b1 * e1 + b2 * e2) / (1.0 + a1 * e1 + a2 * e2)));
            }
        };

        /** A "microphone": a filter chain plus a broadband gain. */
        struct Mic
        {
            std::vector<Biquad> chain;
            double gainDb = 0;

            double responseDb (double f, double sr) const
            {
                double d = gainDb;
                for (auto& b : chain)
                    d += b.responseDb (f, sr);
                return d;
            }

            std::vector<float> apply (const std::vector<float>& x) const
            {
                auto c = chain;
                const double g = juce::Decibels::decibelsToGain (gainDb);
                std::vector<float> y (x.size());
                for (size_t i = 0; i < x.size(); ++i)
                {
                    double v = x[i];
                    for (auto& b : c)
                        v = b.process (v);
                    y[i] = (float) (v * g);
                }
                return y;
            }
        };

        /** Noise shaped like a voice, in syllables of random length and level. With pauses it
            speaks in phrases separated by silence; without, syllables run into each other. */
        std::vector<float> voice (double sr, double seconds, int seed, bool pauses)
        {
            juce::Random rng (seed);
            const int n = (int) (sr * seconds);
            std::vector<double> env ((size_t) n, 0.0);
            int pos = 0;
            double phraseLeft = 1.5 + 2.5 * rng.nextDouble();
            while (pos < n)
            {
                if (pauses && phraseLeft <= 0)
                {
                    pos += (int) (sr * (0.3 + 0.5 * rng.nextDouble()));
                    phraseLeft = 1.5 + 2.5 * rng.nextDouble();
                    continue;
                }
                const double dur = 0.12 + 0.18 * rng.nextDouble();
                const int len = (int) (sr * dur);
                const double level = juce::Decibels::decibelsToGain (-12.0 * rng.nextDouble());
                for (int i = 0; i < len && pos + i < n; ++i)
                {
                    const double s = std::sin (pi * i / len);
                    env[(size_t) (pos + i)] = level * (0.15 + 0.85 * s * s);
                }
                pos += len;
                phraseLeft -= dur;
            }

            // voice-like colouring: rumble removed, formant regions, softer top end
            const Mic colour { { Biquad::make (Biquad::highPass, 90, 0.7, 0, sr),
                                 Biquad::make (Biquad::peak, 500, 1.0, 6, sr),
                                 Biquad::make (Biquad::peak, 2500, 1.5, 4, sr),
                                 Biquad::make (Biquad::highShelf, 3000, 0.7, -15, sr) }, 0.0 };
            std::vector<float> x ((size_t) n);
            for (int i = 0; i < n; ++i)
                x[(size_t) i] = (float) ((rng.nextDouble() * 2 - 1) * env[(size_t) i]);
            x = colour.apply (x);

            double sum = 0;
            for (auto v : x)
                sum += (double) v * v;
            const auto g = (float) (juce::Decibels::decibelsToGain (-24.0) / std::sqrt (sum / n + 1e-30));
            for (auto& v : x)
                v *= g;
            return x;
        }

        void addNoise (std::vector<float>& x, double rmsDb, int seed)
        {
            juce::Random rng (seed);
            const double a = juce::Decibels::decibelsToGain (rmsDb) * std::sqrt (3.0); // uniform noise: rms = a / sqrt(3)
            for (auto& v : x)
                v += (float) ((rng.nextDouble() * 2 - 1) * a);
        }

        juce::AudioBuffer<float> toBuffer (const std::vector<float>& x)
        {
            juce::AudioBuffer<float> b (1, (int) x.size());
            std::copy (x.begin(), x.end(), b.getWritePointer (0));
            return b;
        }

        std::vector<double> logFreqs (double lo, double hi, int num)
        {
            std::vector<double> f ((size_t) num);
            for (int i = 0; i < num; ++i)
                f[(size_t) i] = lo * std::pow (hi / lo, (double) i / (num - 1));
            return f;
        }

        /** Third-octave band levels (dB) over the whole signal, Welch averaged. */
        std::vector<double> thirdOctaves (const float* x, int n, double sr, const std::vector<double>& centres)
        {
            constexpr int order = 13, size = 1 << order;
            juce::dsp::FFT fft (order);
            std::vector<float> buf ((size_t) size * 2), w ((size_t) size);
            for (int i = 0; i < size; ++i)
                w[(size_t) i] = (float) (0.5 - 0.5 * std::cos (2 * pi * i / size));
            std::vector<double> psd ((size_t) size / 2 + 1, 0.0);
            for (int start = 0; start + size <= n; start += size / 2)
            {
                std::fill (buf.begin(), buf.end(), 0.0f);
                for (int i = 0; i < size; ++i)
                    buf[(size_t) i] = x[start + i] * w[(size_t) i];
                fft.performFrequencyOnlyForwardTransform (buf.data());
                for (size_t k = 0; k < psd.size(); ++k)
                    psd[k] += (double) buf[k] * buf[k];
            }
            std::vector<double> out;
            for (double fc : centres)
            {
                const int k0 = (int) std::ceil (fc * std::pow (2.0, -1.0 / 6) * size / sr);
                const int k1 = (int) std::floor (fc * std::pow (2.0, 1.0 / 6) * size / sr);
                double s = 0;
                for (int k = k0; k <= k1; ++k)
                    s += psd[(size_t) k];
                out.push_back (10 * std::log10 (s + 1e-30));
            }
            return out;
        }

        /** Compares the correction curve with the true mic difference over [lo, hi]:
            the largest error, and the same with the average (broadband level) error removed. */
        struct CurveError { double max = 0, worstHz = 0, level = 0, shapeMax = 0; };

        CurveError curveError (const mm::Curve& c, const Mic& truth, double sr, double lo, double hi)
        {
            CurveError r;
            const auto f = logFreqs (lo, hi, 300);
            std::vector<double> e;
            for (double hz : f)
                e.push_back (mm::curveAt (c, hz) - truth.responseDb (hz, sr));
            for (auto v : e)
                r.level += v / (double) e.size();
            for (size_t i = 0; i < e.size(); ++i)
            {
                if (std::abs (e[i]) > r.max)
                {
                    r.max = std::abs (e[i]);
                    r.worstHz = f[i];
                }
                r.shapeMax = std::max (r.shapeMax, std::abs (e[i] - r.level));
            }
            return r;
        }
    } // namespace synth

    struct Checks
    {
        int failed = 0;

        void check (const juce::String& name, bool ok, const juce::String& detail)
        {
            std::cout << (ok ? "  PASS  " : "  FAIL  ") << name << ": " << detail << std::endl;
            failed += ok ? 0 : 1;
        }
    };

    int selftest (const juce::File& pluginFile)
    {
        using namespace synth;
        constexpr double sr = 48000.0;
        Checks t;

        auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                       .getNonexistentChildFile ("MicMatcherSelftest", "", false);
        dir.createDirectory();
        auto write = [&] (const juce::String& name, const std::vector<float>& x)
        {
            auto f = dir.getChildFile (name);
            if (! writeWav (f, toBuffer (x), sr))
                t.check ("write " + name, false, f.getFullPathName());
            return f;
        };
        auto finish = [&]
        {
            dir.deleteRecursively();
            std::cout << (t.failed == 0 ? juce::String ("All checks passed.") : juce::String (t.failed) + " check(s) FAILED.") << std::endl;
            return t.failed == 0 ? 0 : 1;
        };
        auto range = [] (double lo, double hi) { return juce::String (lo, 0) + " Hz - " + juce::String (hi / 1000.0, 0) + " kHz"; };

        // the "mic difference" both scenarios must recover
        const Mic mic { { Biquad::make (Biquad::lowShelf, 180, 0.7, -5, sr),
                          Biquad::make (Biquad::peak, 2500, 1.0, 4, sr),
                          Biquad::make (Biquad::peak, 6000, 2.0, -3, sr),
                          Biquad::make (Biquad::highShelf, 10000, 0.7, 6, sr) }, -2.0 };

        //------------------------------------------------------------------ 1. simultaneous recording
        std::cout << "1. Simultaneous recording, speech with pauses (30 s)" << std::endl;
        const auto v1 = voice (sr, 30.0, 1, true);
        auto src1 = v1, tgt1 = mic.apply (v1);
        addNoise (src1, -85, 101);
        addNoise (tgt1, -80, 102);

        mm::FileStats a1, b1;
        double corr = 0, lag = 0;
        auto r = analysePair (write ("source1.wav", src1), write ("target1.wav", tgt1), a1, b1, corr, lag, false);
        t.check ("analysis", r.wasOk(), r.wasOk() ? juce::String ("ok") : r.getErrorMessage());
        if (r.failed())
            return finish();
        t.check ("detected as simultaneous", corr > mm::kSimultaneousCorrelation && std::abs (lag) < 1.0,
                 "correlation " + juce::String (corr, 3) + ", offset " + juce::String (lag, 0) + " ms");
        const auto curve1 = mm::computeCurve (a1, b1, mm::Settings {});
        auto e1 = curveError (curve1, mic, sr, 100, 12000);
        t.check ("correction = mic difference", e1.max < 0.5,
                 "max error " + juce::String (e1.max, 2) + " dB at " + juce::String (e1.worstHz, 0) + " Hz (" + range (100, 12000) + ", limit 0.5 dB)");

        //------------------------------------------------------------------ 2. separate takes, no pauses
        std::cout << "2. Separate takes of continuous speech without pauses (2 x 40 s)" << std::endl;
        auto src2 = voice (sr, 40.0, 2, false), tgt2 = mic.apply (voice (sr, 40.0, 3, false));
        addNoise (src2, -85, 201);
        addNoise (tgt2, -80, 202);
        mm::FileStats a2, b2;
        r = analysePair (write ("source2.wav", src2), write ("target2.wav", tgt2), a2, b2, corr, lag, false);
        t.check ("analysis", r.wasOk(), r.wasOk() ? juce::String ("ok") : r.getErrorMessage());
        if (r.failed())
            return finish();
        t.check ("detected as separate takes", corr <= mm::kSimultaneousCorrelation, "correlation " + juce::String (corr, 3));
        t.check ("voice found without pauses", a2.activeSec > 20.0 && b2.activeSec > 20.0,
                 "voice " + juce::String (a2.activeSec, 1) + " s / " + juce::String (b2.activeSec, 1) + " s of 40 s (limit 20 s)");
        auto e2 = curveError (mm::computeCurve (a2, b2, mm::Settings {}), mic, sr, 100, 12000);
        t.check ("correction = mic difference", e2.max < 1.5 && std::abs (e2.level) < 0.5,
                 "max error " + juce::String (e2.max, 2) + " dB at " + juce::String (e2.worstHz, 0) + " Hz, level error "
                     + juce::String (e2.level, 2) + " dB (" + range (100, 12000) + ", limits 1.5 / 0.5 dB)");

        //------------------------------------------------------------------ 3. filter design
        std::cout << "3. Minimum-phase filter at different sample rates" << std::endl;
        for (double fs : { 44100.0, 48000.0, 96000.0 })
        {
            const auto ir = mm::designFir (curve1, 1.0, fs);
            constexpr int order = 17, size = 1 << order;
            juce::dsp::FFT fft (order);
            std::vector<float> buf ((size_t) size * 2, 0.0f);
            std::copy (ir.getReadPointer (0), ir.getReadPointer (0) + ir.getNumSamples(), buf.begin());
            fft.performFrequencyOnlyForwardTransform (buf.data());
            auto firDb = [&] (double f) { return 20 * std::log10 ((double) buf[(size_t) std::lround (f * size / fs)] + 1e-12); };
            double worst = 0;
            for (double f : logFreqs (50, 16000, 300))
                worst = std::max (worst, std::abs (firDb (f) - mm::curveAt (curve1, f)));
            juce::String detail = "max deviation " + juce::String (worst, 2) + " dB (" + range (50, 16000) + ", limit 0.5 dB)";
            bool ok = worst < 0.5;
            if (fs > 90000.0)
            {
                // nothing above what the files contain (24 kHz here) may be boosted
                const double ultra = firDb (30000.0);
                detail << ", " << juce::String (ultra, 2) << " dB at 30 kHz (limit 1 dB)";
                ok = ok && std::abs (ultra) < 1.0;
            }
            t.check (juce::String (fs / 1000.0, 1) + " kHz, " + juce::String (ir.getNumSamples()) + " taps", ok, detail);
        }

        //------------------------------------------------------------------ 4. the built plugin
        if (pluginFile != juce::File())
        {
            std::cout << "4. Built plugin hosted like a DAW (" << pluginFile.getFileName() << ")" << std::endl;
            juce::AudioPluginFormatManager fm;
            juce::PluginDescription desc;
            const bool found = findPlugin (fm, pluginFile, desc);
            t.check ("plugin loads", found, pluginFile.getFullPathName());
            if (found)
            {
                constexpr int maxBlock = 1024;
                auto plugin = makeInstance (fm, desc, sr, maxBlock);
                t.check ("instance created", plugin != nullptr, desc.name);
                if (plugin != nullptr)
                {
                    restoreState (*plugin, makeState (a1, b1, "selftest"));
                    const auto input = toBuffer (src1);
                    const auto out = render (*plugin, input, input.getNumSamples(), sr, maxBlock, true);
                    t.check ("zero latency", out.latency == 0, juce::String (out.latency) + " samples");

                    const auto centres = logFreqs (100, 12000, 22); // third octaves
                    const auto lo = thirdOctaves (out.audio.getReadPointer (0), out.audio.getNumSamples(), sr, centres);
                    const auto lt = thirdOctaves (tgt1.data(), (int) tgt1.size(), sr, centres);
                    double worst = 0, worstHz = 0;
                    for (size_t i = 0; i < centres.size(); ++i)
                        if (std::abs (lo[i] - lt[i]) > worst)
                        {
                            worst = std::abs (lo[i] - lt[i]);
                            worstHz = centres[i];
                        }
                    const double cpu = out.totalMs / 10.0 / (input.getNumSamples() / sr);
                    t.check ("output sounds like the target mic", worst < 0.5,
                             "max third-octave difference " + juce::String (worst, 2) + " dB at " + juce::String (worstHz, 0)
                                 + " Hz (limit 0.5 dB), CPU " + juce::String (cpu, 2) + " % of one core");

                    size_t bytes = 0;
                    const float diff = roundTripDifference (fm, desc, plugin, out, input, sr, maxBlock, true, bytes);
                    t.check ("state save / restore", diff >= 0 && diff < 1e-5f,
                             juce::String ((juce::int64) bytes) + " bytes, max output difference " + juce::String (diff));
                }
            }
        }
        return finish();
    }
} // namespace

int main (int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI init;
    juce::StringArray args;
    for (int i = 1; i < argc; ++i)
        args.add (juce::String::fromUTF8 (argv[i]));

    auto file = [] (const juce::String& p) { return juce::File::getCurrentWorkingDirectory().getChildFile (p); };

    if (args.size() >= 1 && args[0] == "selftest")
        return selftest (args.size() >= 2 ? file (args[1]) : juce::File());
    if (args.size() >= 4 && args[0] == "analyse")
        return analyse (file (args[1]), file (args[2]), file (args[3]));
    if (args.size() >= 5 && args[0] == "host")
    {
        juce::StringArray params;
        for (int i = 6; i < args.size(); ++i)
        {
            if (args[i] == "stereo")
                forceStereo = true;
            else
                params.add (args[i]);
        }
        return host (file (args[1]), file (args[2]), file (args[3]), file (args[4]), args.size() > 5 ? args[5] : juce::String ("512"), params);
    }

    std::cout << "usage:\n"
                 "  MicMatcherTest selftest [plugin.vst3]\n"
                 "  MicMatcherTest analyse <source.wav> <target.wav> <outDir>\n"
                 "  MicMatcherTest host <plugin.vst3> <state> <in.wav> <out.wav> [blockSize|random] [stereo] [ParamName=value ...]\n";
    return 2;
}
