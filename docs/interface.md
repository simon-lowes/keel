# Interface (M6)

## Layout

- **Top bar:** what you hear (Output, Compare, Delta), the streaming preview
  (Off, −14 LUFS, −16 LUFS, Custom), undo and redo, and the A and B settings.
- **Main:** Input, Ceiling, True peak with its detection grid and Tight,
  Fine peaks, oversampling, DC filter, and the three macros.
- **Meters:** ten seconds of gain-reduction history; momentary, short-term
  and integrated loudness, loudness range, true peak, current reduction and
  the input's short-term loudness. They always show the real master, whatever
  is being listened to. A warning appears when the true peak is above
  −1 dBTP. The exact latency in samples and milliseconds, as reported to the
  host, is beneath them.
- **What limiting costs** (beside the meters): *Gained* is short-term loudness
  out minus in, in LU. *Distortion* is what a fixed gain can't explain: each
  100 ms the lined-up input is fitted to the output with its best single gain,
  and the rest (gain moving within the 100 ms, clipping, the true-peak stage,
  dither) is read against the fitted part, over the last 400 ms; *Overall* is
  the same since Reset. Both signals are band-limited alike first (to 0.35 of
  the sample rate), so the oversampling filters' work near Nyquist isn't
  counted; with DC filter on, the input gets the same filter, so its intended
  change isn't either. Silence (below −70 dBFS) gives no reading (“--”).
  Meter-only. Definition and tests: `source/engine/DistortionMeter.h`,
  `tests/DistortionMeterTests.cpp`; measured per style in the report's
  *Distortion readout* section.
- **Delivery check** (under the meters; No check by default): compares
  integrated loudness and true peak with EBU R 128, ATSC A/85, A/85's
  streaming range, Spotify or ARIB TR-B32 and says in one line whether the master
  complies and by how much it misses. **Custom** shows three small fields
  beside it: target loudness (−36 to −6 LUFS, default −14), tolerance either
  side (0 to 5 LU, default ±1) and true-peak limit (−9 to 0 dBTP, default −1),
  for a client's or platform's own figures; drag or type each. Its verdict replaces the −1 dBTP
  warning, since the spec sets the limit. Meter-only: the audio is
  bit-identical whichever is chosen (tested). Figures and sources in
  `source/engine/DeliverySpec.h` and `docs/SCORECARD.md`.
- **Advanced:** every detailed control. Where a macro has moved one, a gold
  arc runs from the control's own setting to where it now sits.
- **Help bar:** a one-line explanation of whatever the mouse is over.

## Macros (`source/engine/Macros.h`)

Each is bipolar with 0 neutral; at 0 nothing changes, so earlier sessions
sound the same. Macros offset the detailed settings rather than replacing
them, so automation and sessions stay simple.

| Macro | Towards + | Towards − |
|---|---|---|
| Punch / Density | Attack up to 2× longer, release up to 2.8× faster, more ride, more release adaptivity | Attack up to 2× shorter, release up to 2.8× slower, less ride |
| Low-end Stability | Low-end hold and low-band link towards 100%, bass detection down by up to 6 dB | Hold and link towards 0%, bass detection up by up to 6 dB |
| Edge | More clip balance, harder knee | Less clip balance, softer knee |

## Size (`source/plugin/EditorWindow.h`)

The interface is laid out at one size, 940 points wide, and `EditorWindow` draws
it at 75–200 % with its proportions fixed. A host that insists on another shape
gets the whole interface at the largest scale that fits. The scale is saved with
the session, only when it isn't 100 %.

## Undo, A and B (`source/plugin/SettingsHistory.h`)

- An undo step is a gesture: what a person does with a control, in Keel or in
  the host's own view. It holds only the parameters the gesture touched, so
  undoing never disturbs automation on another. A style is one step; so are
  quick turns of one knob (within 0.5 s, as a mouse wheel sends them).
- Aim's own moves of Input are not steps; undoing the Aim switch restores the
  Input it started from.
- A and B cover every parameter but listening, the preview and the Delivery
  Check, and keep separate undo histories.
- The set not playing is saved as an `OtherSet` child of the state, by parameter
  ID and in real units, and only once B has been used: until then a session is
  written exactly as before. An earlier Keel ignores the child and plays the set
  that was playing.

## Codec preview (`source/codec`)

JUCE-free like the engine, but a library of its own because it runs a thread.

- `CodecStream` encodes and decodes stereo audio with libopus or libvorbis and
  lines the result up with its input to the sample. It decodes in floating
  point, so peaks over full scale survive to be measured (8x true-peak grid, at
  the codec's rate). Opus works at 48 kHz; Vorbis at 44.1 or 48 kHz.
- `CodecPreview` joins it to the audio thread through two rings of samples. The
  audio thread only copies: no locks, no allocation, no waiting. It plays what
  was decoded of the master 0.25 s plus one block ago; if the thread is late,
  the plain master from the same moment plays instead.
- The thread exists only while a codec is chosen, started and stopped from the
  message thread (`KeelProcessor::applyCodecPreview`).
- `ListenStage` meters the real master first, then plays the preview in its
  place. Offline renders never go through it.

## Presets (`source/plugin/PresetStore.h`)

One XML file per preset in the user's own folder, holding the same settings as
A and B, by parameter ID and in real units. A setting the file lacks, because it
was saved before the setting existed, goes to its default, as in an old session.
Names are made safe for every file system, a file cut short is refused, and an
existing preset is replaced only on a second Enter.

## Listening (`source/engine/ListenStage.h`)

- **Compare** plays the input, delayed by the latency so it lines up, at the
  output's short-term loudness (BS.1770), so you judge the processing and not
  the level.
- **Delta** plays input × input gain − output: what the limiter takes away.
  Silent at zero gain reduction (tested in every oversampling mode).
- **Streaming preview** turns louder masters down to the target and quieter
  ones up only as far as −1 dBTP allows.
- **Host bypass** plays the input untouched (bit for bit once faded in), delayed
  by the reported latency, whatever the listening mode, so a bypassed Keel stays
  in time with every other track. The chain keeps running underneath: switching
  either way fades over about 10 ms, the meters go on showing the master, and
  Aim waits.
- Switching fades over about 10 ms. Output mode is bit-identical to the master.

`keel_plugin_tests "[snapshot]"` writes `keel-editor.png` (a picture of the
interface) to the working directory.

## Styles (`source/plugin/Styles.cpp`)

Original starting points, each with a one-line explanation shown beside the
Style box: Clear (the defaults), Dense, Punch, Steady Bass, Forward, Wide and Rounded.
Choosing one sets the timing, low-end, detection, stereo and clipper controls
and returns the macros to neutral; input, ceiling, true peak, tight, fine peaks,
DC filter, oversampling, dither and listening are left alone. The box reads "Custom" once anything
differs. Sessions store parameter values, not styles; once v0.1 ships a style
is never retuned, and new sounds arrive as new styles.

## Dither (`source/engine/Dither.h`)

Off, 24, 20 or 16 bits, TPDF, with optional noise shaping ("Shaped") in one of
two shapes ("Noise Shape"):

- **Gentle** (the default, and how Keel always shaped): first order, 1 − z⁻¹.
- **Hearing**: a 9th-order error filter fitted, per sample rate, to the
  threshold of hearing (linear prediction on its inverse, held to a 30 dB
  range). At 16 bits it lowers the ITU-R 468-weighted noise floor by 4.6 dB at
  44.1 kHz, 5.5 dB at 48 kHz and 11.8 dB at 96 kHz against flat TPDF (Gentle:
  0.6, 1.3 and 6.9 dB). The price is more energy above about 15 kHz: the
  unweighted floor rises 7.8 dB and the A-weighted one 3.3 dB at 44.1 kHz.

Output lands exactly on the word length's grid. With dither on the limiter aims
8 LSB under the ceiling (24 LSB with Hearing, which moves a sample up to 12 LSB),
so the ceiling (and true-peak ceiling) still holds; at 16 bits that is 0.002 dB
(0.006 dB with Hearing).

## Fine peaks (`source/engine/PeakLimiter.h`)

Off by default, so earlier sessions sound the same. When on, the fast stage
also reads the crest between its samples (a sinusoid fitted through the three
samples around each maximum), so on steady high frequencies the gain no longer
wobbles as the crest drifts against the sample grid. Measured in the report's
"Fine peaks" section; no latency, the ceiling guarantee is unchanged.

## Tight true peak (`source/engine/TruePeakStage.h`)

Off by default, so earlier sessions sound the same; acts only with True peak
on. The true-peak detector finds peaks on a grid of 4, 8 or 16 points per
sample. By default the limiter aims low by the most a peak could hide between
grid points (0.87, 0.21 or 0.05 dB), so most of that headroom goes unused.
With Tight, a cubic through four neighbouring grid points bounds each grid
interval's peak, with a proven error allowance (Bernstein's inequality on the
reconstruction's fourth derivative): 0.22, 0.015 or 0.002 dB. On the torture
material the true peak lands within 0.01 dB of the ceiling at the 8× grid
(0.11–0.18 dB without it), with no overs on a 32× check in any mode. Same
latency. Measured in the report's "Ceiling" and "Tight true peak" sections.

## DC filter (`source/engine/DcFilter.h`)

Off by default, so earlier sessions sound the same. When on, a second-order
Butterworth high-pass at 5 Hz removes DC offset before anything else, so an
offset no longer pushes one polarity into the ceiling harder than the other.
DC is a double zero, so a steady offset goes to exactly zero (the report
measures what is left below −120 dBFS); from 20 Hz up the level changes by
less than 0.02 dB, with about 20° of phase turn at 20 Hz. No latency.
Switching it on fades the offset out as the filter settles (−60 dB in about
0.3 s); switching it off fades the offset back in over 20 ms, then the audio
passes untouched, bit for bit. Delta then includes the offset it took away.
Measured in the report's "DC filter" section.

## Lookahead (Advanced, Timing; `source/engine/PeakLimiter.h`)

0.1 to 5 ms; 5 ms, the most, is the default and how Keel always played, so
earlier sessions load and sound the same. Not part of any style: choosing a
style leaves it where it is. The fast stage takes the lowest gain needed over
the look-ahead window and smooths it over the attack, so a shorter look-ahead
starts the gain moving later before each peak and cuts the latency by the
difference (as shipped at 44.1 kHz: 10.02 ms at 5 ms, 6.51 ms at 1.5 ms,
5.10 ms at 0.1 ms). An attack longer than the look-ahead is shortened to fit,
which is where distortion comes back (THD+N on a 1 kHz tone 6 dB over:
−147.7 dB at 0.5 ms and up, −65.7 dB at 0.1 ms). A shortened look-ahead is
bit for bit the limiter prepared that short, so the ceiling guarantee and
exact latency hold; tested, and measured in the report's "Lookahead" section.

## Key input (Advanced, Key; `source/engine/LimiterChain.h`)

Off by default, so earlier sessions sound the same; not part of any style.
Keel has a side-chain input (off, mono or stereo, as the host routes it).
With **Key input** on, the limiter also listens to that signal and turns the
master down when the key, scaled by **Key Gain** (−24 to +24 dB, default
0 dB), goes over the ceiling: for linking a drum-bus and a music-bus
instance so they turn down together, or ducking the master for a cue. The
slow stage reads the larger of the two levels and turns the key down with
the audio; the key then goes through its own copy of the oversampling
filters, so it lines up with the audio beside it, and the fast stage takes
the lower of the two gains. The key only adds gain reduction, and the
clipper and the safety stage never see it, so the ceiling guarantee holds
whatever the key does (tested on unrelated torture keys in every kind of
mode). Latency is unchanged. The audio itself as key gives bit for bit the
output of no key when no clipper is on; a silent key, or Key input on with
nothing routed, is the same as none. The switch reads "KEY: NONE ROUTED"
while it's on and the host sends nothing. Measured in the report's
"External key" section.

**Key low end** (Advanced, beside the Low End title; off by default, not part
of any style): with a key, the low-end hold and low-band link time
themselves from the key's bass instead of this track's. Two instances keyed
by the same mix then hold alike, so their gains move as one: in the report's
linked-stems case the mismatch falls from 1.31 dB to 0.00 dB. The hold only
widens the fast stage's minimum window, so the ceiling holds (tested). With
no key, or off, it plays exactly as before.

## Steady link (Advanced, Detection and Stereo; `source/engine/PeakLimiter.h`)

0 % by default, so earlier sessions sound the same; not part of any style.
Stereo link decides how far a peak in one channel turns the other down with
it. Below 100 % each channel handles more of its own peaks, but a channel
that stays louder for a while then also stays turned down on its own, and the
centre leans away from it. **Steady Link** shares only that slow part: each
channel keeps a 0.25 s average of its gain, and every channel is turned down
by Steady Link × how far its average sits above the lowest one. A short peak
barely moves the average, so it stays in its own channel; a sustained
difference is shared. It only ever lowers a gain, so the ceiling holds
(tested), and at Stereo Link 100 % it changes nothing (tested). On the
report's wide mix with Wide's 50 % stereo link, 100 % Steady Link cuts the
image wander from 1.56 to 0.39 dB while the drum-free channel moves no more
than before (0.66 against 0.65 dB) and costs 0.27 LU of loudness. Measured in
the report's "Steady link" section.

## Measurements

`tools/measure` writes `docs/measurements/report.md`: ceiling overs in every
mode, latency reported against measured with the null, low-end hold THD+N,
clipper aliasing, EBU Tech 3341/3342 meter cases and the dither noise floor.
CI runs it on every build, adds it to the run's summary, uploads it as the
`keel-measurement-report` artifact, and fails if any guarantee does not hold.
