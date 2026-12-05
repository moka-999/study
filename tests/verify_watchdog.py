"""Run the production task watchdog against a controlled Cortex-M7 clock."""
from qemu_fixture import run_fixture

if __name__ == "__main__":
    run_fixture(__doc__, "task-watchdog", [
        "tests/test_task_watchdog.c", "App/tasks/common/task_watchdog.c",
    ], "PASS: task watchdog")
