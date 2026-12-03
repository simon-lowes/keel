# Clipper aliasing (M5)

How much aliasing Keel's clipper produces, with and without antiderivative
anti-aliasing (ADAA), at each oversampling factor. These numbers come from the
test `Clipper aliasing table` in `tests/ClipperTests.cpp`:

```
./build/tests/keel_tests "[report]"
```

The engine test `ADAA cuts aliasing well below plain clipping` checks the
ordering in CI on every build (ADAA1 at least 6 dB below plain clipping, ADAA2
below ADAA1, more oversampling always better), so a regression fails the
build. The M7 measurement report will regenerate this table in CI.

## Method

- A sine at bin 929 of an 8192-point DFT at 44.1 kHz (about 5.0 kHz; 929 is
  prime, so no alias lands on a harmonic), 6 or 12 dB over the clip threshold.
- Upsampled with Keel's own oversampler, clipped at the high rate, downsampled
  again, exactly as in the plug-in. At 1× there are no filters.
- The output is periodic once settled, so the last 8192 samples take a
  rectangular-window DFT with no leakage.
- **Aliasing** = power in every bin except DC, the fundamental and its
  harmonics below Nyquist, relative to the fundamental. Lower is better.
  Around −125 to −140 dB is the floor of 32-bit float audio.

## Results (dB relative to the fundamental)

Hard knee (0%):

| Over threshold | Factor | Plain | ADAA order 1 | ADAA order 2 |
|---|---|---|---|---|
| +6 dB | 1× | −25.2 | −35.8 | −59.0 |
| +6 dB | 2× | −39.8 | −57.1 | −77.2 |
| +6 dB | 4× | −52.0 | −73.4 | −92.0 |
| +6 dB | 8× | −65.4 | −94.4 | −120.1 |
| +6 dB | 16× | −77.4 | −113.9 | −126.4 |
| +12 dB | 1× | −15.0 | −25.3 | −36.5 |
| +12 dB | 2× | −33.3 | −53.2 | −71.9 |
| +12 dB | 4× | −45.3 | −65.8 | −85.8 |
| +12 dB | 8× | −57.4 | −86.2 | −113.5 |
| +12 dB | 16× | −69.3 | −104.9 | −132.8 |

Medium knee (50%):

| Over threshold | Factor | Plain | ADAA order 1 | ADAA order 2 |
|---|---|---|---|---|
| +6 dB | 1× | −26.5 | −36.6 | −58.9 |
| +6 dB | 2× | −49.6 | −67.2 | −91.8 |
| +6 dB | 4× | −66.7 | −87.1 | −105.3 |
| +6 dB | 8× | −88.8 | −117.4 | −137.0 |
| +6 dB | 16× | −103.6 | −136.9 | −126.2 |
| +12 dB | 1× | −15.2 | −25.5 | −36.7 |
| +12 dB | 2× | −35.5 | −55.2 | −74.1 |
| +12 dB | 4× | −53.2 | −73.1 | −93.3 |
| +12 dB | 8× | −71.1 | −99.6 | −126.7 |
| +12 dB | 16× | −100.7 | −136.4 | −136.0 |

Softest knee (100%):

| Over threshold | Factor | Plain | ADAA order 1 | ADAA order 2 |
|---|---|---|---|---|
| +6 dB | 1× | −29.0 | −38.5 | −54.8 |
| +6 dB | 2× | −55.9 | −73.5 | −101.3 |
| +6 dB | 4× | −76.6 | −100.9 | −121.2 |
| +6 dB | 8× | −95.3 | −125.2 | −138.9 |
| +6 dB | 16× | −112.4 | −144.8 | −126.2 |
| +12 dB | 1× | −15.8 | −26.0 | −37.3 |
| +12 dB | 2× | −42.7 | −61.9 | −81.8 |
| +12 dB | 4× | −59.9 | −80.1 | −100.0 |
| +12 dB | 8× | −82.4 | −109.9 | −137.7 |
| +12 dB | 16× | −100.4 | −134.7 | −136.1 |

## What this means

- ADAA order 1 buys 10–35 dB over plain clipping; order 2 roughly another
  20 dB, until it meets the float noise floor (where the 16× column
  stops improving, or gets slightly worse, as rounding takes over).
- At Keel's default 4× oversampling, order 2 keeps aliasing at about −86 dB or
  lower even when clipping a 5 kHz tone by 12 dB; a softer knee helps a further
  5–15 dB.
- Without oversampling, even order 2 leaves audible aliasing on hard clipping
  of high tones (−37 dB at +12 dB over). The clipper should be used with
  oversampling on; the UI (M6) will say so.

## Design decisions

- **Order 2 is the default.** Its cost is small (a handful of multiplies per
  sample) and the measured gain is large. Order 1 stays in the engine.
- **Only the residual goes through ADAA.** The clipper outputs the dry input
  plus an anti-aliased residual (curve minus input). ADAA is linear in the
  curve, so this aliases exactly as little as ADAA on the whole curve, but
  signal below the knee passes bit for bit, unfiltered and undelayed, and the
  clipper adds no latency. The trade-off: the residual lands half a sample
  (order 1) or one sample (order 2) late at the clipper's rate, so a clipped
  peak can sit up to about 2% above the threshold on a slow, heavily clipped
  signal. The fast stage after the clipper removes that; the ceiling tests run
  with the clipper on in every mode.
- **Curve.** Straight up to (1 − k)·T, a quadratic knee to (1 + k)·T that meets
  T with zero slope, flat after; k = knee / 2. All antiderivatives are closed
  form and are zero below the knee, so no large terms cancel.
- **Clip balance.** 0% switches the clipper off (bit-identical to no clipper,
  tested). Above that the threshold sits 12 dB × (1 − balance) above the fast
  stage's target: at 100% the clipper takes peaks right down to the target and
  the limiter only tidies up; at 75% a peak 6 dB over is split evenly (tested).
- **Placement.** The slow stage stays before the clipper, at the base rate.
  It rides overall level, so the clipper sees a steadier drive and shaves only
  transients; putting it after the clipper would let the clipper work harder
  on loud passages and then have the ride turn them down anyway.

Reference: J. Parker, V. Zavalishin, E. Le Bivic, "Reducing the aliasing of
nonlinear waveshaping using continuous-time convolution", DAFx-16.
