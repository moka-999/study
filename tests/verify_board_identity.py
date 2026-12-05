#!/usr/bin/env python3
"""Exercise the B1 slot reader using simulated GPIO inputs."""
from qemu_fixture import run_fixture


if __name__ == "__main__":
    run_fixture(__doc__, "board-identity-test",
                ["tests/test_board_identity.c", "Core/Src/board_mac.c"],
                "PASS: actual B1 slot reader")
