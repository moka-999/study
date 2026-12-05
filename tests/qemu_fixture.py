"""Compile the B1 firmware units and run each fixture on QEMU MPS2-AN500."""
import argparse
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]
SUPPORT = ROOT / "tests/support"
INCLUDES = """
Core/Inc HAL_Drv BSP/Flash BSP/AD7124 BSP/TPS62868 BSP/PAC1934 BSP/MCP4725
App/diagnostics App/protocol/pc App/protocol/rk App/protocol/b2 App/protocol/common
App/protocol/serial_net App/tasks App/tasks/rk App/tasks/common App/tasks/pc
App/tasks/net_handoff App/tasks/console App/tasks/b2 Middlewares/Third_Party/cJSON
LWIP/App LWIP/Target Middlewares/Third_Party/LwIP/src/include Middlewares/Third_Party/LwIP/system
Middlewares/Third_Party/FreeRTOS/Source/include Middlewares/Third_Party/FreeRTOS/Source/CMSIS_RTOS_V2
Middlewares/Third_Party/FreeRTOS/Source/portable/GCC/ARM_CM4F Drivers/CMSIS/RTOS2/Include
Drivers/STM32H7xx_HAL_Driver/Inc Drivers/CMSIS/Include Drivers/CMSIS/Device/ST/STM32H7xx/Include
""".split()


def b1_options(root):
    return ["-mcpu=cortex-m7", "-mfpu=fpv5-d16", "-mfloat-abi=hard",
            "-DSTM32H743xx", "-DUSE_HAL_DRIVER", "-DUSE_PWR_LDO_SUPPLY",
            "-DB1_RK_UART=4", "-DB1_MAINTENANCE=1", "-DCJSON_NESTING_LIMIT=16",
            *["-I" + str(root / name) for name in INCLUDES]]


def run_test(build, compiler, options, sources, qemu, marker):
    build.mkdir(parents=True, exist_ok=True)
    binary = build / "test.elf"
    command = [compiler, *options, "-mthumb", "-std=gnu11", "-Os", "-Wall", "-Wextra",
               "-Werror", "-ffunction-sections", "-fdata-sections", *map(str, sources),
               str(SUPPORT / "qemu_start.s"), "-nostartfiles", "--specs=rdimon.specs",
               "-T" + str(SUPPORT / "qemu_test.ld"), "-Wl,--gc-sections", "-lm", "-o", str(binary)]
    subprocess.run(command, check=True, timeout=90)
    result = subprocess.run([qemu, "-M", "mps2-an500", "-display", "none", "-monitor", "none",
                             "-serial", "none", "-no-reboot", "-semihosting-config",
                             "enable=on,target=native", "-kernel", str(binary)],
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=40)
    (build / "run.log").write_text(result.stdout, encoding="utf-8")
    if result.returncode or marker not in result.stdout:
        raise RuntimeError(result.stdout or f"QEMU exited with {result.returncode}")
    print(result.stdout.strip())


def run_fixture(description, build_name, source_names, marker):
    parser = argparse.ArgumentParser(description=description)
    parser.add_argument("--compiler", default="arm-none-eabi-gcc")
    parser.add_argument("--qemu", default="qemu-system-arm")
    args = parser.parse_args()
    run_test(ROOT / "build" / build_name, args.compiler, b1_options(ROOT),
             [ROOT / source for source in source_names], args.qemu, marker)
