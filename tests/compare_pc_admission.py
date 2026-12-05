"""Compare PC admission at the JSON parser boundary against the supplied original B1 source tree."""
import argparse
import contextlib
import io
from pathlib import Path
import tempfile

from qemu_fixture import ROOT, b1_options, run_test


def run(directory, source, compiler, qemu):
    units = ["pc_dispatch.c", "pc_protocol.c", "pc_test_message.c", "pc_request_fields.c", "pc_request_schema.c"]
    pc = source / "App/protocol/pc"
    device_sources = []
    if (pc / "pc_command_response.c").is_file():
        device_sources.extend([source / "HAL_Drv/ddr_voltage.c", source / "BSP/TPS62868/tps62868.c"])
        units.append("pc_command_response.c")
    flags = [*b1_options(source), "-Wl,--wrap=pc_request_parse_by_command"]
    # Legacy handlers are linked from the same dispatch table. Each external
    # board/service port traps if an admitted command passes the parser probe.
    unused = """
        HAL_GetTick business_error_name ddr_power_build_step_targets log_console_complete_power_request
        monitor_apply_ddr_config monitor_get_boot_mode monitor_get_latest monitor_idd_get
        monitor_set_boot_mode pc_device_handle_power_off pc_device_handle_power_on
        pc_device_handle_query_boot_mode pc_device_handle_query_power_monitor
        pc_device_handle_query_power_status pc_device_handle_reset_rk pc_device_handle_set_boot_mode
        pc_device_handle_set_ddr_config pc_power_service_invalidate pc_power_service_start
        pc_session_cancel_power_replies pc_site_configure pc_test_round_begin pc_test_round_end
        pc_test_service_start pc_test_service_stop pc_test_shmoo_start pc_test_slt_start
        pc_tester_info_load pwr_ctrl_get_state
    """.split()
    flags.extend(f"-Wl,--defsym={name}=unexpected_port" for name in unused)
    sources = [ROOT / "tests/test_pc_admission.c", *[pc / name for name in units], *device_sources,
               source / "Middlewares/Third_Party/cJSON/cJSON.c"]
    with contextlib.redirect_stdout(io.StringIO()):
        run_test(directory, compiler, flags, sources, qemu, "PASS: PC admission matrix")
    return (directory / "run.log").read_text(encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reference-dir", type=Path, required=True)
    parser.add_argument("--compiler", default="arm-none-eabi-gcc")
    parser.add_argument("--qemu", default="qemu-system-arm")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="b1-admission-") as work:
        baseline = run(Path(work) / "base", args.reference_dir.resolve(), args.compiler, args.qemu)
        actual = run(Path(work) / "candidate", ROOT, args.compiler, args.qemu)
    for left, right in zip(baseline.splitlines(), actual.splitlines(), strict=True):
        if left != right:
            raise SystemExit(f"PC admission mismatch\nreference {left}\ncandidate {right}")
    print(f"PASS: {len(actual.splitlines()) - 1} PC admission decisions, handoff checks and wire responses")


if __name__ == "__main__":
    main()
