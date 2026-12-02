"""用 QEMU 执行 B1 维护任务的实际 C 代码，无需连接板卡。"""
import argparse
import json
from pathlib import Path
import shlex
import shutil
import subprocess


def main():
    root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=root / "build/standalone/Debug")
    parser.add_argument("--qemu", default=shutil.which("qemu-system-arm") or "D:/qemu/qemu-system-arm.exe")
    args = parser.parse_args()
    # 使用同一份 ARM 构建的板型、HAL、RTOS、lwIP 配置，避免伪造端口常量及帧头。
    build = args.build.resolve()
    command_db = subprocess.run(["ninja", "-C", str(build), "-t", "compdb"], check=True,
                                capture_output=True, encoding="utf-8").stdout
    commands = json.loads(command_db)
    rule = next(row["command"] for row in commands if row["file"].replace("\\", "/").endswith("/b1_maintenance.c"))
    parts = [word.strip('"') for word in shlex.split(rule, posix=False)]
    options = [word for word in parts if word.startswith(("-I", "-D", "-mcpu=", "-mfpu=", "-mfloat-abi="))]
    support = root.parent / "test/tests/support"
    binary = root / "build/maintenance-app-test/test.elf"
    binary.parent.mkdir(parents=True, exist_ok=True)
    compiled = subprocess.run([parts[0], *options, "-mthumb", "-std=gnu11", "-Os", "-Wall", "-Werror",
                    "-fdata-sections", "-ffunction-sections", str(root / "tests/test_maintenance_app.c"),
                    str(root / "App/protocol/pc/pc_protocol.c"), str(root / "Middlewares/Third_Party/cJSON/cJSON.c"),
                    str(support / "qemu_start.s"), "-nostartfiles", "--specs=nosys.specs",
                    "-Wl,--gc-sections,--defsym=end=_ebss", "-T" + str(support / "qemu_test.ld"), "-lm", "-o", str(binary)],
                   capture_output=True, text=True, timeout=60)
    if compiled.returncode:
        raise RuntimeError(compiled.stdout + compiled.stderr)
    result = subprocess.run([args.qemu, "-M", "mps2-an500", "-display", "none", "-monitor", "none",
                             "-serial", "none", "-no-reboot", "-semihosting-config", "enable=on,target=native",
                             "-kernel", str(binary)], capture_output=True, text=True, timeout=30)
    output = result.stdout + result.stderr
    if result.returncode or "PASS: maintenance immediate health" not in output:
        raise RuntimeError(output)
    print(output.strip())


if __name__ == "__main__":
    main()
