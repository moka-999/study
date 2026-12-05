"""Compare the candidate with the original app-b1 firmware using the same inputs.

Uses a temporary local checkout of 8d76af6 by default. Pass --reference-dir to
reuse a clean checkout. Each side supplies its own production sources and headers.
"""
import argparse
from itertools import product
from pathlib import Path
import subprocess
import sys
import tempfile

from qemu_fixture import ROOT, b1_options, run_test

BASE = "8d76af6e7606244b4318703b049373966b9a9454"


def crc16(data):
    crc = 0xffff
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ (0xa001 if crc & 1 else 0)
    return crc.to_bytes(2, "little")


def field(kind, value):
    return kind.to_bytes(2, "big") + len(value).to_bytes(2, "big") + value


def spi_frame(payload):
    header = b"\x5a" + len(payload).to_bytes(2, "big")
    body = bytes(range(8)) + payload
    return header + crc16(header) + body + crc16(body) + b"\xa5"


def spi_inputs():
    cmd = field(0x5000, b"\x04\x00")
    extra = field(0x7777, b"")
    fields = (cmd, field(0x5000, b"\x05\x00"), field(0x5000, b""), field(0x3003, b"\x01"),
              field(0x3003, b"\x16"), field(0xa005, b"\x02\x01"), field(0xa005, b"\x03\x00"),
              field(0xa005, b"\x01\x01\x01\x00"), field(0x3002, b"\x00"),
              field(0x3004, b"\x01"), field(0x5001, b"\x04\x00"), extra)
    for count in range(4):
        for items in product(fields, repeat=count):
            yield spi_frame(b"".join(items))
    for count in (14, 15, 16, 17):
        yield spi_frame(cmd + extra * count)
    longest = spi_frame(cmd + field(0x7777, bytes(1014)))
    for n in range(len(longest) + 1):
        yield longest[:n]
    yield longest + b"\xff"
    for offset in (0, 1, 2, 3, 4, -3, -2, -1):
        modified = bytearray(longest)
        modified[offset] ^= 1
        yield modified


def compare_spi(ref, scratch, host_cc):
    samples = list(spi_inputs())
    stdin = "".join(s.hex() + "\n" for s in samples)
    outputs = []
    responses = []
    for label, source in (("original", ref), ("candidate", ROOT)):
        b2 = source / "App/protocol/b2"
        common = source / "App/protocol/common"
        exe = scratch / (label + ".exe")
        subprocess.run([host_cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-I" + str(b2),
                        "-I" + str(common), str(ROOT / "tests/support/b2_probe.c"),
                        str(b2 / "b2_protocol.c"), str(b2 / "b2_state_machine.c"),
                        str(common / "crc.c"), "-o", str(exe)], check=True)
        rows = subprocess.check_output([str(exe)], input=stdin, text=True).splitlines()
        if len(rows) != len(samples):
            raise RuntimeError(f"{label} returned {len(rows)} results for {len(samples)} B2 inputs")
        outputs.append(rows)
        responses.append(subprocess.check_output([str(exe), "responses"], text=True).splitlines())
    for i, (old, new) in enumerate(zip(*outputs)):
        if old != new:
            raise RuntimeError(f"B2 input {i}: {samples[i].hex()}\noriginal {old}\ncandidate {new}")
    if len(responses[0]) != 180 or responses[0] != responses[1]:
        raise RuntimeError("B2 response status, bytes, capacity or station validation changed")
    print(f"PASS: {len(samples)} B2 transactions and {len(responses[0])} response cases match app-b1", flush=True)


def compare_console(ref, scratch, cc, qemu):
    for label, source in (("original", ref), ("candidate", ROOT)):
        units = [source / "Core/Src/log_console.c", source / "App/tasks/console/net_console.c"]
        if source == ROOT:
            units.append(ROOT / "App/tasks/console/console_input.c")
        run_test(scratch / ("console-" + label), cc, b1_options(source),
                 [ROOT / "tests/test_net_console.c", *units], qemu, "PASS: two TCP debug sessions")


def compare_power_and_records(ref, scratch, cc, host_cc, qemu):
    # The original test sources serve as a fixed contract for both implementations.
    for label, source in (("original", ref), ("candidate", ROOT)):
        run_test(scratch / ("power-" + label), cc, b1_options(source),
                 [ref / "tests/test_power_sequence.c", source / "HAL_Drv/pwr_ctrl.c"],
                 qemu, "PASS: actual B1 power sequence")
        exe = scratch / ("records-" + label + ".exe")
        subprocess.run([host_cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-IBSP/Flash", "-IHAL_Drv", "-Iboot", "-ICore/Inc",
                        str(ref / "tests/test_boot_ip_record.c"), "boot/boot_fru.c",
                        "BSP/Flash/flash_layout.c", "-o", str(exe)], cwd=source, check=True)
        subprocess.run([str(exe)], check=True, timeout=30)


def compare_unsupported_configs(ref, scratch):
    for label, source in (("original", ref), ("candidate", ROOT)):
        for option in ("ENABLE_V2_POWER_SIMULATION", "ENABLE_RK_GATEWAY_TEST"):
            build = scratch / f"{label}-{option}"
            result = subprocess.run(["cmake", "-S", str(source), "-B", str(build), "-G", "Ninja",
                                     "-DCMAKE_TOOLCHAIN_FILE=" + str(source / "cmake/gcc-arm-none-eabi.cmake"),
                                     f"-D{option}=ON"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                    text=True, errors="replace", timeout=45)
            if not result.returncode or "B1 does not support V2" not in result.stdout:
                raise RuntimeError(f"{label} did not reject {option} as expected\n{result.stdout}")
    print("PASS: both B1 trees reject the V2 power simulation and gateway configurations", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reference-dir", type=Path)
    parser.add_argument("--compiler", default="arm-none-eabi-gcc")
    parser.add_argument("--host-cc", default="gcc")
    parser.add_argument("--qemu", default="qemu-system-arm")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="b1-compare-") as directory:
        scratch = Path(directory)
        if args.reference_dir:
            ref = args.reference_dir.resolve()
            commit = subprocess.check_output(["git", "-C", str(ref), "rev-parse", "HEAD"], text=True).strip()
            if commit != BASE or subprocess.run(["git", "-C", str(ref), "diff", "--quiet", "HEAD", "--"]).returncode:
                parser.error(f"expected an unmodified checkout of app-b1 at {BASE}")
        else:
            ref = scratch / "original"
            subprocess.run(["git", "clone", "--quiet", "--shared", "--no-checkout", str(ROOT), str(ref)], check=True)
            subprocess.run(["git", "-C", str(ref), "checkout", "--quiet", "--detach", BASE], check=True)
        compare_unsupported_configs(ref, scratch)
        compare_spi(ref, scratch, args.host_cc)
        compare_console(ref, scratch, args.compiler, args.qemu)
        compare_power_and_records(ref, scratch, args.compiler, args.host_cc, args.qemu)
        arm = ["--compiler", args.compiler, "--qemu", args.qemu]
        for script, options in (("compare_adc_conversions.py", ["--host-cc", args.host_cc]),
                                ("compare_pc_admission.py", arm), ("verify_rk_timing.py", arm)):
            subprocess.run([sys.executable, "-B", "-X", "utf8", str(ROOT / "tests" / script),
                            "--reference-dir", str(ref), *options], check=True)


if __name__ == "__main__":
    main()
