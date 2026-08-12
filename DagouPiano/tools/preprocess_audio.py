#!/usr/bin/env python3
"""Prepare the six pronunciation samples for the Cardputer piano.

The script deliberately uses only Python's standard library so it can run on
the host used to build the firmware. It validates the source files, converts
stereo 44.1 kHz PCM to mono 22.05 kHz PCM, normalizes the peak to -3 dBFS and
emits a PROGMEM C++ header with loop and pitch metadata.
"""

from __future__ import annotations

import argparse
import math
import struct
import subprocess
import tempfile
import wave
from pathlib import Path

SAMPLE_RATE = 22_050
SOURCE_NAMES = ("da", "gou", "jiao", "ding", "dong", "ji")
TARGET_PEAK = 10 ** (-3.0 / 20.0)
# The original recordings contain a natural speech intonation curve.  Feeding
# a long section of that curve back into a sustain loop makes every cycle rise
# or fall in pitch and then jump back to the beginning.  These windows were
# selected from the stable vowel portions after inspecting short-time
# autocorrelation.  A fixed number of samples per period is used below to
# rebuild a genuinely periodic sustain body.
SUSTAIN_CONFIG = {
    # (stable-window start/end as fractions of the 22.05 kHz recording,
    #  output samples per period, number of averaged periods in the loop)
    "da": (0.23, 0.56, 44, 8),
    "gou": (0.23, 0.69, 61, 8),
    "jiao": (0.17, 0.60, 44, 8),
    "ding": (0.50, 0.85, 51, 8),
    "dong": (0.20, 0.46, 52, 8),
    "ji": (0.14, 0.77, 49, 8),
}

# The twelve chromatic pitches.  Variants are pre-generated offline with
# rubberband so every key keeps the same word duration while the pitch moves.
NOTE_FREQUENCIES = (
    261.625565, 277.182631, 293.664768, 311.126984,
    329.627557, 349.228231, 369.994423, 391.995436,
    415.304698, 440.000000, 466.163762, 493.883301,
)
NOTE_NAMES = ("C", "Cs", "D", "Ds", "E", "F",
              "Fs", "G", "Gs", "A", "As", "B")

class AudioError(ValueError):
    pass


def read_pcm(path: Path) -> tuple[list[float], int]:
    try:
        with wave.open(str(path), "rb") as wav:
            channels = wav.getnchannels()
            sample_rate = wav.getframerate()
            width = wav.getsampwidth()
            frames = wav.getnframes()
            compression = wav.getcomptype()
            raw = wav.readframes(frames)
    except (wave.Error, OSError) as exc:
        raise AudioError(f"{path}: invalid WAV ({exc})") from exc
    if compression != "NONE":
        raise AudioError(f"{path}: expected uncompressed PCM, got {compression}")
    if channels not in (1, 2):
        raise AudioError(f"{path}: expected mono or stereo, got {channels} channels")
    if sample_rate not in (44_100, SAMPLE_RATE):
        raise AudioError(f"{path}: expected 44100 or 22050 Hz, got {sample_rate}")
    if width != 2:
        raise AudioError(f"{path}: expected 16-bit PCM, got {width * 8}-bit")
    values = struct.unpack("<{}h".format(len(raw) // 2), raw)
    if channels == 2:
        mono = [(values[i] + values[i + 1]) * 0.5 / 32768.0
                for i in range(0, len(values), 2)]
    else:
        mono = [value / 32768.0 for value in values]
    return mono, sample_rate


def resample_linear(samples: list[float], source_rate: int) -> list[float]:
    if source_rate == SAMPLE_RATE:
        return samples
    output_count = max(1, round(len(samples) * SAMPLE_RATE / source_rate))
    output: list[float] = []
    ratio = source_rate / SAMPLE_RATE
    for index in range(output_count):
        position = index * ratio
        left = min(int(position), len(samples) - 1)
        right = min(left + 1, len(samples) - 1)
        fraction = position - left
        output.append(samples[left] + (samples[right] - samples[left]) * fraction)
    return output


def _interpolate(samples: list[float], position: float) -> float:
    left = max(0, min(int(position), len(samples) - 1))
    right = min(left + 1, len(samples) - 1)
    fraction = position - left
    return samples[left] + (samples[right] - samples[left]) * fraction


def _periodic_interpolate(samples: list[float], position: float) -> float:
    length = len(samples)
    wrapped = position % length
    left = int(wrapped)
    fraction = wrapped - left
    right = (left + 1) % length
    return samples[left] * (1.0 - fraction) + samples[right] * fraction


def _normalized_correlation(samples: list[float], left: int,
                            right: int, length: int) -> float:
    first = samples[left:left + length]
    second = samples[right:right + length]
    if len(first) != length or len(second) != length:
        return -1.0
    first_mean = sum(first) / length
    second_mean = sum(second) / length
    numerator = 0.0
    first_energy = 0.0
    second_energy = 0.0
    for first_value, second_value in zip(first, second):
        first_centered = first_value - first_mean
        second_centered = second_value - second_mean
        numerator += first_centered * second_centered
        first_energy += first_centered * first_centered
        second_energy += second_centered * second_centered
    denominator = math.sqrt(first_energy * second_energy)
    return numerator / denominator if denominator > 1e-12 else -1.0


def _find_stable_anchor(samples: list[float], start: int, end: int,
                        period: int, cycle_count: int) -> int:
    """Find a voiced, repeatable section near the middle of the window."""
    search_start = start + period * 2
    search_end = end - period * (cycle_count + 2)
    if search_end <= search_start:
        raise AudioError(f"stable window is too short for {period}-sample periods")
    center = (start + end) * 0.5
    best_score = -float("inf")
    best_anchor = search_start
    for candidate in range(search_start, search_end + 1, 2):
        correlation = _normalized_correlation(
            samples, candidate, candidate + period, period)
        rms = math.sqrt(sum(value * value for value in
                            samples[candidate:candidate + period]) / period)
        # Correlation selects a periodic voiced portion; the small RMS term
        # rejects silent gaps, while the center term avoids the onset/decay.
        score = correlation + min(rms / 0.08, 1.0) * 0.02
        score -= abs(candidate - center) / max(1.0, end - start) * 0.02
        if score > best_score:
            best_score = score
            best_anchor = candidate
    return best_anchor


def _make_periodic_sustain(samples: list[float], start: int, end: int,
                           period: int, cycle_count: int) -> list[float]:
    """Average stable pitch periods into one clean cycle without drift.

    Each source period is time-normalized to the same integer sample count
    before averaging.  The returned period is used only for Ctrl-held looping;
    one-shot playback always plays the untouched original recording.
    """
    anchor = _find_stable_anchor(samples, start, end, period, cycle_count)
    anchors = [anchor]
    for _ in range(cycle_count):
        previous = anchors[-1]
        predicted = previous + period
        candidates: list[tuple[float, int]] = []
        for offset in range(-6, 7):
            candidate = predicted + offset
            if candidate < start or candidate + period >= end:
                continue
            correlation = _normalized_correlation(
                samples, previous, candidate, period)
            candidates.append((correlation, candidate))
        if not candidates:
            raise AudioError("unable to follow stable pitch periods")
        anchors.append(max(candidates, key=lambda item: item[0])[1])

    cycles: list[list[float]] = []
    for cycle_start, cycle_end in zip(anchors[:-1], anchors[1:]):
        source_period = cycle_end - cycle_start
        cycle = [
            _interpolate(samples,
                         cycle_start + index * source_period / period)
            for index in range(period)
        ]
        cycles.append(cycle)

    # Keep the sustain level steady even when the original speaker tapers by a
    # few dB across the selected window.  The clamp avoids over-amplifying a
    # weak noisy cycle.
    rms_values = [math.sqrt(sum(value * value for value in cycle) / period)
                  for cycle in cycles]
    target_rms = sorted(rms_values)[len(rms_values) // 2]
    for cycle, rms in zip(cycles, rms_values):
        gain = target_rms / max(rms, 1e-9)
        gain = max(0.80, min(1.20, gain))
        for index in range(period):
            cycle[index] *= gain

    averaged = [sum(cycle[index] for cycle in cycles) / len(cycles)
                for index in range(period)]
    dc = sum(averaged) / period
    averaged = [value - dc for value in averaged]

    # Put the loop boundary at a low-slope point.  This is not a runtime fade:
    # it simply chooses the phase at which the already-periodic waveform wraps.
    phase = min(range(period), key=lambda index: abs(
        averaged[index] - averaged[(index - 1) % period]))
    return [_periodic_interpolate(averaged, phase + index)
            for index in range(period)]


def _prepare_base(name: str, source: list[float],
                  source_rate: int) -> tuple[list[float], list[float], tuple[int, int, int, int, int, int]]:
    samples = resample_linear(source, source_rate)
    peak = max((abs(value) for value in samples), default=0.0)
    if peak > 0.0:
        gain = min(TARGET_PEAK / peak, 1.0)
        samples = [value * gain for value in samples]

    if name not in SUSTAIN_CONFIG:
        raise AudioError(f"missing stable sustain configuration for {name}")
    start_fraction, end_fraction, period, cycle_count = SUSTAIN_CONFIG[name]
    sustain_start_source = round(len(samples) * start_fraction)
    sustain_end_source = round(len(samples) * end_fraction)
    if sustain_start_source <= 0 or sustain_end_source <= sustain_start_source:
        raise AudioError(f"{name}: invalid stable sustain window")
    stable_loop = _make_periodic_sustain(
        samples, sustain_start_source, sustain_end_source, period, cycle_count)
    base_frequency_hz = round(SAMPLE_RATE / period)
    # markers: attackEnd, sustainStart, sustainEnd(稳定段终点), releaseStart(原录音终点), period, baseHz
    markers = (sustain_start_source, sustain_start_source,
               sustain_end_source, len(samples), period, base_frequency_hz)
    return samples, stable_loop, markers


def make_asset(name: str, source: list[float], source_rate: int) -> tuple[list[int], tuple[int, int, int, int, int, int], list[int]]:
    samples, stable_loop, markers = _prepare_base(name, source, source_rate)
    pcm = [max(-32768, min(32767, round(value * 32767.0)))
           for value in samples]
    loop_pcm = [max(-32768, min(32767, round(value * 32767.0)))
                for value in stable_loop]
    return pcm, markers, loop_pcm


def _pitch_shift(samples: list[float], semitones: float) -> list[float]:
    """Duration-preserving pitch shift via rubberband."""
    with tempfile.TemporaryDirectory() as directory:
        input_path = Path(directory) / "input.wav"
        output_path = Path(directory) / "output.wav"
        pcm = [max(-32768, min(32767, round(value * 32767.0)))
               for value in samples]
        with wave.open(str(input_path), "wb") as out:
            out.setnchannels(1)
            out.setsampwidth(2)
            out.setframerate(SAMPLE_RATE)
            out.writeframes(struct.pack("<%dh" % len(pcm), *pcm))
        result = subprocess.run(
            ["rubberband", "-p", f"{semitones:.4f}",
             str(input_path), str(output_path)],
            capture_output=True, text=True)
        if result.returncode != 0:
            raise AudioError(f"rubberband failed: {result.stderr}")
        with wave.open(str(output_path), "rb") as source:
            if source.getframerate() != SAMPLE_RATE or source.getnchannels() != 1:
                raise AudioError("rubberband output format mismatch")
            raw = source.readframes(source.getnframes())
    return [value / 32768.0 for value in struct.unpack("<%dh" % (len(raw) // 2), raw)]


def _make_pitched_asset(name: str, samples: list[float],
                        base_loop: list[float],
                        base_markers: tuple[int, int, int, int, int, int],
                        note_index: int) -> tuple[list[int], tuple[int, int, int, int, int, int], list[int]]:
    base_freq = base_markers[5]
    note_freq = NOTE_FREQUENCIES[note_index]
    semitones = 12.0 * math.log2(note_freq / base_freq)
    pitched = _pitch_shift(samples, semitones)
    peak = max((abs(value) for value in pitched), default=0.0)
    if peak > 0.0:
        gain = min(TARGET_PEAK / peak, 1.0)
        pitched = [value * gain for value in pitched]

    period = round(SAMPLE_RATE / note_freq)
    base_period = len(base_loop)
    loop = [_interpolate(base_loop, index * base_period / period)
            for index in range(period)]
    scale = len(pitched) / max(1, len(samples))
    attack_end = max(0, min(len(pitched) - 1,
                            round(base_markers[0] * scale)))
    sustain_end = max(attack_end + 1, min(
        len(pitched) - 1, round(base_markers[2] * scale)))
    markers = (attack_end, attack_end, sustain_end, len(pitched),
               period, round(note_freq))
    pcm = [max(-32768, min(32767, round(value * 32767.0)))
           for value in pitched]
    loop_pcm = [max(-32768, min(32767, round(value * 32767.0)))
                for value in loop]
    return pcm, markers, loop_pcm


def format_array(name: str, values: list[int]) -> str:
    lines = [f"static const int16_t {name}[] PROGMEM = {{"]
    for offset in range(0, len(values), 16):
        lines.append("    " + ", ".join(str(value) for value in values[offset:offset + 16]) + ",")
    lines.append("};")
    return "\n".join(lines)


def generate(input_dir: Path, output: Path) -> None:
    bases: list[tuple[str, list[float], list[float], tuple[int, int, int, int, int, int]]] = []
    for name in SOURCE_NAMES:
        path = input_dir / f"{name}.wav"
        if not path.exists():
            raise AudioError(f"missing source file: {path}")
        source, source_rate = read_pcm(path)
        samples, stable_loop, markers = _prepare_base(name, source, source_rate)
        bases.append((name, samples, stable_loop, markers))

    chunks = [
        "#pragma once",
        "#include <stdint.h>",
        "#include <stddef.h>",
        "#ifdef ARDUINO",
        "#include <pgmspace.h>",
        "#else",
        "#ifndef PROGMEM\n#define PROGMEM\n#endif",
        "#endif",
        "namespace piano {",
        "struct AudioAsset { const int16_t* samples; const int16_t* loopSamples; uint32_t sampleCount; uint32_t attackEnd; uint32_t sustainStart; uint32_t sustainEnd; uint32_t releaseStart; uint16_t sustainPeriodSamples; uint16_t baseFrequencyHz; };",
        "constexpr uint32_t kAudioSampleRate = 22050;",
        "",
    ]
    pitched: list[tuple[str, int, list[int], tuple[int, int, int, int, int, int], list[int]]] = []
    for name, samples, stable_loop, markers in bases:
        for note_index in range(len(NOTE_NAMES)):
            pcm, note_markers, loop_pcm = _make_pitched_asset(
                name, samples, stable_loop, markers, note_index)
            pitched.append((name, note_index, pcm, note_markers, loop_pcm))
            chunks.append(format_array(
                f"kAudio_{name}_{NOTE_NAMES[note_index]}", pcm))
            chunks.append("")
            chunks.append(format_array(
                f"kAudio_{name}_{NOTE_NAMES[note_index]}_loop", loop_pcm))
            chunks.append("")
    chunks.append("static constexpr AudioAsset kPitchedAssets[] = {")
    for name, note_index, pcm, markers, _ in pitched:
        attack_end, sustain_start, sustain_end, release_start, sustain_period, base_hz = markers
        chunks.append(
            f"    {{kAudio_{name}_{NOTE_NAMES[note_index]}, "
            f"kAudio_{name}_{NOTE_NAMES[note_index]}_loop, {len(pcm)}, "
            f"{attack_end}, {sustain_start}, {sustain_end}, {release_start}, "
            f"{sustain_period}, {base_hz}}},")
    chunks.extend([
        "};",
        "constexpr uint8_t kAudioAssetCount = sizeof(kPitchedAssets) / sizeof(kPitchedAssets[0]);",
        "}  // namespace piano",
        "",
    ])
    output.write_text("\n".join(chunks), encoding="utf-8")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", type=Path, default=Path("sound"))
    parser.add_argument("--output", type=Path, default=Path("include/audio_assets.h"))
    parser.add_argument("--check-only", action="store_true", help="validate source files without writing")
    args = parser.parse_args()
    try:
        if args.check_only:
            for name in SOURCE_NAMES:
                source, rate = read_pcm(args.input / f"{name}.wav")
                _, markers, _ = make_asset(name, source, rate)
                print(f"{name}: {len(source)} source frames, loop {markers[1]}..{markers[2]}, base {markers[5]} Hz")
        else:
            args.output.parent.mkdir(parents=True, exist_ok=True)
            generate(args.input, args.output)
            print(f"wrote {args.output}")
    except AudioError as exc:
        parser.error(str(exc))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
