#!/usr/bin/env python3
"""Run the real B1 PC business services with controlled board and queue ports."""
import argparse
from itertools import product

from qemu_fixture import ROOT, b1_options, run_test


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default="arm-none-eabi-gcc")
    parser.add_argument("--qemu", default="qemu-system-arm")
    parser.add_argument("--suite", choices=("site", "timing", "exclusive", "all"), default="all")
    parser.add_argument("--all-configs", action="store_true")
    args = parser.parse_args()
    modules = """
    App/tasks/common/business_error.c
    App/protocol/pc/pc_device_commands.c
    App/protocol/pc/pc_session.c App/protocol/pc/pc_power_reply.c App/protocol/pc/pc_result_delivery.c App/tasks/console/console_test_commands.c
    App/protocol/pc/pc_dispatch.c App/protocol/pc/pc_protocol.c App/protocol/pc/pc_command_response.c
    App/protocol/pc/pc_request_fields.c
    App/protocol/pc/pc_request_schema.c App/protocol/pc/pc_test_message.c App/protocol/pc/pc_test_service.c
    App/protocol/pc/pc_test_adapter.c App/protocol/pc/test_round.c App/protocol/pc/test_stop.c
    Core/Src/b1_power_board.c Core/Src/b1_test_board.c
    App/protocol/pc/pc_site_control.c App/protocol/pc/pc_power_service.c App/protocol/pc/pc_shmoo.c
    App/tasks/rk/rk_link.c App/protocol/rk/frame.c App/protocol/common/crc.c HAL_Drv/ddr_power.c
    HAL_Drv/ddr_voltage.c BSP/TPS62868/tps62868.c
    HAL_Drv/idd_stats.c App/diagnostics/rk_trace.c App/diagnostics/pc_trace.c App/diagnostics/protocol_trace.c
    App/diagnostics/rk_ddr_capacity.c Middlewares/Third_Party/cJSON/cJSON.c
    """.split()
    switch_pairs = list(product((0, 1), repeat=2)) if args.all_configs else [()]
    for suite, fixture, switches, variants in (
            ("site", "site_control", ("B1_010C_CHECK_TESTER_ID", "B1_010C_CHECK_SITE_ID"), switch_pairs),
            ("timing", "timing_switches", ("B1_RK_TIMING_ENABLE", "B1_RK_FREQ_ENABLE"), switch_pairs),
            ("exclusive", "site_control", ("B1_SERIAL_NET_KEEP_TCP",), [(0,)])):
        if args.suite not in ("all", suite):
            continue
        for values in variants:
            opts = [f"-D{k}={v}" for k, v in zip(switches, values)]
            name = "pc-" + suite + "-" + ("".join(map(str, values)) or "default")
            print(f"Running {name}", flush=True)
            sources = [ROOT / ("tests/test_pc_" + fixture + ".c"), *[ROOT / m for m in modules]]
            run_test(ROOT / "build" / name, args.compiler, [*b1_options(ROOT), *opts],
                     sources, args.qemu, "PASS: PC RK service")


if __name__ == "__main__":
    main()
