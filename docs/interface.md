# Interface (M6)

## Layout

- **Top bar:** what you hear (Output, Compare, Delta), the streaming preview
  (Off, −14 LUFS, −16 LUFS, Custom) and the exact latency in samples and
  milliseconds, as reported to the host.
- **Main:** Input, Ceiling, True peak with its detection grid, Fine peaks,
  oversampling, and the three macros.
- **Meters:** ten seconds of gain-reduction history; momentary, short-term
  and integrated loudness, loudness range, true peak, current reduction and
  the input's short-term loudness. They always show the real master, whatever
  is being listened to. A warning appears when the true peak is above
  −1 dBTP.
- **Delivery check** (under the meters; No check by default): compares
  integrated loudness and true peak with EBU R 128, ATSC A/85, A/85's
  streaming range or Spotify and says in one line whether the master
  complies and by how much it misses. Its verdict replaces the −1 dBTP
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

## Listening (`source/engine/ListenStage.h`)

- **Compare** plays the input, delayed by the latency so it lines up, at the
  output's short-term loudness (BS.1770), so you judge the processing and not
  the level.
- **Delta** plays input × input gain − output: what the limiter takes away.
  Silent at zero gain reduction (tested in every oversampling mode).
- **Streaming preview** turns louder masters down to the target and quieter
  ones up only as far as −1 dBTP allows.
- Switching fades over about 10 ms. Output mode is bit-identical to the master.

`keel_plugin_tests "[snapshot]"` writes `keel-editor.png` (a picture of the
interface) to the working directory.

## Styles (`source/plugin/Styles.cpp`)

Original starting points, each with a one-line explanation shown beside the
Style box: Clear (the defaults), Dense, Punch, Steady Bass, Forward and Wide.
Choosing one sets the timing, low-end, detection, stereo and clipper controls
and returns the macros to neutral; input, ceiling, true peak, fine peaks,
oversampling, dither and listening are left alone. The box reads "Custom" once anything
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

## Measurements

`tools/measure` writes `docs/measurements/report.md`: ceiling overs in every
mode, latency reported against measured with the null, low-end hold THD+N,
clipper aliasing, EBU Tech 3341/3342 meter cases and the dither noise floor.
CI runs it on every build, adds it to the run's summary, uploads it as the
`keel-measurement-report` artifact, and fails if any guarantee does not hold.
