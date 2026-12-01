#!/usr/bin/env python3
"""Benchmark RADV compute image clears, copies, and resolves."""

import argparse
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

FORMATS = {"r8": 1, "r16f": 2, "rgba8": 4, "rgba16f": 8, "rgba32f": 16}


def configurations():
    for operation in ("clear_image", "copy", "resolve"):
        samples = (2, 4, 8) if operation == "resolve" else (1, 2, 4, 8)
        for fmt, bpe in FORMATS.items():
            for count in samples:
                test = f"vkd.imgbw.{operation}.2d.1layers.{fmt}.{count}s"
                for multiplier in (1, 2, 4, 8, 16):
                    for wave in (32, 64):
                        yield test, bpe * multiplier, wave


def main():
    parser = argparse.ArgumentParser(
        description=__doc__,
        epilog="Pass gpu-ratemeter options after the output directory, e.g. -- -llc-size=32M -exec-size=64M.",
    )
    parser.add_argument("output_dir", type=Path)
    parser.add_argument("--binary", default="build/gpu-ratemeter")
    args, benchmark_args = parser.parse_known_args()
    if benchmark_args[:1] == ["--"]:
        benchmark_args = benchmark_args[1:]
    if not any(arg.startswith("-llc-size=") and arg != "-llc-size=" for arg in benchmark_args):
        parser.error("pass -llc-size=SIZE, e.g. -llc-size=32M")
    if any(arg.startswith("-output=") for arg in benchmark_args):
        parser.error("use output_dir instead of -output=")

    args.output_dir.mkdir(parents=True, exist_ok=True)
    failures = []
    with TemporaryDirectory(dir=args.output_dir) as staging:
        for test, bpl, wave in configurations():
            name = f"{test}.bpl{bpl}.wave{wave}.csv"
            result = args.output_dir / name
            if result.exists():
                continue

            pending = Path(staging) / name

            env = dict(os.environ,
                       radv_image_meta_path="2",
                       AC_CS_BLIT_BPL=str(bpl),
                       AC_CS_BLIT_WAVE_SIZE=str(wave))

            cmd = [args.binary, "-no-validator", *benchmark_args, f"-output={pending}", test]
            print(name, flush=True)
            run = subprocess.run(cmd, env=env)
            if run.returncode or not pending.is_file() or not pending.stat().st_size:
                failures.append(name)
                continue
            pending.replace(result)

    if failures:
        print("Failed configurations:", *failures, sep="\n", file=sys.stderr)
    return bool(failures)


if __name__ == "__main__":
    sys.exit(main())
