"""核验同次构建的合并 BIN、出厂清单及 OTA 包，并用篡改样本检查拒绝路径。"""
import argparse
import hashlib
from pathlib import Path
import re
import struct

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric import ec, utils


def verify(package, key):
    header = package[:64]
    if len(package) < 128 or header[:8] != b"B1UP\x01\x00\x80\x00":
        raise ValueError("清单错误")
    target, size = struct.unpack_from("<II", header, 8)
    if target != 0x08020000 or size != len(package) - 128 or not 664 <= size <= 0x1e0000:
        raise ValueError("地址或长度错误")
    if header[22:32] != b"b1-h743\x00\x00\x00":
        raise ValueError("目标板型错误")
    if hashlib.sha256(package[128:]).digest() != header[32:64]:
        raise ValueError("App 摘要不符")
    r, s = (int.from_bytes(package[i:i + 32], "big") for i in (64, 96))
    key.verify(utils.encode_dss_signature(r, s), header, ec.ECDSA(hashes.SHA256()))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build_dir", type=Path, nargs="?",
                        default=Path(__file__).resolve().parents[1] / "build/standalone/Debug")
    directory = parser.parse_args().build_dir
    merged = (directory / "b1.bin").read_bytes()
    package = (directory / "b1-app.ota").read_bytes()
    key_header = (directory / "ota-key/b1_ota_public_key.h").read_text(encoding="utf8")
    raw = bytes(int(b, 16) for b in re.findall(r"0x([0-9a-fA-F]{2})\b", key_header))
    public = ec.EllipticCurvePublicKey.from_encoded_point(ec.SECP256R1(), b"\x04" + raw)
    if merged[0x1ff80:] != package:
        raise ValueError("合并 BIN 的出厂清单、App 与 OTA 不一致")
    if raw not in merged[:0x1ff80]:
        raise ValueError("Boot 中缺少本次验签公钥")
    verify(package, public)
    for position in (4, 8, 12, 16, 22, 32, 64, 96, 128, len(package) - 1):
        altered = bytearray(package)
        altered[position] ^= 1
        try:
            verify(bytes(altered), public)
        except (ValueError, InvalidSignature):
            continue
        raise AssertionError(f"未拒绝被修改的数据位置 {position}")
    print(f"PASS B1 signed factory/OTA agreement, Boot key and 10 mutations; App={len(package)-128} bytes")


if __name__ == "__main__":
    main()
