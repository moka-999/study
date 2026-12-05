"""Exercise the real 8890 handler on QEMU with a test flash and socket boundary."""
import argparse
import json
from pathlib import Path
import shlex
import subprocess

from qemu_fixture import ROOT, b1_options, run_test


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, help="reuse options from an existing firmware Ninja build")
    parser.add_argument("--compiler", default="arm-none-eabi-gcc")
    parser.add_argument("--qemu", default="qemu-system-arm")
    args = parser.parse_args()
    compiler, options = args.compiler, b1_options(ROOT)
    if args.build:
        database = subprocess.check_output(["ninja", "-C", str(args.build), "-t", "compdb"], encoding="utf-8")
        row = next(row for row in json.loads(database)
                   if row["file"].replace("\\", "/").endswith("/b1_maintenance.c"))
        parts = [word.strip('"') for word in shlex.split(row["command"], posix=False)]
        compiler, options = parts[0], [word for word in parts if word.startswith(
            ("-I", "-D", "-mcpu=", "-mfpu=", "-mfloat-abi="))]
    sources = [ROOT / name for name in ("tests/test_maintenance_app.c", "App/protocol/pc/pc_protocol.c",
                                        "App/protocol/pc/pc_command_response.c",
                                        "Middlewares/Third_Party/cJSON/cJSON.c")]
    run_test(ROOT / "build/maintenance-app-test", compiler, options, sources, args.qemu,
             "PASS: maintenance immediate health")


if __name__ == "__main__":
    main()
