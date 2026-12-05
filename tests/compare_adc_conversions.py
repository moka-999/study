"""Run the public AD7124 sampling and calibration APIs and optionally compare to an app-b1 checkout."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
# The original driver calls STM32 GPIO directly. Adapt only that board boundary.
HAL = """#include <stdint.h>
typedef struct { int unused; } GPIO_TypeDef;
typedef enum { GPIO_PIN_RESET, GPIO_PIN_SET } GPIO_PinState;
void HAL_GPIO_WritePin(GPIO_TypeDef *, uint16_t, GPIO_PinState);
void HAL_Delay(uint32_t);
"""


def traces(root, build, name, compiler, original=False):
    executable = build / (name + ".exe")
    options = ["-DREFERENCE_ADC_GPIO"] if original else []
    subprocess.run([compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", *options,
                    "-I" + str(build), "-I" + str(root / "BSP/AD7124"), "-I" + str(root / "HAL_Drv"),
                    str(ROOT / "tests/test_adc_conversions.c"), str(root / "BSP/AD7124/ad7124.c"),
                    "-lm", "-o", str(executable)], check=True)
    return subprocess.check_output([str(executable)], text=True, timeout=20).splitlines()


def check_conversions(reference_dir=None, compiler="gcc"):
    with tempfile.TemporaryDirectory() as temp:
        build = Path(temp)
        (build / "main.h").write_text(HAL, encoding="ascii")
        current = traces(ROOT, build, "current", compiler)
        if reference_dir is not None:
            original = traces(reference_dir, build, "original", compiler, original=True)
            if len(original) != len(current):
                raise AssertionError("AD7124 conversion scenario count changed")
            for number, (before, after) in enumerate(zip(original, current), 1):
                if before != after:
                    raise AssertionError(f"AD7124 trace changed in case {number}: {after.split(' <')[0]}")
            print(f"PASS: {len(current)} app-b1/current AD7124 SPI, CS, delay, result and state traces identical")
        else:
            print(f"PASS: {len(current)} AD7124 sampling and calibration scenarios")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reference-dir", type=Path)
    parser.add_argument("--host-cc", default="gcc")
    args = parser.parse_args()
    check_conversions(args.reference_dir, args.host_cc)
