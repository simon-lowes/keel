#!/usr/bin/env python3
"""Objective perceptual scores for Keel's measurement report.

Scores the WAV pairs written by `keel_measure --audio=DIR` with ViSQOL in audio
mode (48 kHz, MOS-LQO from 1 to about 4.73) and prints a Markdown section for
docs/measurements/report.md. ViSQOL here is visqol-python (a pure-Python port of
Google's ViSQOL, Apache-2.0; the port reports matching the C++ reference on its
conformance set). It is a test tool only, never shipped (NOTICE.md).

    pip install "visqol-python[accel]==3.8.0"
    keel_measure --audio=pairs
    python3 tools/measure/visqol_section.py pairs measurement-report.md

With a report path, the section goes in just before the report's closing
"Result:" line (and the failure, if any, into that line); without one, it is
printed.

Exits non-zero if the reference scored against itself is not near ViSQOL's
ceiling, so a broken install can't publish meaningless scores.
"""

import csv
import os
import sys
from importlib.metadata import version


def main() -> int:
    if len(sys.argv) not in (2, 3):
        print(__doc__, file=sys.stderr)
        return 2
    folder = sys.argv[1]
    report = sys.argv[2] if len(sys.argv) == 3 else None

    from visqol import VisqolApi

    api = VisqolApi()
    api.create(mode="audio")

    rows: list[str] = []
    scores: dict[tuple[str, str], float] = {}
    signals: list[str] = []
    with open(os.path.join(folder, "pairs.tsv"), newline="", encoding="utf-8") as listing:
        for label, signal, ref, deg in csv.reader(listing, delimiter="\t"):
            result = api.measure(os.path.join(folder, ref), os.path.join(folder, deg))
            scores[(label, signal)] = result.moslqo
            if label not in rows:
                rows.append(label)
            if signal not in signals:
                signals.append(signal)

    out = [
        "## Objective perceptual score (ViSQOL)\n",
        "ViSQOL v3 in audio mode (visqol-python " + version("visqol-python") + ", Apache-2.0) scores each processed "
        "track against its reference: the same 8 s input simply scaled to the ceiling. ViSQOL matches the two in "
        "level and downmixes to mono before comparing, so the score is about what limiting changed in the sound, not "
        "how much louder it is, and stereo-only differences (Wide's link) don't show. MOS-LQO runs from 1 (bad) to "
        "about 4.73, ViSQOL's own ceiling for identical audio; the first two rows set the scale. Signals: the drum "
        "loop from Transient preservation, and the same loop under a sustained four-chord pad and plucked bass "
        "(`makeMix`), and exposed sustained tones with no drums: a struck piano-like chord every 2 s under a held, "
        "voice-like note with vibrato (`makeSustained`, where a clipper shaping held tones has nothing to hide behind); "
        "all in `tests/QualityMeasures.h`, 48 kHz stereo. Keel as it ships otherwise (4× oversampling, "
        "true peak 8×, ceiling −1 dB). Pairs: `keel_measure --audio=DIR`; scores: "
        "`tools/measure/visqol_section.py`.\n",
        "| Processing | " + " | ".join(s[0].upper() + s[1:] for s in signals) + " |",
        "|---|" + "---|" * len(signals),
    ]
    for label in rows:
        cells = [f"{scores[(label, s)]:.2f}" if (label, s) in scores else "—" for s in signals]
        out.append(f"| {label} | " + " | ".join(cells) + " |")
    out.append("")
    section = "\n".join(out) + "\n"

    ok = all(scores[(rows[0], s)] >= 4.7 for s in signals)
    if not ok:
        print("FAILED: ViSQOL scored the reference against itself below 4.7", file=sys.stderr)

    if report is None:
        print(section, end="")
    else:
        with open(report, encoding="utf-8") as f:
            text = f.read()
        at = text.rfind("Result: ")
        if at < 0:
            at = len(text)
        tail = text[at:]
        if not ok:
            tail = "Result: **some checks failed** (ViSQOL reference score).\n"
        with open(report, "w", encoding="utf-8") as f:
            f.write(text[:at] + section + tail)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
