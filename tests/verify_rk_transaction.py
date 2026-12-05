"""Verify the B1/RK UART wire format, worker sequence and late-result rules on Cortex-M7."""
from qemu_fixture import run_fixture

if __name__ == "__main__":
    run_fixture(__doc__, "rk-wire", [
        "tests/test_rk_wire.c", "App/protocol/rk/frame.c", "App/protocol/rk/state_machine.c", "App/tasks/rk/rk_rx_clock.c",
        "App/protocol/common/crc.c"
    ], "PASS: RK fixed wire vectors")
    run_fixture(__doc__, "rk-transaction", [
        "tests/test_rk_transaction.c", "App/protocol/rk/frame.c",
        "App/protocol/common/crc.c"
    ], "PASS: RK transaction")
