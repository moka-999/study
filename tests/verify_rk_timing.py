"""Check PC/RK timing mappings and the manual/startup scan on Cortex-M7."""
import argparse
from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path

from qemu_fixture import ROOT, b1_options, run_test


def trace(root, build, args):
    sources = ["App/protocol/pc/pc_request_schema.c", "App/protocol/pc/pc_test_message.c",
               "App/protocol/rk/frame.c", "App/protocol/common/crc.c",
               "App/tasks/rk/rk_timing_readback.c"]
    with redirect_stdout(StringIO()):
        run_test(build, args.compiler, b1_options(root),
                 [ROOT / "tests/test_rk_timing.c", *[root / s for s in sources]], args.qemu, "PASS: RK timing")
    return (build / "run.log").read_bytes()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reference-dir", type=Path, help="clean app-b1 checkout to compare against")
    parser.add_argument("--compiler", default="arm-none-eabi-gcc")
    parser.add_argument("--qemu", default="qemu-system-arm")
    args = parser.parse_args()
    if args.reference_dir:
        build = ROOT / "build/rk-timing-compare"
        candidate = trace(ROOT, build / "candidate", args)
        original = trace(args.reference_dir.resolve(), build / "original", args)
        if candidate != original:
            raise SystemExit(f"Timing UART or readback trace differs: see the two run.log files in {build}")
        print("PASS: identical app-b1 timing wire and readback traces")
    else:
        trace(ROOT, ROOT / "build/rk-timing", args)
    print("PASS: RK timing mappings, startup, manual writes, retries and timeouts")
