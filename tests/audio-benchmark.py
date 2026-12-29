"""Measure blocking OSS playback (silence) and capture (discarded) on live devices."""
import argparse
import csv
import math
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile


def percentiles(values):
    ordered = sorted(values)
    return [round(ordered[math.ceil(p * len(ordered) / 100) - 1], 3) for p in (50, 95, 99)]


def trial(binary, direction, device, rate, seconds, request):
    result = subprocess.run([binary, direction, device, str(rate), str(seconds),
                             str(request.bit_length() - 1)],
                            stdout=subprocess.PIPE, text=True, timeout=seconds + 10, check=True)
    header, *samples = result.stdout.splitlines()
    frames, fragments, size, elapsed, cpu, xruns = map(int, header.split())
    waits, queued = zip(*(map(int, row.split()) for row in samples))
    if min(queued) < 0 or fragments <= 0 or size <= 0 or elapsed <= 0:
        raise ValueError(f"Invalid OSS counters for {device}")
    total = frames * len(samples)
    return [direction, device, rate, request, fragments, size, total, round(elapsed / 1e9, 6),
            round(total * 1e9 / elapsed, 1), round(cpu * 100 / elapsed, 4),
            *percentiles(ns / 1e6 for ns in waits),
            *percentiles(n * 1000 / (rate * 4) for n in queued), xruns]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--play", action="append", default=[], metavar="DEVICE")
    parser.add_argument("--capture", action="append", default=[], metavar="DEVICE")
    parser.add_argument("--seconds", type=int, default=4, help="seconds per trial, excluding warmup")
    parser.add_argument("--rounds", type=int, default=3)
    parser.add_argument("--fragment-bytes", type=int, default=2048,
                        choices=[2 ** n for n in range(8, 15)], help="requested OSS fragment size")
    args = parser.parse_args()
    if not (args.play or args.capture):
        parser.error("supply at least one --play or --capture device")
    if not (1 <= args.seconds <= 600 and args.rounds >= 1):
        parser.error("use 1 to 600 seconds and at least one round")

    with tempfile.TemporaryDirectory() as directory:
        binary = Path(directory) / "benchmark"
        subprocess.run([os.environ.get("CC", "cc"), "-std=c99", "-O2", "-Wall",
                        *shlex.split(os.environ.get("CFLAGS", "")), "-Iinclude",
                        "-x", "c", "tests/audio/benchmark.inc", "-o", binary], check=True)
        writer = csv.writer(sys.stdout, lineterminator="\n")
        writer.writerow("round direction device hz request_bytes fragments fragment_bytes frames seconds fps "
                        "cpu_pct wait_p50_ms wait_p95_ms wait_p99_ms queue_p50_ms queue_p95_ms "
                        "queue_p99_ms xruns".split())
        for number in range(1, args.rounds + 1):
            for direction, paths in (("play", args.play), ("capture", args.capture)):
                for device in paths:
                    for rate in (48000, 44100):
                        row = trial(binary, direction, device, rate, args.seconds, args.fragment_bytes)
                        writer.writerow([number, *row])
                        sys.stdout.flush()


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        sys.exit(str(error))
