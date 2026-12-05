#!/usr/bin/env python3
"""Run the B1 0103 decoder/dispatcher and 0602 snapshot response on QEMU."""
import argparse
from pathlib import Path

from qemu_fixture import ROOT, b1_options, run_test


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app-root", type=Path, default=ROOT)
    parser.add_argument("--compiler", default="arm-none-eabi-gcc")
    parser.add_argument("--qemu", default="qemu-system-arm")
    parser.add_argument("--expected-rsense", type=int, choices=(10000, 20000), default=20000)
    args = parser.parse_args()
    root = args.app_root.resolve()
    sources = [root / p for p in (
        "App/tasks/common/business_error.c", "App/protocol/pc/pc_device_commands.c",
        "App/protocol/pc/pc_session.c", "App/protocol/pc/pc_power_reply.c", "App/protocol/pc/pc_result_delivery.c", "App/tasks/console/console_test_commands.c",
        "tests/test_pc_start.c", "Core/Src/b1_power_board.c", "App/protocol/pc/pc_dispatch.c", "App/protocol/pc/pc_protocol.c",
        "App/protocol/pc/pc_request_fields.c", "App/protocol/pc/pc_request_schema.c",
        "App/protocol/pc/pc_test_message.c", "App/protocol/pc/pc_command_response.c",
        "App/protocol/pc/pc_shmoo.c", "App/tasks/rk/rk_link.c", "tests/test_ddr_voltage.c",
        "HAL_Drv/ddr_power.c", "HAL_Drv/ddr_voltage.c",
        "BSP/PAC1934/pac1934.c", "BSP/TPS62868/tps62868.c",
        "Middlewares/Third_Party/cJSON/cJSON.c")]
    run_test(root / "build/pc-start-test", args.compiler,
             [*b1_options(root), f"-DPC_TEST_EXPECTED_RSENSE={args.expected_rsense}"],
             sources, args.qemu, "PASS: actual START_TEST")


if __name__ == "__main__":
    main()
