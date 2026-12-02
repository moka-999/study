"""编译实际 Boot/升级引擎，在模拟 W25 和内部 Flash 中注入中断。"""
from pathlib import Path
import os
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from ota_package import ec, make_header, public_header


def gcc_path(path):
    path = Path(path).resolve()
    return ("/mnt/" + path.drive[0].lower() + path.as_posix()[2:]) if WSL else str(path)


WSL = os.name == "nt" and not shutil.which("gcc")
prefix = ["wsl", "-e"] if WSL else []
(ROOT / "build").mkdir(exist_ok=True)
with tempfile.TemporaryDirectory(dir=ROOT / "build") as out_name:
    out = Path(out_name)
    key = ec.generate_private_key(ec.SECP256R1())
    (out / "b1_ota_public_key.h").write_bytes(public_header(key))
    packages = []
    for version in (1, 2):
        payload = struct.pack("<II", 0x2001F000, 0x08020301) + bytes([version]) * (9117 - 8)
        name = out / f"{version}.ota"
        name.write_bytes(make_header(key, payload, f"{version}.0.0") + payload)
        packages.append(gcc_path(name))
    ecc = ROOT / "Middlewares/Third_Party/micro-ecc"
    sha = ROOT / "Middlewares/Third_Party/bcon-sha256"
    flash = ROOT / "BSP/Flash"
    inc = [out, flash, ROOT / "HAL_Drv", ecc, sha]
    src = [ROOT / "tests/test_b1_ota_boot.c", flash / "b1_ota.c", ecc / "uECC.c", sha / "sha256.c"]
    native_windows = os.name == "nt" and not WSL
    exe = gcc_path(out / ("test.exe" if native_windows else "test"))
    opts = ["-DB1_OTA_HOST_TEST", "-DuECC_PLATFORM=uECC_arch_other", "-DuECC_WORD_SIZE=4",
            "-DuECC_SUPPORTS_secp160r1=0", "-DuECC_SUPPORTS_secp192r1=0", "-DuECC_SUPPORTS_secp224r1=0",
            "-DuECC_SUPPORTS_secp256k1=0", "-DuECC_SUPPORT_COMPRESSED_POINT=0"]
    subprocess.run(prefix + ["gcc", "-std=c11", "-O2", "-Wall", *opts, *["-I" + gcc_path(p) for p in inc],
                              *map(gcc_path, src), *(["-ladvapi32"] if native_windows else []), "-o", exe], check=True)
    subprocess.run(prefix + [exe, *packages], check=True)
