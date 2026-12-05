"""Exercise AD7124 bus binding, W25 initialization and the bounded asynchronous save worker."""
from compare_adc_conversions import check_conversions
from qemu_fixture import ROOT, b1_options, run_test
import argparse
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default="arm-none-eabi-gcc")
    parser.add_argument("--qemu", default="qemu-system-arm")
    args = parser.parse_args()
    check_conversions()
    # These headers and the ADC driver also compile on the host without STM32 or RTOS headers.
    includes = ["HAL_Drv", "BSP/PAC1934", "BSP/AD7124", "BSP/TPS62868", "BSP/MCP4725",
                "App/tasks/common"]
    subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-fsyntax-only",
                    *["-I" + str(ROOT / inc) for inc in includes],
                    "-include", "monitor_task.h", str(ROOT / "BSP/AD7124/ad7124.c")],
                   check=True, timeout=30)
    subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-fsyntax-only",
                    *["-I" + str(ROOT / inc) for inc in ("App/protocol/pc", "App/tasks/common", "HAL_Drv")],
                    str(ROOT / "App/protocol/pc/pc_power_service.c")], check=True, timeout=30)
    sources = ["tests/test_device_ports.c", "BSP/AD7124/ad7124.c", "BSP/Flash/flash_bsp.c",
               "App/tasks/common/config_save.c"]
    run_test(ROOT / "build/device-ports", args.compiler, b1_options(ROOT),
             [ROOT / name for name in sources], args.qemu, "PASS: device ports")


if __name__ == "__main__":
    main()
