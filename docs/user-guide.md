---
title: Keel user guide
---

Keel is a mastering limiter: loud, transparent masters with a ceiling you can trust, deep control over transients and release, every control explained, and published measurements to back it up.

This guide covers installation, every control and meter, and how to report a bug (see [Reporting bugs](#reporting-bugs)).

## Installing

Keel comes as VST3, Audio Unit (macOS only), CLAP and a standalone app. There is no AAX (Pro Tools) version in this beta, and no VST2.

You need macOS 11 or later (Apple Silicon or Intel), Windows 10 or 11 (32-bit or 64-bit), or Linux (x64 or i686, Ubuntu 22.04 / Debian 12 or newer).

### macOS

1. Open the disk image (`.dmg`), then the `.pkg` installer inside it. The installer is unsigned, so macOS won't open it with a double-click at first:
   - On macOS 15 (Sequoia) or later, double-click it once and click **Done** when macOS refuses. Then go to System Settings > Privacy & Security, scroll down to the message about Keel, click **Open Anyway** and confirm with your password.
   - On macOS 11 to 14, right-click it and choose **Open**, then **Open** again. If macOS still refuses, use **Open Anyway** in System Settings > Privacy & Security as above.
2. Choose **Customise** if you want to leave out any of the Audio Unit, VST3, CLAP, the standalone app or the user guide.

The plug-ins go in `/Library/Audio/Plug-Ins` (`Components`, `VST3` and `CLAP`), the app in `/Applications`, and this guide and third-party licences in `/Library/Application Support/Keel`.

The first time the standalone app uses your audio input, macOS asks whether Keel may use the microphone. Choose **Allow**, or the app hears silence. You can change it later in System Settings > Privacy & Security > Microphone.

If you were sent a plug-in on its own rather than the installer, clear the quarantine flag before loading it, for example:

```sh
xattr -dr com.apple.quarantine /Library/Audio/Plug-Ins/VST3/Keel.vst3
```

### Windows

Run the setup program (`.exe`). It is unsigned, so when Windows warns you, choose **More info > Run anyway**. You can install everything or pick the VST3, CLAP and standalone app.

If Windows instead says **Smart App Control** blocked it, there is no way past that for an unsigned program. Please tell us: this beta can't install on that PC until Keel is signed.

On 64-bit Windows, the installer puts both 64-bit and 32-bit plug-ins in place (`C:\Program Files\Common Files\VST3` and `CLAP`, plus `C:\Program Files (x86)\Common Files\VST3` and `CLAP` for 32-bit hosts or bridges). On 32-bit Windows, it installs the 32-bit set. The standalone app, this guide and the third-party licences go in `C:\Program Files\Keel`, with shortcuts in the Start menu.

Installing a newer build over an older one replaces it cleanly. Any format you leave unticked during a reinstall is removed so hosts don't keep loading an old copy.

### Removing Keel

On Windows, use Settings > Apps > Keel > Uninstall.

On macOS, drag these to the Bin (macOS asks for your password), then run `sudo pkgutil --forget` for each component so the installer forgets them:

- `/Library/Audio/Plug-Ins/Components/Keel.component`
- `/Library/Audio/Plug-Ins/VST3/Keel.vst3`
- `/Library/Audio/Plug-Ins/CLAP/Keel.clap`
- `/Applications/Keel.app`
- `/Library/Application Support/Keel`

```sh
for p in au vst3 clap app docs; do sudo pkgutil --forget com.keel.keel.$p; done
```

Your own presets are left where they are (see [Presets](#presets)); delete their folder too if you don't want them.

### Finding it in your host

If Keel doesn't appear, rescan plug-ins in your host. Logic Pro lists it under **Audio Units > Keel**.

## First look

The window is arranged into five areas:

- **Top bar**: what you hear (**Output**, **Compare**, **Delta**), **Streaming Preview** (Off, −14 LUFS, −16 LUFS, Custom), **Undo** and **Redo**, and the **A** and **B** settings (see [Undo, A and B](#undo-a-and-b)).
- **Main controls**: **Input**, **Ceiling**, **Aim**, **Style**, **True Peak** (with its grid and **Tight**), **Fine Peaks**, **Oversampling**, **DC Filter**, **Dither**, and the three macros (**Punch / Density**, **Low-end Stability**, **Edge**).
- **Meters**: ten seconds of gain-reduction history; Momentary, Short-term and Integrated loudness, Loudness Range, True Peak, current gain reduction, input Short-term loudness, **Gained** and **Distortion**, with **Delivery Check** and the exact **Latency** reported to your host beneath them. The meters always show the real master, whatever listening mode is chosen.
- **Advanced panel**: opens beneath the main controls to expose every detailed parameter (Timing, Clipper, Low End, Detection and Stereo, Key). When a macro moves a control, a gold arc runs from the control's own setting to where it now sits.
- **Help bar**: along the bottom, showing a one-line explanation of whatever control the pointer is over.

To resize the window, drag its bottom-right corner (or its edge, where your host allows it), from 75 % to 200 %. The size is kept with the session.

## Styles

A **Style** is a starting point that sets the timing, low-end, detection, stereo and clipper controls and returns the three macros to 0 %. Input, Ceiling, Lookahead, True Peak, Tight, Fine Peaks, DC Filter, Oversampling, Exact Clip, Key Input, Key Gain, Key Low End, Steady Link, Aim, Dither and Listening are left alone. As soon as any style parameter differs, the box reads **Custom**.

| Style | What it does |
|---|---|
| **Clear** | Transparent: catches peaks and otherwise stays out of the way. |
| **Dense** | Loud and even: a slow ride does much of the work, so the level stays up between hits. |
| **Punch** | Lets drums hit: a short attack and slow release keep transients standing out. |
| **Steady Bass** | For heavy low end: bass never pumps or distorts, and stays centred. |
| **Forward** | Brighter and more upfront: an anti-aliased clipper takes half of the peaks. |
| **Wide** | Keeps a wide mix wide: channels limit more independently while bass stays linked. |
| **Rounded** | For drum-led mixes: a soft anti-aliased clipper rounds off the hits so the gain barely moves (sustained peaks get rounded too). |

Sessions save parameter values rather than style names, so saved mixes load and sound identical in future versions.

## Controls

Double-click any knob or value bar to return it to its default, or click its readout to type a number directly.

### Main and macros

| Control | What it does | Range | Default |
|---|---|---|---|
| **Input** | Drives the master into the limiter. More input gives more loudness and more limiting. | 0 to 24 dB | 0 dB |
| **Ceiling** | The highest level the output can ever reach. Guaranteed (0 overs on Keel's torture corpus). | −12 to 0 dB | −1 dB |
| **True Peak** | Also keeps peaks between samples under the ceiling, as converters and codecs see them. | Off / On | On |
| **True Peak Detection** | How finely inter-sample peaks are detected. 8× is accurate to about 0.2 dB; 16× is finer. | 4× + margin, 8×, 16× | 8× |
| **Tight** | With True Peak on, bounds each grid interval with a proven cubic bound instead of aiming the whole grid margin low, so true peaks land within about 0.01 dB of the ceiling at 8× with 0 overs. | Off / On | Off |
| **Fine Peaks** | Also reads the crest between samples in the fast stage, stopping gain wobble on steady high frequencies. No extra latency. | Off / On | Off |
| **Oversampling** | Runs the clipper and fast stage at a higher rate for cleaner peaks and less aliasing, at higher latency. | Off, 2×, 4×, 8×, 16×, 32× | 4× |
| **DC Filter** | Second-order Butterworth high-pass at 5 Hz before limiting so DC offset doesn't push one polarity harder into the ceiling. Leaves 20 Hz and up within 0.02 dB; no latency. | Off / On | Off |
| **Punch / Density** | Macro: left lets hits stand out (shorter attack, slower release, less ride); right keeps level up between hits (longer attack, faster release, more ride and release adapt). | −100 to +100 % | 0 % |
| **Low-end Stability** | Macro: up keeps bass steady, clean and centred (more low-end hold and low-band link, less bass detection); down lets bass push the limiter. | −100 to +100 % | 0 % |
| **Edge** | Macro: up hands more peaks to a harder clipper for a brighter, forward edge; down is smoother. | −100 to +100 % | 0 % |

### Timing and clipper (Advanced)

| Control | What it does | Range | Default |
|---|---|---|---|
| **Lookahead** | How far ahead the fast stage sees peaks, and most of the latency. Shorter cuts latency by the difference; an attack longer than Lookahead is shortened to fit. | 0.1 to 5 ms | 5 ms |
| **Attack** | How gently the gain moves into a peak. Longer is smoother; shorter keeps hits sharper. | 0.05 to 5 ms | 1.5 ms |
| **Hold** | Keeps the gain down briefly after a peak before releasing. Steadies dense material. | 0 to 100 ms | 0 ms |
| **Release** | How fast the gain recovers after a peak. Faster is louder and denser; slower is more open. | 1 to 1000 ms | 50 ms |
| **Release Adapt** | How much long, deep limiting slows the release so sustained passages don't pump. | 0 to 100 % | 50 % |
| **Ride** | Share of the work taken by a slow, gentle gain ride before the peak stage. Adds no latency. | 0 to 100 % | 0 % |
| **Clip Balance** | How much of the peak reduction an anti-aliased clipper takes before the fast peak stage. | 0 to 100 % | 0 % |
| **Clip Knee** | How gently the clipper bends into its threshold (0 % hard, 100 % softest). | 0 to 100 % | 30 % |
| **Exact Clip** | Evaluates the clipper's second-order anti-aliasing in closed form at every oversampling factor, cutting aliasing by up to 25 dB at 8× and 16×. | Off / On | Off |

### Low end, detection and stereo (Advanced)

| Control | What it does | Range | Default |
|---|---|---|---|
| **Low-end Hold** | Holds the gain across a bass cycle when bass dominates so the limiter doesn't waveshape low frequencies. | 0 to 100 % | 100 % |
| **Low-band Link** | Pulls stereo link back towards 100 % when bass is present so the low end stays centred. | 0 to 100 % | 100 % |
| **Low / Mid / High Detection** | Weights how strongly each frequency region drives the slow ride. Detection only: gain remains wideband (never an EQ). | −12 to +12 dB | 0 dB |
| **Stereo Link** | 100 % moves both channels together; lower lets each channel limit peaks more independently. | 0 to 100 % | 100 % |
| **Steady Link** | Below 100 % Stereo Link, shares only the slow (0.25 s average) part of the gain so a louder channel doesn't pull the stereo image while short peaks stay in their own channel. | 0 to 100 % | 0 % |
| **M/S Link** | How much the side signal counts in the slow ride's loudness detection. | 0 to 100 % | 100 % |

### External key (Advanced)

Keel has an optional side-chain input bus (off, mono or stereo, routed in your host).

| Control | What it does | Range | Default |
|---|---|---|---|
| **Key Input** | Also listens to the side-chain signal and turns the master down when the key goes over the ceiling. The key only adds reduction, so the ceiling holds for any key. Reads **KEY: NONE ROUTED** if on with no side-chain connected. | Off / On | Off |
| **Key Gain** | Scales the key before detection. Higher makes the key pull the master down sooner. | −24 to +24 dB | 0 dB |
| **Key Low End** | With a key routed, times Low-end Hold and Low-band Link from the key's bass instead of this track's so two instances keyed by the same mix hold alike. | Off / On | Off |

### Dither

| Control | What it does | Range | Default |
|---|---|---|---|
| **Dither** | TPDF dither to a target word length at the very end of the chain. Use once, last. | Off, 24-bit, 20-bit, 16-bit | Off |
| **Shaped** | Enables noise shaping when Dither is on, moving dither hiss away from the most sensitive hearing frequencies. | Off / On | Off |
| **Noise Shape** | **Gentle** (first-order tilt) or **Hearing** (9th-order filter fitted to the threshold of hearing per sample rate, about 4.6 dB quieter by ITU-R 468 at 44.1 kHz). | Gentle, Hearing | Gentle |

With Dither on, Keel leaves just enough room under the ceiling (0.002 dB at 16-bit, or 0.006 dB with Hearing) so the dithered output still never crosses the ceiling.

## Undo, A and B

- **Undo** and **Redo** step through your last 200 changes, including a change of style. The keys are Cmd+Z and Shift+Cmd+Z on macOS, Ctrl+Z and Ctrl+Y (or Shift+Ctrl+Z) elsewhere; some hosts keep these keys for themselves. Host automation and the moves Aim makes aren't steps, and undoing leaves them alone, except that undoing the **Aim** switch also puts **Input** back where it was. Undo starts afresh when a session loads.
- **A** and **B** hold two complete sets of settings, each with its own undo steps. B starts as a copy of A. **Copy** makes the set you aren't hearing the same as the one you are. Both are saved with the session.
- What you listen to, Streaming Preview and Delivery Check stay the same in A and B, so you can switch between them in **Compare** or with a preview on. If A and B use different Oversampling, True Peak or Lookahead settings, the latency changes with them and your host may pause briefly.

## Codec preview

The box under the meters (**No codec** by default) plays the master as listeners get it: encoded and decoded again, as Opus (96, 128 or 192 kbit/s) or Vorbis (about 96, 160 or 320 kbit/s).

- **Decoded peak**, beside the box, is the highest true peak after decoding. Lossy encoding can push peaks up; above 0 dBTP it turns orange, because many players will clip there. Lower **Ceiling** until it doesn't. **Reset** clears it along with the other meters.
- You hear the preview about a quarter of a second late, so meters and picture run slightly ahead of the sound. The latency your host is told doesn't change.
- The other meters keep showing the real master. **Delta** plays without the codec.
- An offline bounce is always the real master, even with a codec left on. When your host records or bounces in real time, choose **No codec** first.
- It uses extra CPU, but only while a codec is chosen.

## Presets

**Presets** saves every setting under a name of your own and loads it in any session, in any host. Choose **Save as...**, type a name and press Enter; if the name is taken, Enter again replaces it. Loading a preset is one undo step. What you listen to, Streaming Preview, Codec Preview and Delivery Check aren't part of it.

Each preset is one small file, so you can copy them between computers. **Show the presets folder** opens the place they're kept, which is also where to rename or delete them:

- macOS: `~/Library/Application Support/Keel/Presets`
- Windows: `%APPDATA%\Keel\Presets`
- Linux: `~/.config/Keel/Presets`

## Listening

Switching listening modes crossfades cleanly over about 10 ms. **Output** mode is bit-identical to the master.

- **Output**: the limited master.
- **Compare**: plays the dry input, delayed by Keel's exact latency so it lines up sample-for-sample, level-matched to the master's short-term BS.1770 loudness. Use it to judge the sound of limiting without being fooled by loudness.
- **Delta**: plays `input × input gain − output` — only what the limiter took away. Silent when no limiting occurs.
- **Streaming Preview**: turns louder masters down to the chosen target (**−14 LUFS**, **−16 LUFS**, or **Custom** from −24 to −6 LUFS) and turns quieter masters up only as far as −1 dBTP allows, so you hear how streaming normalisation treats the track. The meters always show the real master.

Your host's own **bypass** button plays the untouched input, kept in time with the rest of the session, and fades rather than clicks. It isn't level-matched, so use **Compare** to judge the sound. The meters go on showing the master, and Aim waits until bypass is off.

## Aim

**Aim** automatically moves **Input** until the master's integrated loudness reaches **Aim Target** (−24 to −6 LUFS, default −14 LUFS), then holds.

- Press **Reset** on the meters, switch **Aim** on, and play the song from start to finish.
- Aim learns what the limiter does to loudness per drive level and solves over everything heard so far, so one play of a song is enough for the final Input setting to bounce within about 0.3 LU of the target.
- Aim moves only **Input** (recorded as normal host automation); it never changes Ceiling or any other control, and stops at 0 or 24 dB if the target is out of reach.
- In an offline bounce Aim holds **Input** where it is, so every bounce is the same. Play the song through first, then bounce.

## Meters, cost and delivery check

All loudness meters follow ITU-R BS.1770-5 and EBU R 128 (checked against EBU Tech 3341 and 3342). **Integrated** loudness runs over the whole session since **Reset** (no 5-minute window cutoff).

Beside the meters, **What limiting costs** shows two meter-only readouts:

- **Gained**: short-term loudness out minus in (LU).
- **Distortion**: what a fixed gain per 100 ms cannot explain (gain movement, clipping, safety limiting, dither), measured against the latency-aligned input over the last 400 ms, plus **Overall** since Reset.

Under the meters, **Delivery Check** compares your integrated loudness and true peak against a standard and shows a one-line pass/fail verdict (with the miss in LU and dB). It never changes the audio.

| Spec | Integrated target | True-peak limit |
|---|---|---|
| **EBU R 128** | −23 LUFS ±1 LU | −1 dBTP |
| **ATSC A/85** | −24 LKFS ±2 LU | −2 dBTP |
| **A/85 streaming** | −27 to −23 LKFS | −2 dBTP |
| **Spotify** | any | −1 dBTP (−2 dBTP above −14 LUFS) |
| **ARIB TR-B32** | −24 LKFS ±1 LU | −1 dBTP |
| **Custom** | −36 to −6 LUFS, ±0 to 5 LU | −9 to 0 dBTP |

## Latency and measurements

Keel displays its exact latency in samples and milliseconds under the meters; what is shown is exactly what is reported to your host and verified by tests in every mode.

At default settings (Clear, 4× oversampling, True Peak 8×, Lookahead 5 ms, 44.1 kHz), latency is **442 samples (10.02 ms)**. Shortening **Lookahead** to 1.5 ms reduces it to **287 samples (6.51 ms)**.

Keel regenerates a full measurement report (`docs/measurements/report.md`) on every CI build — covering ceiling overs, latency, null tests, THD+N, intermodulation, clipper aliasing, meter compliance, dither noise floors, Aim accuracy, and objective perceptual scores (ViSQOL).

## Reporting bugs

This is a beta. If something sounds, looks or behaves wrong, please tell us and include:

- Your host (DAW) and its version, plus the format you loaded (VST3, Audio Unit, CLAP or Standalone).
- Your macOS or Windows version and CPU (Apple Silicon, Intel, etc.).
- The Keel build number (shown in the bottom-right corner of Keel and in the installer filename) and what you were doing when it happened.
- If it is an audio issue, the style or settings used (or a short bounced clip showing the problem).
