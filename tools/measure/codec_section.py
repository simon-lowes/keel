#!/usr/bin/env python3
"""Codec headroom for Keel's measurement report.

Encodes the processed tracks written by `keel_measure --audio=DIR` with the lossy
codecs streaming services transcode to, decodes them again and measures the true
peak of what a listener would get. Lossy coding adds error that can raise peaks
over the master's (Spotify asks for -1 dBTP masters, -2 dBTP if louder than
-14 LUFS, for this reason), so this shows how much of Keel's ceiling survives.

The codecs are run through the FFmpeg command-line tool (libopus, libvorbis,
FFmpeg's own AAC encoder, LAME), invoked as a separate program: a test tool only,
never linked or shipped (NOTICE.md). True peak is read on a 32x grid
(scipy.signal.resample_poly) in both channels.

    keel_measure --audio=pairs
    python3 tools/measure/codec_section.py pairs measurement-report.md

With a report path, the section goes in just before the report's closing
"Result:" line; without one, it is printed. Exits non-zero if an encoder is
missing or a lossless (FLAC) round trip does not return the master's true peak,
so a broken install can't publish meaningless figures.
"""

import csv
import os
import re
import subprocess
import sys
import tempfile

import numpy as np
from scipy.signal import resample_poly

# (column heading, FFmpeg arguments, file extension)
CODECS = [
    ("Opus 128k", ["-c:a", "libopus", "-b:a", "128k"], "ogg"),
    ("Vorbis 160k", ["-c:a", "libvorbis", "-b:a", "160k"], "ogg"),
    ("Vorbis 320k", ["-c:a", "libvorbis", "-b:a", "320k"], "ogg"),
    ("AAC 256k", ["-c:a", "aac", "-b:a", "256k"], "m4a"),
    ("MP3 320k", ["-c:a", "libmp3lame", "-b:a", "320k"], "mp3"),
]


def load(path: str) -> np.ndarray:
    raw = subprocess.run(
        ["ffmpeg", "-v", "error", "-i", path, "-f", "f32le", "-ac", "2", "-ar", "48000", "-"],
        capture_output=True, check=True).stdout
    return np.frombuffer(raw, np.float32).reshape(-1, 2).astype(np.float64)


def true_peak_db(x: np.ndarray) -> float:
    peak = max(np.abs(resample_poly(x[:, c], 32, 1)).max() for c in range(x.shape[1]))
    return 20.0 * np.log10(max(peak, 1e-12))


def round_trip(src: str, args: list[str], ext: str, folder: str) -> float:
    coded = os.path.join(folder, "coded." + ext)
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", src] + args + [coded], check=True)
    return true_peak_db(load(coded))


def fmt(value: float) -> str:
    text = f"{value:.2f}".replace("-", "−")
    return f"**{text}**" if value > 0.0 else text


def ffmpeg_version() -> str:
    first = subprocess.run(["ffmpeg", "-version"], capture_output=True, text=True, check=True).stdout.split("\n")[0]
    match = re.search(r"ffmpeg version (\S+)", first)
    return match.group(1) if match else "unknown"


def main() -> int:
    if len(sys.argv) not in (2, 3):
        print(__doc__, file=sys.stderr)
        return 2
    folder = sys.argv[1]
    report = sys.argv[2] if len(sys.argv) == 3 else None

    encoders = subprocess.run(["ffmpeg", "-hide_banner", "-encoders"], capture_output=True, text=True).stdout
    for name in ("libopus", "libvorbis", "aac", "libmp3lame", "flac"):
        if not re.search(r"\s" + name + r"\s", encoders):
            print(f"codec_section: FFmpeg has no {name} encoder", file=sys.stderr)
            return 1

    rows: list[str] = []
    master: dict[str, float] = {}
    decoded: dict[tuple[str, str], float] = {}
    rise: dict[str, float] = {}
    failures: list[str] = []

    with tempfile.TemporaryDirectory() as scratch, \
            open(os.path.join(folder, "pairs.tsv"), newline="", encoding="utf-8") as listing:
        for label, signal, _ref, out in csv.reader(listing, delimiter="\t"):
            if label.startswith("Reference against itself"):
                continue
            path = os.path.join(folder, out)
            tp = true_peak_db(load(path))
            lossless = round_trip(path, ["-c:a", "flac"], "flac", scratch)
            if abs(lossless - tp) > 0.01:
                failures.append(f"FLAC round trip of {out} read {lossless:.3f} dB against {tp:.3f} dB")
            if label not in rows:
                rows.append(label)
            master[label] = max(master.get(label, -200.0), tp)
            for heading, args, ext in CODECS:
                value = round_trip(path, args, ext, scratch)
                key = (label, heading)
                decoded[key] = max(decoded.get(key, -200.0), value)
                rise[heading] = max(rise.get(heading, -200.0), value - tp)

    limited = [r for r in rows if not r.startswith("Hard clip")]
    worst = max(decoded[(r, h)] for r in limited for h, _, _ in CODECS)
    worst_rise = max(rise.values())
    overs = sum(1 for r in limited for h, _, _ in CODECS if decoded[(r, h)] > 0.0)

    out = [
        "## Codec headroom\n",
        "What survives lossy transcoding. Each processed track from the perceptual-score section above (drum loop, "
        "mix and sustained tones, 8 s at 48 kHz, ceiling −1 dB, true peak 8× unless stated) is encoded, decoded "
        "again and its true peak read on a 32× grid; the worst of the three signals is shown, in dBTP. Codecs "
        "through FFmpeg " + ffmpeg_version() + " (libopus, libvorbis, FFmpeg's AAC encoder, LAME), the formats "
        "streaming services transcode to, at common rates; the services' own encoders and settings may differ "
        "(FFmpeg's AAC encoder is not Apple's, and its largest rises here come from the most heavily clipped tracks). "
        "Bold is above 0 dBFS, which a fixed-point decoder would clip. Spotify asks for masters below −1 dBTP, "
        "and below −2 dBTP when louder than −14 LUFS, for this reason.\n",
        "| Processing | Master | " + " | ".join(h for h, _, _ in CODECS) + " |",
        "|---|---|" + "---|" * len(CODECS),
    ]
    for label in rows:
        out.append(f"| {label} | {fmt(master[label])} | "
                   + " | ".join(fmt(decoded[(label, h)]) for h, _, _ in CODECS) + " |")
    out.append("")
    out.append("Largest rise over the master's true peak, any track: "
               + ", ".join(f"{h} {rise[h]:.2f} dB" for h, _, _ in CODECS) + ".")
    out.append("")
    out.append(f"Limited tracks (every row but the hard clip): worst decoded true peak {fmt(worst)} dBTP, "
               f"{overs} decoded over 0 dBFS; worst rise {worst_rise:.2f} dB, so a ceiling of "
               f"{fmt(-worst_rise)} dB or lower keeps every codec here at or under 0 dBTP.")
    out.append("")
    section = "\n".join(out)

    if failures:
        print("codec_section: " + "; ".join(failures), file=sys.stderr)

    if report is None:
        print(section)
    else:
        with open(report, encoding="utf-8") as f:
            text = f.read()
        marker = text.rfind("\nResult:")
        if marker < 0:
            text = text.rstrip("\n") + "\n\n" + section
        else:
            text = text[:marker + 1] + section + "\n" + text[marker + 1:]
            if failures:
                text = text.replace("Result: all checks passed.", "Result: FAILED: " + "; ".join(failures) + ".")
        with open(report, "w", encoding="utf-8") as f:
            f.write(text)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
