"""Exercise the RK worker's UART sequence and late-result rules on Cortex-M7."""
from qemu_fixture import run_fixture

if __name__ == "__main__":
    run_fixture(__doc__, "rk-transaction", [
        "tests/test_rk_transaction.c", "App/tasks/rk/rk_link.c", "App/protocol/rk/frame.c",
        "App/protocol/common/crc.c"
    ], "PASS: RK transaction")
