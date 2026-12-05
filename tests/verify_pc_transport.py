"""Exercise the real 8888 server and framer against a scripted lwIP socket."""
from qemu_fixture import run_fixture

if __name__ == "__main__":
    run_fixture(__doc__, "pc-transport", [
        "tests/test_pc_transport.c", "App/tasks/pc/tcp_task.c",
        "App/protocol/pc/pc_protocol.c", "App/protocol/pc/pc_state_machine.c",
        "Middlewares/Third_Party/LwIP/src/core/def.c"
    ], "PASS: 1000 TCP sessions")
