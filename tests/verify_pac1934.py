#!/usr/bin/env python3
"""Check the PAC1934 conversion functions with board and reference shunt values."""
from qemu_fixture import run_fixture


if __name__ == "__main__":
    run_fixture(__doc__, "pac1934-test",
                ["tests/test_pac1934_rsense.c", "BSP/PAC1934/pac1934.c"],
                "PASS: actual PAC1934 C conversion")
