# Third-party software

Keel uses only permissively licensed code (or bought licences). Nothing here is
GPL.

| Dependency | Version | Licence | Use |
|---|---|---|---|
| [JUCE](https://github.com/juce-framework/JUCE) | 9.0.4 | JUCE Starter / commercial licence (not AGPL) | Plug-in wrappers, GUI |
| [clap-juce-extensions](https://github.com/free-audio/clap-juce-extensions) | 7adee3a | MIT | CLAP format |
| [Opus](https://opus-codec.org) (libopus) | 1.6.1 | BSD-3-Clause, with royalty-free patent licences | Codec preview (monitoring only) |
| [Vorbis](https://xiph.org/vorbis/) (libvorbis) | 1.3.7 | BSD-3-Clause | Codec preview (monitoring only) |
| [Ogg](https://xiph.org/ogg/) (libogg; Vorbis needs its packet code) | 1.3.6 | BSD-3-Clause | Codec preview (monitoring only) |
| [Catch2](https://github.com/catchorg/Catch2) | 3.9.1 | BSL-1.0 | Tests only, not shipped |
| [pluginval](https://github.com/Tracktion/pluginval) | 1.0.4 | GPL-3.0 | CI test tool only, never shipped |
| [clap-validator](https://github.com/free-audio/clap-validator) | 0.3.2 | MIT | CI test tool only, never shipped |
| [visqol-python](https://github.com/talker93/visqol-python) (port of [Google ViSQOL](https://github.com/google/visqol), with its audio-mode SVR model) | 3.8.0 | Apache-2.0 | Measurement report only (objective perceptual score), installed in CI, never shipped |
| [libsvm-official](https://github.com/cjlin1/libsvm), [NumPy](https://numpy.org), [SciPy](https://scipy.org), [soundfile](https://github.com/bastibe/python-soundfile), [Numba](https://numba.pydata.org) and llvmlite | as pip resolves for visqol-python 3.8.0 | BSD-2/3-Clause; llvmlite also Apache-2.0 with LLVM exception (soundfile's bundled libsndfile is LGPL-2.1, loaded dynamically) | ViSQOL's dependencies, measurement report only, never shipped |
| [FFmpeg](https://ffmpeg.org) command-line tool, as Ubuntu 24.04 packages it (with [libopus](https://opus-codec.org), [libvorbis](https://xiph.org/vorbis/), [LAME](https://lame.sourceforge.io)) | as apt installs | GPL-2.0+ build (FFmpeg); BSD-3-Clause (libopus, libvorbis); LGPL-2.0 (LAME) | Measurement report only (codec headroom), run as a separate program in CI, never linked or shipped |

Algorithms implemented from public literature (no code copied):

- Sliding-window minimum: D. Lemire, "Streaming Maximum-Minimum Filter Using
  No More than Three Comparisons per Element", 2006.
- Kaiser window and its beta formula: J. F. Kaiser, "Nonrecursive Digital
  Filter Design Using the I0-sinh Window Function", 1974.
- Butterworth low-pass sections (the distortion readout's band limit): the
  bilinear transform with a pre-warped corner, as in R. Bristow-Johnson's
  "Audio EQ Cookbook"; Butterworth pole angles from any filter text.
- Half-band FIR oversampling: standard multirate practice (e.g. Crochiere and
  Rabiner, "Multirate Digital Signal Processing", 1983).
- True-peak margin: the fall-off bound for band-limited signals (R. P. Boas,
  "Entire Functions", 1954; R. J. Duffin and A. C. Schaeffer, 1937).
- K-weighting, gating and loudness: ITU-R BS.1770-5; EBU R128, Tech 3341 and
  Tech 3342. The K-weighting filters are computed from analogue prototype
  parameters fitted to the standard's published 48 kHz coefficients.
