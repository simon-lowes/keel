# Keel: working notes for Claude

- Product: a mastering limiter with a provable ceiling, explained controls,
  low-end-aware behaviour and published measurements. macOS and Windows;
  VST3, AU, CLAP (AAX later). Full plan: `docs/PLAN.md`; research:
  `docs/research.md`. Work milestone by milestone and tick them off in
  `docs/PROGRESS.md`.
- Clean room: never reverse-engineer, decompile, hook or import anything from
  Voxengo Elephant or any other commercial limiter, and never reuse their
  control or mode names. See "Clean-room rules" in `docs/PLAN.md`.
- GPL code may be read for ideas, never copied. Usable code: MIT, BSD, zlib,
  ISC, Apache, BSL or bought licences only. Record each dependency in
  `NOTICE.md`.
- `source/engine/` must stay JUCE-free and real-time safe: no allocation,
  locks or I/O on the audio path. Every engine component gets Catch2 tests.
  The ceiling guarantee and reported latency are tested, never assumed.
- Mirror `simon-lowes/Drenched` for build, CI, packaging and conventions where
  sensible; read its `CLAUDE.md`, `CMakeLists.txt` and `cmake/` first.
- Old sessions must load and sound the same once v0.1 ships: new behaviour
  arrives as new options; existing styles are never retuned.
- Style: JUCE-style formatting (Allman braces, a space before call
  parentheses), 4-space indent, `keel` namespace.
- One branch besides short-lived PR branches; keep CI green.
