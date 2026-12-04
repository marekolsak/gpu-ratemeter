#!/usr/bin/env python3
"""Benchmark RADV compute image clears, copies, and resolves."""

import argparse
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

FORMATS = {"r8": 1, "r16f": 2, "rgba8": 4, "rgba16f": 8, "rgba32f": 16}


def configurations(has_fmask):
    for operation in ("clear_image", "copy", "resolve"):
        samples = (2, 4, 8) if operation == "resolve" else (1, 2, 4, 8)
        for fmt, bpe in FORMATS.items():
            for count in samples:
                test = f"vkd.imgbw.{operation}.2d.1layers.{fmt}.{count}s"
                # GENERAL disables sample-zero clears so we measure writes to every sample.
                use_general = has_fmask and operation == "clear_image" and count > 1
                dst_samples = 1 if operation == "resolve" else count
                for multiplier in (1, 2, 4, 8, 16):
                    if has_fmask and multiplier < dst_samples:
                        continue
                    for wave in (32, 64):
                        yield test, bpe * multiplier, wave, use_general


def main():
    parser = argparse.ArgumentParser(
        description=__doc__,
        epilog="Example benchmark options: -- -llc-size=32M -exec-size=64M -device=1",
    )
    parser.add_argument("output_dir", type=Path)
    parser.add_argument("--binary", default="build/gpu-ratemeter")
    parser.add_argument("-fmask", choices=("yes", "no"), required=True,
                        help="whether the GPU has FMASK")
    parser.add_argument("-device", type=int, metavar="N", help="Vulkan device index")
    args, benchmark_args = parser.parse_known_args()
    if benchmark_args[:1] == ["--"]:
        benchmark_args = benchmark_args[1:]
    for arg in benchmark_args:
        name, _, value = arg.partition("=")
        if name not in ("-llc-size", "-exec-size", "-device") or not value:
            parser.error(f"expected -llc-size=SIZE, -exec-size=SIZE, or -device=N, got {arg!r}")
    if not any(arg.startswith("-llc-size=") for arg in benchmark_args):
        parser.error("pass -llc-size=SIZE, e.g. -llc-size=32M")

    if args.device is not None:
        benchmark_args.insert(0, f"-device={args.device}")

    args.output_dir.mkdir(parents=True, exist_ok=True)
    failures = []
    with TemporaryDirectory(dir=args.output_dir) as staging:
        for test, bpl, wave, use_general in configurations(args.fmask == "yes"):
            name = f"{test}.bpl{bpl}.wave{wave}.csv"
            result = args.output_dir / name
            if result.exists():
                continue

            pending = Path(staging) / name

            env = dict(os.environ,
                       radv_image_meta_path="2",
                       AC_CS_BLIT_BPL=str(bpl),
                       AC_CS_BLIT_WAVE_SIZE=str(wave))

            cmd = [args.binary, "-no-validator", *benchmark_args]
            if use_general:
                cmd.append("-general")
            cmd.extend([f"-output={pending}", test])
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
