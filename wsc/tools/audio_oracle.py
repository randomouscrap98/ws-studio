#!/usr/bin/env python3
"""Compare GB and WSC audio, one driver tick at a time.

Both libretro cores are run with wsrun's WAV capture.  Song runs also record
the virtual APU write stream, whose hUGE_init marker gives the song's start
frame and whose group count gives the number of driver ticks in the capture.
The start frame is turned into a sample position by the per-frame audio log;
the first audible sample then anchors tick zero.

Tolerances (stated before measuring, from the mapping formulas):
  * pitch: median relative error <= 3%, 95th percentile <= 6%.  The WSC
    divisor is rounded to an integer sample period; the worst case over
    hUGE's note table is 0.5/24 = 2.1% on the pulse channels (plus pitch
    estimator error).  Wave-channel notes below B0 are clamped (the WSC
    cannot go below 46.9 Hz) and are reported separately.
  * amplitude: median <= 1.5 dB, 95th percentile <= 3 dB after one global
    gain fit.  A GB envelope step is 1/16 = 0.56 dB at full scale; the 3 dB
    allowance covers both that and the 4-bit WSC volume step.

Usage:
    audio_oracle.py --config wsc/oracle/audio/audio-outside-mix.json
    audio_oracle.py --all
"""

import argparse
import array
import json
import math
import struct
import sys
import wave
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import apu_oracle  # noqa: E402
import gbdiff  # noqa: E402

PITCH_MEDIAN_TOL = 0.03
PITCH_P95_TOL = 0.06
ENVELOPE_MEDIAN_DB = 1.5
ENVELOPE_P95_DB = 3.0
MIN_CONFIDENCE = 0.45
PITCH_MIN_HZ = 50.0
PITCH_MAX_HZ = 1200.0
ANALYSIS_RATE = 8000
RMS_FLOOR = 50.0            # ~ -56 dBFS; below this the tick is a note edge
ONSET_THRESHOLD = 200.0     # ~ -44 dBFS
WATCH_MAGIC = b"GBWATCH\x00"
AUDIO_MAGIC = b"GBAUDIO\x00"


class AudioError(Exception):
    pass


def read_wav(path):
    try:
        wav = wave.open(str(path), "rb")
    except (OSError, wave.Error) as exc:
        raise AudioError("cannot read {}: {}".format(path, exc)) from exc
    if wav.getnchannels() != 2 or wav.getsampwidth() != 2:
        raise AudioError("{} is not 16-bit stereo".format(path))
    rate = wav.getframerate()
    frames = wav.getnframes()
    raw = wav.readframes(frames)
    wav.close()
    values = array.array("h")
    values.frombytes(raw)
    if sys.byteorder != "little":
        values.byteswap()
    mono = array.array("f", [0.0]) * frames
    for i in range(frames):
        mono[i] = 0.5 * (values[2 * i] + values[2 * i + 1])
    return mono, rate


def read_audio_log(path):
    try:
        data = Path(path).read_bytes()
    except OSError as exc:
        raise AudioError("cannot read {}: {}".format(path, exc)) from exc
    if len(data) < 24 or data[:8] != AUDIO_MAGIC:
        raise AudioError("{} is not a wsrun audio log".format(path))
    version, rate, channels, count = struct.unpack("<IIII", data[8:24])
    if version != 1 or channels != 2:
        raise AudioError("unsupported audio log in {}".format(path))
    if len(data) < 24 + 4 * count:
        raise AudioError("truncated audio log {}".format(path))
    return rate, list(struct.unpack("<" + "I" * count, data[24:24 + 4 * count]))


def read_watch(path):
    try:
        data = Path(path).read_bytes()
    except OSError as exc:
        raise AudioError("cannot read {}: {}".format(path, exc)) from exc
    if len(data) < 24 or data[:8] != WATCH_MAGIC:
        raise AudioError("{} is not a wsrun watch log".format(path))
    version, width, initial, count = struct.unpack("<IIII", data[8:24])
    if version != 2:
        raise AudioError("unsupported watch log in {}".format(path))
    if len(data) < 24 + 8 * count:
        raise AudioError("truncated watch log {}".format(path))
    values = struct.unpack("<" + "I" * (2 * count), data[24:24 + 8 * count])
    changes = [(values[2 * i], values[2 * i + 1]) for i in range(count)]
    mask = (1 << (8 * width)) - 1
    return initial, changes, mask


def cumulative_ticks(initial, changes, mask, frame):
    total = 0
    previous = initial & mask
    for f, value in changes:
        if f > frame:
            break
        total += (value - previous) & mask
        previous = value & mask
    return total


def resample(mono, rate, target=ANALYSIS_RATE):
    """Decimate with a box low-pass (first null at 2 kHz).  A plain box over
    one output sample passes the sharp edges of a 1/8-duty WSC pulse and the
    resulting alias makes autocorrelation pick the wrong period."""
    if rate == target:
        return array.array("f", mono)
    step = rate / target
    width = max(1, int(rate / 2000.0))
    length = int(len(mono) / step)
    out = array.array("f", [0.0]) * length
    for i in range(length):
        centre = i * step
        a = max(0, int(centre - width * 0.5))
        b = min(len(mono), int(centre + width * 0.5) + 1)
        total = 0.0
        for j in range(a, b):
            total += mono[j]
        out[i] = total / max(1, b - a)
    return out


def rms_between(mono, start, end):
    start = max(0, int(start))
    end = min(len(mono), int(end))
    if end <= start:
        return 0.0
    total = 0.0
    for value in mono[start:end]:
        total += value
    mean = total / (end - start)
    energy = 0.0
    for value in mono[start:end]:
        delta = value - mean
        energy += delta * delta
    return math.sqrt(energy / (end - start))


def autocorr_curve(segment, rate, min_hz=40.0, max_hz=2200.0):
    """Normalised autocorrelation for lags covering min_hz..max_hz."""
    n = len(segment)
    if n < 64:
        return None
    mean = sum(segment) / n
    x = [value - mean for value in segment]
    energy = sum(value * value for value in x)
    if energy <= 1e-6:
        return None
    min_lag = max(2, int(rate / max_hz))
    max_lag = min(n - 2, int(rate / min_hz))
    if max_lag <= min_lag:
        return None
    curve = []
    for lag in range(min_lag, max_lag + 1):
        num = 0.0
        e1 = 0.0
        e2 = 0.0
        for i in range(n - lag):
            a = x[i]
            b = x[i + lag]
            num += a * b
            e1 += a * a
            e2 += b * b
        denom = math.sqrt(e1 * e2)
        curve.append(num / denom if denom > 0 else 0.0)
    return curve


def curve_score(gb, ws, scale):
    score = 0.0
    count = 0
    for i, value in enumerate(gb):
        pos = i * scale
        index = int(pos)
        frac = pos - index
        if index + 1 >= len(ws):
            break
        score += value * (ws[index] * (1.0 - frac) + ws[index + 1] * frac)
        count += 1
    return score / count if count else 0.0


def pitch_scale(gb, ws):
    """Ratio WSC/GB of the autocorrelation period (equivalently of pitch,
    because the curves are normalised and only scaled in lag).  Falls back
    from a coarse to a fine search so the resolution is 0.1%."""
    best_score = -1.0
    best = 1.0
    scale = 0.6
    while scale <= 1.4001:
        score = curve_score(gb, ws, scale)
        if score > best_score:
            best_score = score
            best = scale
        scale += 0.01
    centre = best
    for i in range(-10, 11):
        scale = centre + i * 0.001
        if scale <= 0:
            continue
        score = curve_score(gb, ws, scale)
        if score > best_score:
            best_score = score
            best = scale
    return best, best_score


def detect_onset(mono, lo, hi, threshold=ONSET_THRESHOLD):
    lo = max(0, int(lo))
    hi = min(len(mono), int(hi))
    for i in range(lo, hi):
        if abs(mono[i]) >= threshold:
            return i
    return None


def tick_series(mono, rate, onset, tick_rate, first, count, want_pitch,
                tick_samples=None):
    """Return (rms[], pitch_curves[]) for tick indices first..first+count-1."""
    rms = []
    curves = []
    ds = resample(mono, rate) if want_pitch else None
    fallback = rate / tick_rate
    for k in range(first, first + count):
        if tick_samples is not None and k < len(tick_samples):
            t0 = tick_samples[k]
            t1 = (tick_samples[k + 1] if k + 1 < len(tick_samples)
                  else t0 + fallback)
            if t1 <= t0:
                t1 = t0 + fallback
        else:
            t0 = onset + k * rate / tick_rate
            t1 = onset + (k + 1) * rate / tick_rate
        value = rms_between(mono, t0, t1)
        rms.append(value)
        if want_pitch and value >= RMS_FLOOR:
            centre = 0.5 * (t0 + t1)
            c = int(centre * ANALYSIS_RATE / rate)
            lo = max(0, c - 512)
            hi = min(len(ds), c + 512)
            curves.append(autocorr_curve(ds[lo:hi], ANALYSIS_RATE))
        else:
            curves.append(None)
    return rms, curves


def percentile(values, p):
    if not values:
        return 0.0
    values = sorted(values)
    index = int(round((len(values) - 1) * p))
    return values[max(0, min(len(values) - 1, index))]


def compare_features(label, gb, wsc, want_pitch, detail):
    gb_rms, gb_curves = gb
    ws_rms, ws_curves = wsc
    n = min(len(gb_rms), len(ws_rms))
    if n == 0:
        raise AudioError("{}: no ticks to compare".format(label))

    def is_edge(seq, k):
        if k <= 0 or k >= len(seq) - 1:
            return True
        def db(a, b):
            return abs(20.0 * math.log10(max(b, 1e-6) / max(a, 1e-6)))
        return (db(seq[k - 1], seq[k]) > 3.0 or
                db(seq[k], seq[k + 1]) > 3.0)

    floor_gb = max(RMS_FLOOR, 0.10 * max(gb_rms))
    floor_ws = max(RMS_FLOOR, 0.10 * max(ws_rms))
    usable = [k for k in range(n)
              if gb_rms[k] >= floor_gb and ws_rms[k] >= floor_ws
              and not is_edge(gb_rms, k) and not is_edge(ws_rms, k)]
    if len(usable) < max(4, n // 200):
        raise AudioError("{}: only {} audible ticks on both sides".format(
            label, len(usable)))

    gain_num = 0.0
    gain_den = 0.0
    for k in usable:
        gain_num += ws_rms[k] * gb_rms[k]
        gain_den += gb_rms[k] * gb_rms[k]
    if gain_den <= 0 or gain_num <= 0:
        raise AudioError("{}: WSC channel is silent".format(label))
    gain = gain_num / gain_den

    db_errors = []
    for k in usable:
        db_errors.append(abs(20.0 * math.log10(
            ws_rms[k] / (gain * gb_rms[k]))))
    db_median = percentile(db_errors, 0.5)
    db_p95 = percentile(db_errors, 0.95)

    pitch_errors = []
    if want_pitch:
        for k in usable:
            scales = []
            for j in (k - 1, k, k + 1):
                if j < 0 or j >= n:
                    continue
                left = gb_curves[j]
                right = ws_curves[j]
                if left is None or right is None:
                    continue
                scale, score = pitch_scale(left, right)
                if score >= 0.02:
                    scales.append(scale)
            if not scales:
                continue
            # A 64 ms pitch window that straddles a note change does not
            # define one fundamental.  Keep only ticks whose neighbouring
            # windows agree; sparse channels fall back to their single
            # valid window.
            if len(scales) >= 3 and max(scales) - min(scales) > 0.02:
                continue
            pitch_errors.append(abs(percentile(scales, 0.5) - 1.0))
        if len(pitch_errors) < max(4, len(usable) // 20):
            raise AudioError(
                "{}: only {} comparable pitch windows (of {} audible ticks)"
                .format(label, len(pitch_errors), len(usable)))
        p_median = percentile(pitch_errors, 0.5)
        p_p95 = percentile(pitch_errors, 0.95)
    else:
        p_median = p_p95 = 0.0

    ok = True
    if db_median > ENVELOPE_MEDIAN_DB or db_p95 > ENVELOPE_P95_DB:
        ok = False
    if want_pitch and (p_median > PITCH_MEDIAN_TOL or p_p95 > PITCH_P95_TOL):
        ok = False

    detail.append(
        "  {}: {} ticks, gain {:.2f}x, envelope median {:.2f} dB "
        "p95 {:.2f} dB{}".format(
            label, len(usable), gain, db_median, db_p95,
            ", pitch median {:.2f}% p95 {:.2f}% ({} windows)".format(
                100 * p_median, 100 * p_p95, len(pitch_errors))
            if want_pitch else ", pitch excluded (noise/not requested)"))
    if not ok:
        detail.append(
            "  {}: FAIL (limits: pitch median <= {:.0f}%, p95 <= {:.0f}%, "
            "envelope median <= {:.1f} dB, p95 <= {:.1f} dB)".format(
                label, 100 * PITCH_MEDIAN_TOL, 100 * PITCH_P95_TOL,
                ENVELOPE_MEDIAN_DB, ENVELOPE_P95_DB))
    return ok


def ensure_side(config, side, workdir):
    variant = gbdiff.load_variant(config)
    if variant:
        wsc_rom, wsc_elf = gbdiff.ensure_variant_wsc_rom(variant)
    else:
        gbdiff.ensure_wsc_rom()
        wsc_rom, wsc_elf = gbdiff.WSC_ROM, gbdiff.WSC_ELF
    rom, noi = gbdiff.prepare_gb_project(config, workdir, variant)
    gb_symbols = gbdiff.parse_noi(noi)
    wsc_symbols = gbdiff.wsc_symbols(wsc_elf)
    return rom, gb_symbols, wsc_rom, wsc_symbols


def run_song_side(config, side, workdir, artifacts):
    rom, gb_symbols, wsc_rom, wsc_symbols = artifacts
    frames = int(config["frames"] if side == "gb" else config["wscFrames"])
    audio = workdir / (side + ".wav")
    log = workdir / (side + ".audiolog")
    trace = workdir / (side + ".apu")
    watch_path = workdir / (side + ".ticks")

    if side == "gb":
        counter = gb_symbols["_hUGE_mute_mask"] + 1
        init = gb_symbols["_hUGE_init"]
        dosound = gb_symbols["_hUGE_dosound"]
        args = [
            gbdiff.WSRUN, "--core", gbdiff.GB_CORE, "--rom", rom,
            "--frames", str(frames),
            "--audio-out", audio, "--audio-log", log,
            "--apu-trace", trace,
            "--apu-counter", "{}:{}:{}".format(counter, init, dosound),
            "--watch", "{}:1".format(gbdiff.gb_ram_offset(counter, 0x8000)),
            "--watch-out", watch_path,
        ]
    else:
        head = wsc_symbols["huge_apu_log_head"]
        ring = wsc_symbols["huge_apu_log"]
        args = [
            gbdiff.WSRUN, "--core", gbdiff.WSC_CORE, "--rom", wsc_rom,
            "--boot-id", str(config["wsc"]["bootId"]),
            "--frames", str(frames),
            "--audio-out", audio, "--audio-log", log,
            "--apu-trace", trace,
            "--apu-head", str(head),
            "--apu-ring", "{}:{}".format(ring, apu_oracle.APU_LOG_SIZE),
            "--watch", "{}:2".format(wsc_symbols["huge_driver_ticks"]),
            "--watch-out", watch_path,
        ]
    gbdiff.run(args, what="{} audio run".format(side.upper()))
    records = apu_oracle.load_trace(trace)
    marker_index, _markers = apu_oracle.choose_start(records, "last")
    tick_records = records[marker_index:]
    mono, rate = read_wav(audio)
    log_rate, run_samples = read_audio_log(log)
    start_frame = tick_records[0]["engine_tick"]
    lo = run_samples[start_frame - 1] if start_frame > 0 else 0
    hi_index = min(len(run_samples) - 1, start_frame + 10)
    hi = run_samples[hi_index] if hi_index >= 0 else len(mono)
    onset = detect_onset(mono, lo, hi)
    if onset is None:
        onset = lo + (hi - lo) // 2
    initial, changes, mask = read_watch(watch_path)
    total = cumulative_ticks(initial, changes, mask, 1 << 30)
    at_start = cumulative_ticks(initial, changes, mask, start_frame)
    tick_count = total - at_start
    end = len(mono)
    if end <= onset:
        raise AudioError("{}: audio ended before the song".format(side))
    if tick_count <= 0:
        raise AudioError("{}: no driver ticks after the song marker".format(side))
    tick_rate = tick_count * rate / (end - onset)

    tick_samples = None
    if side == "wsc":
        # The accumulator calls the driver from the engine loop, so a tick
        # lands at a frame boundary rather than on an even 1/64 s grid.
        # Use the watched per-frame tick counter to recover the real times.
        tick_samples = []
        cumulative = 0
        previous = initial & mask
        frames = []
        for frame, value in changes:
            cumulative += (value - previous) & mask
            previous = value & mask
            frames.append((frame, cumulative))
        base = at_start
        for frame, cumulative in frames:
            if frame <= start_frame:
                continue
            added = cumulative - base
            if added <= 0:
                continue
            position = run_samples[frame - 1] if frame > 0 else 0
            for _ in range(added):
                tick_samples.append(position)
            base = cumulative
        if tick_samples:
            offset = onset - tick_samples[0]
            tick_samples = [value + offset for value in tick_samples]
        else:
            tick_samples = None

    return mono, rate, onset, tick_rate, tick_count, tick_samples


def run_effect_side(config, side, workdir, artifacts):
    rom, gb_symbols, wsc_rom, wsc_symbols = artifacts
    frames = int(config["frames"] if side == "gb" else config["wscFrames"])
    audio = workdir / (side + ".wav")
    log = workdir / (side + ".audiolog")
    watch_path = workdir / (side + ".watch")

    if side == "gb":
        sfx_bank = gb_symbols["_sfx_play_bank"]
        args = [gbdiff.WSRUN, "--core", gbdiff.GB_CORE, "--rom", rom,
                "--frames", str(frames),
                "--audio-out", audio, "--audio-log", log,
                "--watch", "{}:1".format(
                    gbdiff.gb_ram_offset(sfx_bank, 0x8000)),
                "--watch-out", watch_path]
    else:
        sfx_bank = wsc_symbols["sfx_play_bank"]
        args = [gbdiff.WSRUN, "--core", gbdiff.WSC_CORE, "--rom", wsc_rom,
                "--boot-id", str(config["wsc"]["bootId"]),
                "--frames", str(frames),
                "--audio-out", audio, "--audio-log", log,
                "--watch", "{}:1".format(sfx_bank),
                "--watch-out", watch_path]
    gbdiff.run(args, what="{} audio run".format(side.upper()))

    mono, rate = read_wav(audio)
    log_rate, run_samples = read_audio_log(log)
    initial, changes, _mask = read_watch(watch_path)
    starts = []
    previous = initial
    for frame, value in changes:
        if previous == 0xFF and value != 0xFF:
            starts.append(frame)
        previous = value
    if not starts:
        raise AudioError("{}: sound effect never started".format(side))
    # One effect per route: a short scene-init blip can also set the bank
    # field, so use the last 0xFF -> playing transition.
    start_frame = starts[-1]
    lo = run_samples[start_frame - 1] if start_frame > 0 else 0
    hi_index = min(len(run_samples) - 1, start_frame + 2)
    hi = run_samples[hi_index] if hi_index >= 0 else len(mono)
    if config.get("shared"):
        # An effect over music has no silent onset.  The SFX player runs from
        # the 256 Hz timer, so its first write is inside the watched frame;
        # the middle of that frame is the best sample-level estimate.
        onset = lo + (hi - lo) * 0.5
    else:
        onset = detect_onset(mono, lo, hi)
        if onset is None:
            onset = lo
    return mono, rate, onset, lo, start_frame


def align_envelopes(gb, gb_rate, gb_onset, ws, ws_rate, ws_onset, tick_rate,
                    span_ticks=12):
    """Find the WSC sample offset that best matches the GB RMS envelope."""
    step = 0.002
    span = int(span_ticks * (1.0 / tick_rate) / step)
    best = 0
    best_score = -1.0
    gb_env = []
    for i in range(span):
        a = gb_onset + i * step * gb_rate
        b = gb_onset + (i + 1) * step * gb_rate
        gb_env.append(rms_between(gb, a, b))
    for shift in range(-60, 61):
        offset = shift * 0.002
        score = 0.0
        for i in range(span):
            a = ws_onset + offset * ws_rate + i * step * ws_rate
            b = a + step * ws_rate
            score += gb_env[i] * rms_between(ws, a, b)
        if score > best_score:
            best_score = score
            best = shift
    return best * step


def run_config(path, verbose=False):
    config = json.loads(Path(path).read_text())
    workdir = gbdiff.ensure_dir(gbdiff.BUILD / "audio" / config["name"])
    gbdiff.ensure_wsrun()
    gbdiff.ensure_gb_core()
    artifacts = ensure_side(config, "gb", workdir)

    detail = []
    if config.get("kind") == "song":
        gb = run_song_side(config, "gb", workdir, artifacts)
        ws = run_song_side(config, "wsc", workdir, artifacts)
        count = int(config.get("ticks", 900))
        first = int(config.get("skipTicks", 0))
        available = min(gb[4], ws[4]) - first
        if available < count:
            raise AudioError(
                "{}: only {} song ticks after skip (wanted {})".format(
                    config["name"], available, count))
        want_pitch = bool(config.get("pitch", True))
        gb_feat = tick_series(gb[0], gb[1], gb[2], gb[3], first, count,
                              want_pitch, gb[5])
        ws_feat = tick_series(ws[0], ws[1], ws[2], ws[3], first, count,
                              want_pitch, ws[5])
        if verbose:
            detail.append(
                "  GB start sample {}, rate {:.2f} ticks/s; WSC start sample "
                "{}, rate {:.2f} ticks/s".format(
                    int(gb[2]), gb[3], int(ws[2]), ws[3]))
        ok = compare_features(config["name"], gb_feat, ws_feat, want_pitch,
                              detail)
        detail.append("  tempo: GB {:.2f} ticks/s, WSC {:.2f} ticks/s".format(
            gb[3], ws[3]))
    else:
        gb = run_effect_side(config, "gb", workdir, artifacts)
        ws = run_effect_side(config, "wsc", workdir, artifacts)
        count = int(config.get("ticks", 60))
        first = 0
        gb_onset, ws_onset = gb[2], ws[2]
        # Skip the attack transient.  An effect over music needs two more
        # ticks because its frame-level start estimate has one frame of
        # uncertainty on each side.
        first = 4 if config.get("shared") else 2
        want_pitch = bool(config.get("pitch", True))
        gb_feat = tick_series(gb[0], gb[1], gb_onset, 64.0, first, count,
                              want_pitch)
        ws_feat = tick_series(ws[0], ws[1], ws_onset, 64.0, first, count,
                              want_pitch)
        ok = compare_features(config["name"], gb_feat, ws_feat, want_pitch,
                              detail)

    print("== {}".format(Path(path).name))
    for line in detail:
        print(line)
    return ok


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--config", action="append", default=[])
    parser.add_argument("--all", action="store_true")
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args(argv)

    configs = [Path(p) for p in args.config]
    if args.all:
        configs.extend(sorted((gbdiff.ORACLE_DIR / "audio").glob("*.json")))
    if not configs:
        parser.error("give --config FILE or --all")

    failed = False
    try:
        for path in configs:
            if not path.is_absolute():
                path = (gbdiff.ROOT / path).resolve()
            if not run_config(path, args.verbose):
                failed = True
    except (AudioError, gbdiff.OracleError, apu_oracle.ApuError) as exc:
        print("audio_oracle: {}".format(exc), file=sys.stderr)
        return 1
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
