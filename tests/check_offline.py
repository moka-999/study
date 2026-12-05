"""Run the B1 acceptance suites against one firmware build; stop at the first failure."""
import argparse
from pathlib import Path
import subprocess
import sys

TESTS = Path(__file__).resolve().parent


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--compiler", default="arm-none-eabi-gcc")
    args = parser.parse_args()
    arm = ["--compiler", args.compiler]
    build = str(args.build_dir.resolve())
    suites = {
        "verify_project.py": ["--require-images", "--build-dir", build],
        "verify_b1_ota_image.py": [build],
        "test_pc_power_protocol.py": [],
        "test_manifest.py": [],
        "test_legacy_flash.py": [],
        "test_direct_flash.py": [],
        "verify_b1_ota_boot.py": [],
        "verify_boot_ip_record.py": [],
        "verify_device_ports.py": arm,
        "verify_board_identity.py": arm,
        "verify_b2_station.py": arm,
        "verify_console_handoff.py": arm,
        "verify_watchdog.py": arm,
        "verify_power_sequence.py": arm,
        "verify_pac1934.py": arm,
        "verify_pc_transport.py": arm,
        "verify_rk_transaction.py": arm,
        "verify_rk_timing.py": arm,
        "verify_pc_start_c.py": arm,
        "verify_pc_business.py": [*arm, "--all-configs"],
        "verify_maintenance_app.py": arm,
        "verify_service_boundaries.py": [],
    }
    scripts = {p.name for pattern in ("test_*.py", "verify_*.py") for p in TESTS.glob(pattern)}
    if scripts != suites.keys():
        raise SystemExit(f"Suite inventory mismatch: {sorted(scripts ^ suites.keys())}")
    for name, options in suites.items():
        print(f"Running {name}", flush=True)
        subprocess.run([sys.executable, "-B", "-X", "utf8", str(TESTS / name), *options],
                       cwd=TESTS.parent, check=True)
    print(f"PASS: all {len(suites)} B1 offline suites")


if __name__ == "__main__":
    main()
