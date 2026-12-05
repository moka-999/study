"""Build the business and device modules on a host, with no HAL, RTOS or JSON includes."""
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]
INCLUDES = (
    "App/protocol/pc", "App/protocol/rk", "App/protocol/b2", "App/protocol/serial_net",
    "App/protocol/common", "App/diagnostics",
    "App/tasks/rk", "App/tasks/b2", "App/tasks/common", "App/tasks/net_handoff",
    "BSP/AD7124", "BSP/MCP4725", "BSP/PAC1934", "BSP/TPS62868", "BSP/Flash",
    "Core/Inc", "HAL_Drv",
)
SOURCES = (
    "App/tasks/common/monitor_snapshot.c", "App/protocol/pc/pc_test_service.c",
    "App/protocol/pc/pc_power_service.c", "App/protocol/pc/pc_site_control.c",
    "App/protocol/pc/test_round.c", "App/protocol/pc/test_stop.c",
    "BSP/AD7124/ad7124.c", "BSP/TPS62868/tps62868.c", "BSP/PAC1934/pac1934.c",
    "BSP/MCP4725/mcp4725.c", "HAL_Drv/ddr_voltage.c",
    "App/protocol/b2/b2_protocol.c", "App/protocol/b2/b2_state_machine.c",
    "App/protocol/rk/frame.c", "App/protocol/rk/state_machine.c", "App/protocol/rk/idd_session.c",
    "App/protocol/pc/pc_state_machine.c", "App/protocol/common/crc.c",
    "App/protocol/serial_net/serial_net.c", "App/protocol/serial_net/ip_guard.c",
)


def main():
    # -MM follows transitive includes. Even an apparently portable first-party header
    # must not expose a wire response, a task handle, a socket or a board switch.
    flags = ["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", *["-I" + d for d in INCLUDES]]
    forbidden = {"cJSON.h", "pc_dispatch.h", "pc_response.h", "pc_command_response.h",
                 "pc_test_service.h", "pc_test_message.h", "FreeRTOS.h", "sockets.h", "main.h"}
    for source in SOURCES:
        dependencies = subprocess.check_output([*flags, "-MM", source], cwd=ROOT, text=True)
        names = {Path(word).name for word in dependencies.replace("\\\n", " ").split()}
        # The voltage rule implementation owns the B1 rail table. Its public
        # header and all application services must remain independent of that table.
        board_headers = {name for name in names if name.startswith(("board_", "b1_"))}
        if source == "HAL_Drv/ddr_voltage.c":
            board_headers.discard("b1_ddr_config.h")
        leaks = sorted((names & forbidden) | board_headers)
        if leaks:
            raise SystemExit(f"{source} imports platform or wire types: {leaks}")
    subprocess.run([*flags, "-fsyntax-only", *SOURCES], cwd=ROOT, check=True)
    print("PASS: host compilation and transitive service/device boundaries")


if __name__ == "__main__":
    main()
