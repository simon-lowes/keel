# Keel: product and build plan

Keel is a mastering limiter: loud, transparent masters with a ceiling you can
trust. It gives deep control over how transients and release behave, but
explains every control in plain language, and it publishes its own
measurements.

Background research: `docs/research.md` (market, user needs, DSP literature,
licence triage).

## Clean-room rules (non-negotiable)

- Never decompile, disassemble, debug, hook or otherwise reverse-engineer
  Voxengo Elephant or any other commercial limiter (no REA, Ghidra, Hopper,
  IDA, Frida or similar). Never import their presets, curves, binaries or UI.
- Never treat a vendor's manual or marketing as a spec. Design from public
  standards, papers and permissively licensed code only.
- Never reuse a competitor's names: no "EL-x", "AIGC", "DRC", "Eval",
  "IRC", "Unity Gain" etc. All terminology is our own.
- Black-box comparison only by Simon, on licensed or trial copies; findings go
  in `docs/reference-listening.md` as observations, never copied numbers.
- GPL code (x42 dpl, LazyLimiter, Rudrich SimpleCompressor, chowdsp DSP
  modules, LSP) may be read for ideas, never copied or translated.

## Differentiators

1. **Provable ceiling.** Zero sample-peak overs always; zero true-peak overs
   (checked at 16–32×) in true-peak mode. Proved by tests, published.
2. **Explained depth.** 3–5 perceptual macros (e.g. Punch↔Density, Low-end
   Stability, Edge) that visibly move the detailed parameters underneath, and
   each style has a one-line explanation of what it does.
3. **Low-end aware.** Hold adapts to bass content so the limiter never
   waveshapes bass; detection weights frequency regions while gain stays
   wideband (no crossover colour); stereo link weighted to the low band.
4. **Clip/limit balance built in.** Optional anti-aliased clipper before the
   limiter with a single balance control, replacing the usual external
   clipper-into-limiter chain.
5. **Streaming preview.** Hear the master level-matched as streaming services
   would normalise it (−14 LUFS, −16 LUFS, custom), with true-peak headroom
   warnings.
6. **Honest latency.** Exact latency shown for every setting.
7. **CLAP** alongside VST3 and AU (AAX later, behind the Avid licence like
   Drenched).

## DSP architecture (engine is JUCE-free, real-time safe)

Signal flow: input gain → optional DC filter → slow stage → oversample (if on)
→ clipper (optional, ADAA) → fast stage → downsample → true-peak safety stage →
ceiling → dither (optional). (The slow stage runs at the base rate: its gain
moves far too slowly to need oversampling. Placement relative to the clipper
stays before the clipper; see `docs/measurements/clipper-aliasing.md`.)
An optional external key (side-chain) feeds detection only: the slow stage
reads max(audio, key) and turns the key down with the audio, and the fast
stage takes min(audio need, key need) on the key oversampled by its own copy
of the filters. It can only add reduction, so the ceiling argument is
unchanged.

- **Fast stage (transients).** Required gain g[n] = min(1, ceiling/|x[n]|) from
  a stereo-linked detector → exact sliding-window minimum over L+1 samples
  (monotonic deque, Lemire) → smoothed by a box FIR, or a 2–3 box stack for an
  S-shaped attack, of length L+1 → release follower clamped by min() → applied
  to audio delayed by L. Box smoothing after the minimum is argued never to
  overshoot; **this is unproven: M1 must test it exhaustively**.
- **Slow stage (loudness).** Gentler gain riding with program-dependent
  release (release speed follows how long and how deep gain reduction has
  been), so the fast stage only catches what's left.
- **Low-end hold.** A cheap 150–200 Hz sidechain band (or zero-crossing period
  estimate) sets a minimum hold of at least one bass cycle. Adaptive release
  must not waveshape bass.
- **Frequency-aware detection.** Detection in a few bands (LR4 crossovers on
  the sidechain only) with per-region weights, driving one wideband gain.
- **Clipper.** Soft/hard clip with first/second-order ADAA (Parker,
  Zavalishin, Le Bivic, DAFx 2016) at 2×+; balance control sets how much peak
  reduction the clipper takes versus the limiter.
- **True peak.** Detector at 8× by default (BS.1770-5 bounds 8× under-read at
  ~0.17 dB), with 4×+margin and 16× options. Linear-phase half-band FIR
  cascades by default; minimum-phase IIR low-latency mode. Final safety stage
  guarantees the ceiling after downsampling.
- **Metering.** BS.1770-5 / EBU R128 momentary, short-term and integrated
  (whole history), loudness range, true peak (the standard's 48-tap
  interpolator), gain reduction history, waveform.
- **Dither.** TPDF with optional noise shaping, our own implementation.

Usable code (MIT, record in NOTICE.md): Signalsmith DSP (box filters, peak
hold, oversampling), Sanfilippo LimiterClass (as a test oracle). Everything
else from standards and papers.

## Controls (v1)

Input Gain, Ceiling, True Peak on/off and oversampling, Style (a few original
style presets), macros, then an Advanced panel: Lookahead, Attack shape,
Hold, Release, Release adaptivity, Low-end hold, Detection weights, Stereo
link (with low-band weighting), M/S link, Clip amount and balance, Dither.
Listen: Level-matched compare (BS.1770 loudness), Delta (hear what's taken
away), Streaming preview.

## Testing (measurement harness first)

- Overshoot: millions of random and adversarial signals (impulses, square
  bursts, sine sweeps near Nyquist, full-scale noise); count sample overs and
  16–32× true-peak overs. Must be zero.
- Null: at zero gain reduction, output minus input delayed by the reported
  latency < −120 dBFS, in every mode.
- Latency reported equals latency measured, every mode and sample rate.
- THD+N against gain reduction at 40/80/160 Hz and 1 kHz; low-end hold must
  improve it measurably.
- Aliasing: 19 + 20 kHz twin tones through the clipper with and without ADAA.
- Meter compliance: EBU Tech 3341/3342 test signals.
- Golden renders with tolerance; session compatibility after v0.1.
- pluginval strictness 10 in CI; sanitizer builds.
- `tools/measure` writes a Markdown report of these figures for publishing.

## Milestones

| # | Milestone | Done when |
|---|---|---|
| M0 | Scaffold mirroring Drenched: CMake, JUCE, Catch2, CLAP, pass-through plugin, CI on macOS/Windows/Linux with pluginval | CI green |
| M1 | Measurement harness + fast stage (min-hold + box smoothing + release), sample-peak ceiling | Zero overs on the stress corpus; null and latency tests pass |
| M2 | Oversampling + true-peak detector + safety stage; BS.1770 meters | Zero 16–32× TP overs; meters pass EBU test signals |
| M3 | Slow stage, program-dependent release, low-end hold | THD+N at 40/80 Hz measurably better than without hold |
| M4 | Frequency-aware detection, stereo/M-S link with low-band weighting | No crossover colour on null tests at zero GR |
| M5 | Clipper with ADAA + clip/limit balance | Aliasing measured and documented |
| M6 | UI: macros over advanced panel, meters, GR history, level-matched compare, Delta, streaming preview, latency display | Usable end to end |
| M7 | Dither, presets/styles, state save/restore, published measurement report | All controls automatable and saved; report generated in CI |
| M8 | Tuning with Simon's listening notes, packaging, signing, beta | Friends beta |

## Open questions for Simon

- Licence/copy-protection: same scheme as Drenched?
- Price: research suggests about $79–149.
- Surround support in v1, or later?
