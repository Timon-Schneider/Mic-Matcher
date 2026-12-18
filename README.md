# Mic Matcher

A zero-latency plugin that makes one microphone sound like another, for Windows, macOS and Linux
(VST3, Audio Unit on macOS, plus a Standalone app). You give it a recording of your voice through
each mic. It measures the difference and applies a matching minimum-phase EQ live.

## Download

| | |
|---|---|
| **Windows** 10 or later, 64-bit | [**Download for Windows**](https://github.com/Timon-Schneider/Mic-Matcher/releases/latest/download/MicMatcher-windows-x64.zip) |
| **macOS** 11 or later, Apple Silicon and Intel | [**Download for macOS**](https://github.com/Timon-Schneider/Mic-Matcher/releases/latest/download/MicMatcher-macos-universal.zip) |
| **Linux** 64-bit (Ubuntu 22.04, Debian 12, Fedora 36 or newer) | [**Download for Linux**](https://github.com/Timon-Schneider/Mic-Matcher/releases/latest/download/MicMatcher-linux-x64.tar.gz) |

Older versions: [all releases](https://github.com/Timon-Schneider/Mic-Matcher/releases)

## Install

### Windows

1. Open the downloaded zip file and click **Extract all**.
2. In the extracted folder, copy the folder **Mic Matcher.vst3**.
3. Open File Explorer, paste `C:\Program Files\Common Files\VST3` into its address bar, press Enter,
   and paste the folder there. Allow it when Windows asks for administrator permission.
4. Start your DAW and let it scan for new plugins.

To use Mic Matcher without a DAW, start **Mic Matcher.exe** from the extracted folder. If Windows
says "Windows protected your PC", click **More info**, then **Run anyway**.

### macOS

1. Double-click the downloaded zip file to unpack it (Safari may already have done that).
2. Open **Terminal**: press ⌘ Space, type `Terminal` and press Return.
3. Type `bash ` (with a space after it), drag the file **install.sh** from the unpacked folder into
   the Terminal window, and press Return.
4. Start your DAW and let it scan for new plugins.

This installs the VST3 and Audio Unit plugins and puts the Mic Matcher app into your Applications
folder. Mic Matcher isn't notarised by Apple (that needs a paid developer account), so macOS would
block it if you copied it by hand; the installer tells macOS to allow it.

### Linux

1. Extract the downloaded archive (right-click it, **Extract here**).
2. Right-click in the extracted folder, choose **Open in Terminal**, type `./install.sh` and press Enter.
3. Start your DAW and let it scan for new plugins.

The Standalone app is the file **Mic Matcher** in the extracted folder.

To uninstall, delete `Mic Matcher.vst3` from the VST3 folder again (Windows), or run the installer
with `--uninstall` (macOS, Linux).

## Use

1. **Record the reference material.** Best: put both mics side by side and record them **at the same
   time** on two tracks, 30 s or more of normal speaking (or singing, if that's what you'll use it
   for), without clipping. If you can't record them simultaneously, record the same text, with the
   same delivery and the same distance to each mic. Speech in two separate takes varies a lot (±10 dB
   in places between different 10 s stretches of the same mic), so different content can't be matched
   accurately. The plugin tells you whether your files look like a simultaneous recording, and for
   a simultaneous recording it lines both files up and compares them moment by moment.
2. Insert **Mic Matcher** on the track of the mic that should change.
3. Load (or drag & drop) **1 Source mic** = the mic on that track, and **2 Target mic** = the mic it
   should sound like. Analysis takes about a second, and then the EQ is active.
4. A/B against the target track. The analysis is stored in the DAW project, so you don't need the
   audio files again after reloading.

| Control | Meaning |
|---|---|
| Amount | 0–100 % of the correction (0 % = untouched) |
| Resolution | Frequency detail of the match. 1/12 oct (default) is exact for simultaneous recordings; use 1/6 or 1/3 oct for separate takes or a gentler, more general EQ |
| Max boost | Upper limit for boosts (default +24 dB) |
| Low / High limit | Frequency range that is matched; outside it the correction is held constant (and faded out below the low limit) |
| Level match | On: also matches loudness to the target recording. Off: keeps the source's loudness |
| Output | Make-up gain, e.g. if your live preamp gain differs from the calibration recording |
| Export IR... | Saves the correction as a 48 kHz impulse response (for other convolvers) |
| Bypass | Click-free A/B with the unprocessed signal |

The Standalone app also takes the two files on the command line:
`"Mic Matcher" source.wav target.wav` (on macOS: `"Mic Matcher.app/Contents/MacOS/Mic Matcher" ...`).

## How it works

* **Analysis** (~0.5 s per file for 2 min of audio). Voice is detected on 10 ms frames, so the
  detector also works on continuous speech without pauses. The plugin then computes the long-term
  voice spectrum (0.68 s frames, 1.5 Hz resolution) and the noise-floor spectrum. Both are smoothed
  with fractional-octave smoothing with a 1/4 ERB minimum. All of this is in Hz, so the two files
  may have different sample rates.
* **Simultaneous recordings** are recognised from their speech envelopes, including the time
  offset between them. Both files are then analysed again on time-aligned frames, counting only the
  moments in which *both* contain voice (another ~1 s). Otherwise a few moments that count as voice
  in one file but not the other can shift a short recording by several dB.
* **Curve.** The target/source ratio of the voice spectra, corrected towards an amplitude-domain
  average. That weighs quiet and loud passages more like the ear does. Frequencies where either
  recording has less than 3 dB of signal over its noise floor hold the nearest reliable value
  instead of chasing noise. Below the low limit the correction fades out, so subsonic rumble isn't
  boosted. Above what the recordings contain (e.g. above 24 kHz for 48 kHz files in a 96 kHz
  session) it fades out within a third of an octave.
* **Filter.** A minimum-phase FIR (real-cepstrum method, ~170 ms, 8192 taps at 48 kHz), run through
  JUCE's zero-latency partitioned convolution. Latency is **0 samples**. Minimum phase also matches
  the mics' phase behaviour: on the test recording below, the waveform correlation with the target
  rises from 0.80 to 0.92. Filters are redesigned on a background thread and cross-faded, and are
  designed for whatever sample rate the DAW runs at.

## Results

On a real test recording (a dynamic mic matched to a large-diaphragm condenser, both recorded at the
same time, 105 s of speech). Remaining difference between the plugin's output and the target,
measured on the voice spectrum in auditory (ERB) bands. This was rendered through the built VST3,
not a simulation:

| | 100 Hz–12 kHz max | 50 Hz–16 kHz max | level |
|---|---|---|---|
| Unprocessed | 4.7 dB | 10.9 dB | +1.0 dB |
| Hand-made EQ (made with REW) + gain | 4.6 dB | 4.6 dB | 0 |
| **Mic Matcher** | **0.43 dB** | **0.79 dB** | 0.07 dB |

That is the EQ calculated from the full files and played back on the same files. To see how well
it carries over to new speech, it was also calculated from one part and tested on the rest:

| Calculated from | Tested on | 100 Hz–12 kHz max |
|---|---|---|
| first half (52 s) | second half | 1.35 dB |
| second half (52 s) | first half | 1.01 dB |
| first 20 s | remaining 85 s | 1.71 dB |
| first 10 s | remaining 95 s | 1.80 dB |
| separate takes (different sentences) | full file | 3.99 dB (unprocessed: 4.71 dB) |

Things a static EQ cannot change:
* **Noise floors.** Boosting a dynamic mic's top end (+20 dB above ~15 kHz here) also raises its
  hiss there. If you can hear that in pauses, lower *High limit* or *Max boost*.
* **Position.** The match is only as general as the mic placement. Moving relative to one mic
  (distance → proximity effect, angle → treble) changes that mic's sound. For live use, keep the
  placement you calibrated with.

## Build

Requires CMake 3.22 or later and a C++20 compiler. JUCE 9.0.7 is used from `external/JUCE` if it is
there; otherwise CMake downloads it.

**Windows** (Visual Studio 2019 or later with the C++ workload):

```powershell
cmake -S . -B build
cmake --build build --config Release
```

**macOS** (Xcode command line tools). Add `-DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"` for a
universal binary:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

**Linux** (Debian/Ubuntu package names; other distributions have the same libraries):

```sh
sudo apt install g++ cmake pkg-config libasound2-dev libjack-jackd2-dev libfreetype-dev \
    libfontconfig1-dev libx11-dev libxcomposite-dev libxcursor-dev libxext-dev libxinerama-dev \
    libxrandr-dev libxrender-dev libxi-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

The plugins end up in `build/MicMatcher_artefacts/Release/` (`VST3/`, `AU/`, `Standalone/`).

GitHub Actions builds and tests every push on all three platforms; the packages of each run are under
**Actions → Build → (the run) → Artifacts**.

### Installing your own build

Windows: `tools\install-vst3.ps1` copies the VST3 to `C:\Program Files\Common Files\VST3`,
replacing an older version (it asks for administrator rights). macOS and Linux: `tools/install.sh`
copies the VST3 (and the AU on macOS) to your user's plugin folders. Rescan plugins in your DAW
afterwards.

While developing, run either one once with `-Link` / `--link` instead. That puts a link in the
plugin folder pointing at the build output, so every new build is picked up automatically.
Windows can't replace a plugin while a DAW has it loaded: close the DAW before installing or, with
`-Link`, before building (otherwise the build fails because the file is in use).

## Testing

`MicMatcherTest` (built alongside) has a self-test that needs no recordings. It records a
speech-like signal "through" a known mic response and checks that the analysis recovers that
response (simultaneous recording and separate takes), that the filter matches the curve at 44.1,
48 and 96 kHz, and that the built VST3, hosted like a DAW would, has zero latency, makes the source
sound like the target and restores its state exactly. CI runs it on every platform:

```sh
ctest --test-dir build -C Release --output-on-failure
```

(On a Linux machine without a display, prefix it with `xvfb-run -a`.)

With your own recordings, it runs the engine and hosts the VST3 the same way
(`MicMatcherTest.exe` on Windows):

```sh
build/MicMatcherTest_artefacts/Release/MicMatcherTest analyse source.wav target.wav out
build/MicMatcherTest_artefacts/Release/MicMatcherTest host "build/MicMatcher_artefacts/Release/VST3/Mic Matcher.vst3" out/state.bin source.wav matched.wav random
python tools/compare.py matched.wav target.wav --plot residual.png
```

`host` reports the latency and CPU load, renders with fixed or random block sizes, accepts
parameter overrides (`Amount=50`, `Resolution=1/6`, `stereo`, ...), and checks that a second
instance restored from the saved state produces identical output. Besides `state.bin` it accepts
a state as XML (`.xml`, for other JUCE plugins) or the Standalone app's settings file (`.settings`).
`compare.py` needs numpy and scipy (and matplotlib for `--plot`).

## License

Mic Matcher is free software under the [GNU Affero General Public License v3.0](LICENSE). It is
built on [JUCE](https://juce.com), which is used under the same licence.
