"""Run the actual console framer, SerialNet codec and Ethernet bridge in both IP modes."""
import argparse
from qemu_fixture import ROOT, b1_options, run_test

SOURCES = [
    "tests/test_console_handoff.c", "App/tasks/console/console_input.c",
    "App/tasks/net_handoff/handoff_bridge.c", "App/protocol/serial_net/serial_net.c",
    "App/protocol/serial_net/net_mux.c", "App/protocol/serial_net/ip_guard.c",
]
if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default="arm-none-eabi-gcc")
    parser.add_argument("--qemu", default="qemu-system-arm")
    args = parser.parse_args()
    for shared_ip in (0, 1):
        run_test(ROOT / "build" / f"console-handoff-{shared_ip}", args.compiler,
                 [*b1_options(ROOT), f"-DB1_SERIAL_NET_KEEP_TCP={shared_ip}"],
                 [ROOT / source for source in SOURCES], args.qemu, "PASS: console and handoff")
    run_test(ROOT / "build" / "tcp-debug-console", args.compiler, b1_options(ROOT),
             [ROOT / "tests/test_net_console.c", ROOT / "App/tasks/console/net_console.c",
              ROOT / "Core/Src/log_console.c", ROOT / "App/tasks/console/console_input.c"],
             args.qemu, "PASS: two TCP debug sessions")
