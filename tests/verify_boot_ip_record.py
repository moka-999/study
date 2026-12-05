"""Exercise the production W25 record logic with torn writes to a RAM-backed flash."""
import os
from pathlib import Path
import subprocess
import tempfile


def main():
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory() as build:
        binary = Path(build) / ("test.exe" if os.name == "nt" else "test")
        subprocess.run(["gcc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-IBSP/Flash", "-IHAL_Drv", "-Iboot", "-ICore/Inc",
                        "tests/test_boot_ip_record.c", "boot/boot_fru.c",
                        "BSP/Flash/flash_layout.c", "-o", str(binary)], cwd=root, check=True)
        subprocess.run([str(binary)], check=True, timeout=30)


if __name__ == "__main__":
    main()
