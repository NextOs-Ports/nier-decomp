#!/usr/bin/env python3
"""Summarize a flip interval CSV and a private stereo PCM16 WAV recording."""
import argparse
import csv
import json
import math
import struct
import wave


def percentile(values, fraction):
    pos = (len(values) - 1) * fraction
    left = math.floor(pos)
    return values[left] + (pos - left) * (values[math.ceil(pos)] - values[left])


def frames(path, start, end):
    with open(path, newline="") as stream:
        rows = csv.DictReader(stream)
        intervals = []
        origin = None
        for row in rows:
            timestamp = float(row["flip_s"])
            if origin is None:
                origin = timestamp
            if start <= timestamp - origin < end:
                intervals.append(float(row["interval_ms"]))
    if not intervals or min(intervals) <= 0:
        raise ValueError("window has no valid displayed intervals")
    ordered = sorted(intervals)
    return {
        "frames": len(intervals),
        "fps": round(len(intervals) * 1000 / sum(intervals), 2),
        "p50_ms": round(percentile(ordered, 0.50), 2),
        "p95_ms": round(percentile(ordered, 0.95), 2),
        "p99_ms": round(percentile(ordered, 0.99), 2),
        "max_ms": round(ordered[-1], 2),
        "over_100_5_ms": sum(value > 100.5 for value in intervals),
    }


def audio(path):
    with wave.open(path, "rb") as stream:
        if stream.getsampwidth() != 2 or stream.getnchannels() != 2:
            raise ValueError("expected stereo PCM16 WAV")
        rate = stream.getframerate()
        threshold = math.ceil(rate / 1000)
        frames_read = zero_frames = run = 0
        gaps = []
        while chunk := stream.readframes(16384):
            for left, right in struct.iter_unpack("<hh", chunk):
                if left == 0 and right == 0:
                    zero_frames += 1
                    run += 1
                else:
                    if run >= threshold and run < frames_read:
                        gaps.append(run)
                    run = 0
                frames_read += 1
        if not frames_read:
            raise ValueError("empty recording")
        return {
            "seconds": round(frames_read / rate, 4),
            "zero_percent": round(100 * zero_frames / frames_read, 3),
            "interior_gaps_at_least_1ms": len(gaps),
            "interior_silence_ms": round(1000 * sum(gaps) / rate, 2),
            "longest_gap_ms": round(1000 * max(gaps, default=0) / rate, 2),
        }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("csv")
    parser.add_argument("wav")
    parser.add_argument("--start", type=float, required=True, help="seconds from first recorded flip")
    parser.add_argument("--end", type=float, required=True)
    args = parser.parse_args()
    print(json.dumps({"display": frames(args.csv, args.start, args.end), "audio": audio(args.wav)}, indent=2))
