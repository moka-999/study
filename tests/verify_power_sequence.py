#!/usr/bin/env python3
"""Exercise the B1 power sequencer with simulated GPIO and I2C."""
from qemu_fixture import run_fixture


if __name__ == "__main__":
    run_fixture(__doc__, "power-sequence-test",
                ["tests/test_power_sequence.c", "HAL_Drv/pwr_ctrl.c", "App/tasks/common/monitor_snapshot.c"],
                "PASS: actual B1 power sequence")
