"""Run the production B2 task and TCP service through queued SPI transactions on Cortex-M7."""
from qemu_fixture import run_fixture

if __name__ == "__main__":
    run_fixture(__doc__, "b2-station", [
        "tests/test_b2_station.c", "App/tasks/b2/b2_task.c", "App/tasks/b2/b2_service.c",
        "App/protocol/b2/b2_protocol.c", "App/protocol/common/crc.c",
    ], "PASS: B2 SPI station")
